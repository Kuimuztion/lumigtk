/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Windows 原生桌面悬浮歌词条（WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW）：
 * - 使用 Direct2D / GDI 预乘 32 位透明分层缓冲（UpdateLayeredWindow）无框渲染；
 * - 跟随当前曲目封面 Monet 主题色，支持原文 + 翻译双行居中显示；
 * - 支持左键拖动位置、右键菜单切换锁定鼠标穿透（WS_EX_TRANSPARENT）或隐藏；
 * - 仅在歌词变化或主题变化时重绘，静态零刷新、极低 CPU 开销。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_common.h"
#include "win_desktop.h"
#include "win_messages.h"

#define FLRC_CLASS	L"LumiGTKFloatLyricsWnd"
#define FLRC_W		760
#define FLRC_H		96
#define IDM_FLRC_LOCK	40101
#define IDM_FLRC_HIDE	40102

static HWND g_flrc_hwnd;
static HWND g_flrc_owner;
static bool g_flrc_visible;
static bool g_flrc_locked;
static bool g_flrc_class_reg;
static wchar_t g_flrc_main[256];
static wchar_t g_flrc_trans[256];
static COLORREF g_flrc_fg = RGB(240, 244, 255);
static COLORREF g_flrc_sub = RGB(205, 215, 235);
static COLORREF g_flrc_bg = RGB(24, 26, 36);

static COLORREF d2d_to_rgb(D2D1_COLOR_F c)
{
	int r = (int)(c.r * 255.0f + 0.5f);
	int g = (int)(c.g * 255.0f + 0.5f);
	int b = (int)(c.b * 255.0f + 0.5f);

	if (r < 0)
		r = 0;
	if (r > 255)
		r = 255;
	if (g < 0)
		g = 0;
	if (g > 255)
		g = 255;
	if (b < 0)
		b = 0;
	if (b > 255)
		b = 255;
	return RGB(r, g, b);
}

/* 使用 32-bit DIB 绘制带柔和圆角半透明底板的居中双语悬浮歌词 */
static void paint_layered(void)
{
	HDC scr;
	HDC mem;
	BITMAPINFO bmi;
	void *bits = NULL;
	HBITMAP bmp;
	HBITMAP old_bmp;
	HBRUSH br;
	HPEN pen;
	HFONT f_main;
	HFONT f_sub;
	HFONT old_f;
	uint8_t *px;
	int i;
	SIZE sz = { FLRC_W, FLRC_H };
	POINT pt_src = { 0, 0 };
	BLENDFUNCTION bf;
	RECT rc_main;
	RECT rc_sub;
	bool has_trans = g_flrc_trans[0] != L'\0';

	if (!g_flrc_hwnd || !g_flrc_visible)
		return;

	scr = GetDC(NULL);
	mem = CreateCompatibleDC(scr);
	memset(&bmi, 0, sizeof(bmi));
	bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
	bmi.bmiHeader.biWidth = FLRC_W;
	bmi.bmiHeader.biHeight = -FLRC_H;
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;

	bmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
	if (!bmp || !bits) {
		DeleteDC(mem);
		ReleaseDC(NULL, scr);
		return;
	}
	old_bmp = SelectObject(mem, bmp);
	memset(bits, 0, (size_t)FLRC_W * FLRC_H * 4);

	/* 绘制圆角背景胶囊（锁定态更淡，非锁定态略清晰便于拖动） */
	br = CreateSolidBrush(g_flrc_bg);
	pen = CreatePen(PS_SOLID, 1, g_flrc_fg);
	SelectObject(mem, br);
	SelectObject(mem, pen);
	RoundRect(mem, 8, 6, FLRC_W - 8, FLRC_H - 6, 26, 26);
	DeleteObject(br);
	DeleteObject(pen);

	/* 先把非零底板像素设为半透明 Alpha，随后再画清晰文字 */
	px = bits;
	{
		uint8_t bg_a = g_flrc_locked ? 132 : 178;

		for (i = 0; i < FLRC_W * FLRC_H; ++i) {
			uint8_t *p = px + (size_t)i * 4;

			if (p[0] || p[1] || p[2]) {
				p[0] = (uint8_t)((p[0] * bg_a) / 255);
				p[1] = (uint8_t)((p[1] * bg_a) / 255);
				p[2] = (uint8_t)((p[2] * bg_a) / 255);
				p[3] = bg_a;
			}
		}
	}

	SetBkMode(mem, TRANSPARENT);
	f_main = CreateFontW(-26, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
			     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
			     CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
			     DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
	f_sub = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
			    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
			    CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
			    DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

	rc_main.left = 24;
	rc_main.right = FLRC_W - 24;
	rc_main.top = has_trans ? 14 : 24;
	rc_main.bottom = has_trans ? 52 : (FLRC_H - 18);

	old_f = SelectObject(mem, f_main);
	SetTextColor(mem, g_flrc_fg);
	DrawTextW(mem, g_flrc_main[0] ? g_flrc_main : L"LumiGTK 桌面歌词",
		  -1, &rc_main,
		  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
		  DT_NOPREFIX);

	if (has_trans) {
		rc_sub.left = 24;
		rc_sub.right = FLRC_W - 24;
		rc_sub.top = 54;
		rc_sub.bottom = FLRC_H - 12;
		SelectObject(mem, f_sub);
		SetTextColor(mem, g_flrc_sub);
		DrawTextW(mem, g_flrc_trans, -1, &rc_sub,
			  DT_CENTER | DT_VCENTER | DT_SINGLELINE |
			  DT_END_ELLIPSIS | DT_NOPREFIX);
	}
	SelectObject(mem, old_f);
	DeleteObject(f_main);
	DeleteObject(f_sub);

	/* GDI DrawText 会将文字像素的 alpha 字节清 0，恢复可见文字像素为不透明 */
	for (i = 0; i < FLRC_W * FLRC_H; ++i) {
		uint8_t *p = px + (size_t)i * 4;

		if (p[3] == 0 && (p[0] || p[1] || p[2]))
			p[3] = 250;
	}

	memset(&bf, 0, sizeof(bf));
	bf.BlendOp = AC_SRC_OVER;
	bf.SourceConstantAlpha = 255;
	bf.AlphaFormat = AC_SRC_ALPHA;
	UpdateLayeredWindow(g_flrc_hwnd, scr, NULL, &sz, mem, &pt_src, 0, &bf,
			    ULW_ALPHA);

	SelectObject(mem, old_bmp);
	DeleteObject(bmp);
	DeleteDC(mem);
	ReleaseDC(NULL, scr);
}

static LRESULT CALLBACK flrc_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_NCHITTEST:
		if (g_flrc_locked)
			return HTTRANSPARENT;
		return HTCAPTION;
	case WM_NCRBUTTONUP:
	case WM_RBUTTONUP: {
		POINT pt;
		HMENU hm = CreatePopupMenu();

		GetCursorPos(&pt);
		if (hm) {
			AppendMenuW(hm, MF_STRING, IDM_FLRC_LOCK,
				    g_flrc_locked ? L"解锁鼠标拖动"
						  : L"锁定歌词（鼠标穿透）");
			AppendMenuW(hm, MF_STRING, IDM_FLRC_HIDE,
				    L"隐藏桌面悬浮歌词");
			{
				UINT cmd = (UINT)TrackPopupMenu(
					hm, TPM_RETURNCMD | TPM_RIGHTBUTTON,
					pt.x, pt.y, 0, hwnd, NULL);

				if (cmd == IDM_FLRC_LOCK && g_flrc_owner)
					PostMessageW(g_flrc_owner,
						     WM_APP_FLOAT_LRC_CMD,
						     WIN_FLRC_TOGGLE_LOCK, 0);
				else if (cmd == IDM_FLRC_HIDE && g_flrc_owner)
					PostMessageW(g_flrc_owner,
						     WM_APP_FLOAT_LRC_CMD,
						     WIN_FLRC_HIDE, 0);
			}
			DestroyMenu(hm);
		}
		return 0;
	}
	default:
		return DefWindowProcW(hwnd, msg, wp, lp);
	}
}

static void ensure_flrc_window(HWND owner)
{
	WNDCLASSEXW wc;
	int sw;
	int sh;
	int x;
	int y;

	g_flrc_owner = owner;
	if (g_flrc_hwnd)
		return;
	if (!g_flrc_class_reg) {
		memset(&wc, 0, sizeof(wc));
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = flrc_wndproc;
		wc.hInstance = GetModuleHandleW(NULL);
		wc.hCursor = LoadCursorW(NULL, IDC_SIZEALL);
		wc.lpszClassName = FLRC_CLASS;
		RegisterClassExW(&wc);
		g_flrc_class_reg = true;
	}
	sw = GetSystemMetrics(SM_CXSCREEN);
	sh = GetSystemMetrics(SM_CYSCREEN);
	x = (sw - FLRC_W) / 2;
	y = sh - FLRC_H - 96;
	if (y < 40)
		y = 40;
	g_flrc_hwnd = CreateWindowExW(
		WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
		WS_EX_NOACTIVATE,
		FLRC_CLASS, L"LumiGTK Lyrics", WS_POPUP,
		x, y, FLRC_W, FLRC_H, NULL, NULL, GetModuleHandleW(NULL),
		NULL);
}

void win_float_lrc_show(HWND owner, bool show, bool locked)
{
	g_flrc_visible = show;
	g_flrc_locked = locked;
	if (!show) {
		if (g_flrc_hwnd)
			ShowWindow(g_flrc_hwnd, SW_HIDE);
		return;
	}
	ensure_flrc_window(owner);
	if (!g_flrc_hwnd)
		return;
	win_float_lrc_set_locked(locked);
	ShowWindow(g_flrc_hwnd, SW_SHOWNOACTIVATE);
	paint_layered();
}

void win_float_lrc_set_locked(bool locked)
{
	LONG_PTR ex;

	g_flrc_locked = locked;
	if (!g_flrc_hwnd)
		return;
	ex = GetWindowLongPtrW(g_flrc_hwnd, GWL_EXSTYLE);
	if (locked)
		ex |= WS_EX_TRANSPARENT;
	else
		ex &= ~WS_EX_TRANSPARENT;
	SetWindowLongPtrW(g_flrc_hwnd, GWL_EXSTYLE, ex);
	if (g_flrc_visible)
		paint_layered();
}

void win_float_lrc_update(const wchar_t *primary, const wchar_t *trans,
			  const struct win_palette *pal)
{
	wchar_t nm[256];
	wchar_t nt[256];
	COLORREF nfg = g_flrc_fg;
	COLORREF nsub = g_flrc_sub;
	COLORREF nbg = g_flrc_bg;
	bool changed;

	win_swprintf(nm, 256, L"%ls", primary ? primary : L"");
	win_swprintf(nt, 256, L"%ls", trans ? trans : L"");
	if (pal) {
		nfg = d2d_to_rgb(pal->primary);
		nsub = d2d_to_rgb(pal->on_surface);
		nbg = d2d_to_rgb(pal->surface_container);
	}
	changed = wcscmp(nm, g_flrc_main) != 0 ||
		  wcscmp(nt, g_flrc_trans) != 0 ||
		  nfg != g_flrc_fg || nsub != g_flrc_sub || nbg != g_flrc_bg;
	if (!changed)
		return;
	win_swprintf(g_flrc_main, 256, L"%ls", nm);
	win_swprintf(g_flrc_trans, 256, L"%ls", nt);
	g_flrc_fg = nfg;
	g_flrc_sub = nsub;
	g_flrc_bg = nbg;
	if (g_flrc_visible)
		paint_layered();
}

bool win_float_lrc_is_visible(void)
{
	return g_flrc_visible && g_flrc_hwnd != NULL;
}

void win_float_lrc_shutdown(void)
{
	g_flrc_visible = false;
	if (g_flrc_hwnd) {
		DestroyWindow(g_flrc_hwnd);
		g_flrc_hwnd = NULL;
	}
}
