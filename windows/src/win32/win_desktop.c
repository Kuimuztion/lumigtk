/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Windows 原生桌面悬浮歌词条（WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW）：
 * - 使用 Direct2D (ID2D1DCRenderTarget) + DirectWrite 渲染至 32 位预乘透明分层缓冲；
 * - 背景完全透明、无底框、无轮廓、无阴影，仅在桌面悬浮清晰不透明纯歌词文字；
 * - 采用非模态鼠标捕获拖动（SetCapture + SetWindowPos），拖动过程中不进入系统模态
 *   移动循环，彻底消除按住拖动桌面歌词时歌词/动画暂停的问题；
 * - 独立于主窗口（无 Owner 依附），主窗口最小化或隐藏至托盘时持续置顶并实时刷新；
 * - 支持右键菜单切换鼠标穿透锁定（WS_EX_TRANSPARENT）或隐藏，静态零刷新。
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_common.h"
#include "win_desktop.h"
#include "win_messages.h"

#define FLRC_CLASS		L"LumiGTKFloatLyricsWnd"
#define FLRC_DIP_W		820
#define FLRC_DIP_H		96
#define IDM_FLRC_LOCK		40101
#define IDM_FLRC_HIDE		40102
#define WM_APP_FLRC_MENU	(WM_APP + 190)

static HWND g_flrc_hwnd;
static HWND g_flrc_owner;
static bool g_flrc_visible;
static bool g_flrc_locked;
static bool g_flrc_class_reg;
static bool g_flrc_dragging;
static bool g_flrc_menu_open;
static bool g_hook_rdown_in_flrc;
static HHOOK g_flrc_hook;
static POINT g_drag_cursor_start;
static POINT g_drag_wnd_start;

static wchar_t g_flrc_main[256];
static wchar_t g_flrc_trans[256];
static D2D1_COLOR_F g_flrc_fg = { 0.94f, 0.96f, 1.0f, 1.0f };
static D2D1_COLOR_F g_flrc_sub = { 0.86f, 0.90f, 0.96f, 1.0f };

/* 缓存的 Direct2D / DirectWrite 资源与 32 位预乘 DIB 缓冲 */
static ID2D1Factory *g_flrc_d2d;
static IDWriteFactory *g_flrc_dw;
static ID2D1DCRenderTarget *g_flrc_rt;
static ID2D1SolidColorBrush *g_flrc_brush;
static IDWriteTextFormat *g_flrc_fmt_main;
static IDWriteTextFormat *g_flrc_fmt_sub;
static HDC g_flrc_mem_dc;
static HBITMAP g_flrc_dib;
static HBITMAP g_flrc_old_bmp;
static void *g_flrc_bits;
static int g_flrc_phys_w;
static int g_flrc_phys_h;
static UINT g_flrc_dpi = 96;

static bool color_near_eq(D2D1_COLOR_F a, D2D1_COLOR_F b)
{
	return fabsf(a.r - b.r) < 0.002f &&
	       fabsf(a.g - b.g) < 0.002f &&
	       fabsf(a.b - b.b) < 0.002f;
}

static UINT query_flrc_dpi(HWND hwnd)
{
	typedef UINT (WINAPI *get_dpi_fn)(HWND);
	HMODULE u32 = GetModuleHandleW(L"user32.dll");
	get_dpi_fn fn = NULL;

	if (u32 && hwnd) {
		FARPROC raw = GetProcAddress(u32, "GetDpiForWindow");

		if (raw)
			memcpy(&fn, &raw, sizeof(fn));
	}
	if (fn) {
		UINT d = fn(hwnd);

		if (d >= 72 && d <= 480)
			return d;
	}
	return 96;
}

static IDWriteTextFormat *create_flrc_fmt(IDWriteFactory *dw, float dip_size,
					  DWRITE_FONT_WEIGHT weight)
{
	IDWriteTextFormat *fmt = NULL;
	IDWriteInlineObject *trim_sign = NULL;
	DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
	HRESULT hr;

	hr = IDWriteFactory_CreateTextFormat(dw, L"Segoe UI Variable", NULL,
					     weight, DWRITE_FONT_STYLE_NORMAL,
					     DWRITE_FONT_STRETCH_NORMAL,
					     dip_size, L"zh-CN", &fmt);
	if (FAILED(hr) || !fmt)
		return NULL;
	IDWriteTextFormat_SetTextAlignment(fmt, DWRITE_TEXT_ALIGNMENT_CENTER);
	IDWriteTextFormat_SetParagraphAlignment(
		fmt, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
	IDWriteTextFormat_SetWordWrapping(fmt, DWRITE_WORD_WRAPPING_NO_WRAP);
	if (SUCCEEDED(IDWriteFactory_CreateEllipsisTrimmingSign(dw, fmt,
								&trim_sign)) &&
	    trim_sign) {
		IDWriteTextFormat_SetTrimming(fmt, &trim, trim_sign);
		IDWriteInlineObject_Release(trim_sign);
	}
	return fmt;
}

static void release_dib_surface(void)
{
	if (g_flrc_brush) {
		ID2D1SolidColorBrush_Release(g_flrc_brush);
		g_flrc_brush = NULL;
	}
	if (g_flrc_rt) {
		ID2D1DCRenderTarget_Release(g_flrc_rt);
		g_flrc_rt = NULL;
	}
	if (g_flrc_mem_dc && g_flrc_old_bmp) {
		SelectObject(g_flrc_mem_dc, g_flrc_old_bmp);
		g_flrc_old_bmp = NULL;
	}
	if (g_flrc_dib) {
		DeleteObject(g_flrc_dib);
		g_flrc_dib = NULL;
	}
	if (g_flrc_mem_dc) {
		DeleteDC(g_flrc_mem_dc);
		g_flrc_mem_dc = NULL;
	}
	g_flrc_bits = NULL;
	g_flrc_phys_w = 0;
	g_flrc_phys_h = 0;
}

static void release_d2d_resources(void)
{
	release_dib_surface();
	if (g_flrc_fmt_sub) {
		IDWriteTextFormat_Release(g_flrc_fmt_sub);
		g_flrc_fmt_sub = NULL;
	}
	if (g_flrc_fmt_main) {
		IDWriteTextFormat_Release(g_flrc_fmt_main);
		g_flrc_fmt_main = NULL;
	}
	if (g_flrc_dw) {
		IDWriteFactory_Release(g_flrc_dw);
		g_flrc_dw = NULL;
	}
	if (g_flrc_d2d) {
		ID2D1Factory_Release(g_flrc_d2d);
		g_flrc_d2d = NULL;
	}
}

static bool ensure_d2d_surface(void)
{
	UINT dpi;
	int pw;
	int ph;
	HDC scr;
	BITMAPINFO bmi;
	D2D1_RENDER_TARGET_PROPERTIES props;
	D2D1_COLOR_F init_col = { 1.0f, 1.0f, 1.0f, 1.0f };
	HRESULT hr;

	if (!g_flrc_hwnd)
		return false;

	if (!g_flrc_d2d) {
		hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
				       &IID_ID2D1Factory, NULL,
				       (void **)&g_flrc_d2d);
		if (FAILED(hr) || !g_flrc_d2d)
			return false;
	}
	if (!g_flrc_dw) {
		hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
					 &IID_IDWriteFactory,
					 (IUnknown **)&g_flrc_dw);
		if (FAILED(hr) || !g_flrc_dw)
			return false;
	}
	if (!g_flrc_fmt_main) {
		g_flrc_fmt_main = create_flrc_fmt(g_flrc_dw, 28.0f,
						  DWRITE_FONT_WEIGHT_BOLD);
		if (!g_flrc_fmt_main)
			return false;
	}
	if (!g_flrc_fmt_sub) {
		g_flrc_fmt_sub = create_flrc_fmt(g_flrc_dw, 17.5f,
						 DWRITE_FONT_WEIGHT_SEMI_BOLD);
		if (!g_flrc_fmt_sub)
			return false;
	}

	dpi = query_flrc_dpi(g_flrc_hwnd);
	pw = MulDiv(FLRC_DIP_W, (int)dpi, 96);
	ph = MulDiv(FLRC_DIP_H, (int)dpi, 96);
	if (pw < 320)
		pw = 320;
	if (ph < 64)
		ph = 64;

	if (g_flrc_rt && g_flrc_mem_dc && g_flrc_bits &&
	    g_flrc_phys_w == pw && g_flrc_phys_h == ph && g_flrc_dpi == dpi)
		return true;

	release_dib_surface();
	g_flrc_dpi = dpi;
	g_flrc_phys_w = pw;
	g_flrc_phys_h = ph;

	scr = GetDC(NULL);
	g_flrc_mem_dc = CreateCompatibleDC(scr);
	ReleaseDC(NULL, scr);
	if (!g_flrc_mem_dc)
		return false;

	memset(&bmi, 0, sizeof(bmi));
	bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
	bmi.bmiHeader.biWidth = pw;
	bmi.bmiHeader.biHeight = -ph;
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;

	g_flrc_dib = CreateDIBSection(g_flrc_mem_dc, &bmi, DIB_RGB_COLORS,
				      &g_flrc_bits, NULL, 0);
	if (!g_flrc_dib || !g_flrc_bits) {
		release_dib_surface();
		return false;
	}
	g_flrc_old_bmp = SelectObject(g_flrc_mem_dc, g_flrc_dib);

	memset(&props, 0, sizeof(props));
	props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
	props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	props.dpiX = (float)dpi;
	props.dpiY = (float)dpi;
	props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
	props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;

	hr = ID2D1Factory_CreateDCRenderTarget(g_flrc_d2d, &props, &g_flrc_rt);
	if (FAILED(hr) || !g_flrc_rt) {
		release_dib_surface();
		return false;
	}
	hr = ID2D1DCRenderTarget_CreateSolidColorBrush(
		g_flrc_rt, &init_col, NULL, &g_flrc_brush);
	if (FAILED(hr) || !g_flrc_brush) {
		release_dib_surface();
		return false;
	}
	return true;
}

/* 使用 Direct2D + DirectWrite 渲染完全透明背景、无轮廓无阴影的纯不透明双语歌词 */
static void paint_layered(void)
{
	HDC scr;
	RECT rc_bind;
	D2D1_COLOR_F clear_col = { 0.0f, 0.0f, 0.0f, 0.0f };
	D2D1_COLOR_F col_main;
	D2D1_COLOR_F col_sub;
	D2D1_RECT_F rc_main;
	D2D1_RECT_F rc_sub;
	const wchar_t *main_txt;
	bool has_trans = g_flrc_trans[0] != L'\0';
	SIZE sz;
	POINT pt_src = { 0, 0 };
	BLENDFUNCTION bf;
	HRESULT hr;

	if (!g_flrc_hwnd || !g_flrc_visible)
		return;
	if (!ensure_d2d_surface())
		return;

	memset(g_flrc_bits, 0, (size_t)g_flrc_phys_w * (size_t)g_flrc_phys_h * 4);
	rc_bind.left = 0;
	rc_bind.top = 0;
	rc_bind.right = g_flrc_phys_w;
	rc_bind.bottom = g_flrc_phys_h;

	hr = ID2D1DCRenderTarget_BindDC(g_flrc_rt, g_flrc_mem_dc, &rc_bind);
	if (FAILED(hr))
		return;

	ID2D1DCRenderTarget_BeginDraw(g_flrc_rt);
	ID2D1DCRenderTarget_SetTextAntialiasMode(
		g_flrc_rt, D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
	ID2D1DCRenderTarget_Clear(g_flrc_rt, &clear_col);

	main_txt = g_flrc_main[0] ? g_flrc_main : L"LumiGTK 桌面歌词";
	col_main = g_flrc_fg;
	col_main.a = 1.0f;

	rc_main.left = 16.0f;
	rc_main.right = (float)FLRC_DIP_W - 16.0f;
	rc_main.top = has_trans ? 8.0f : 18.0f;
	rc_main.bottom = has_trans ? 52.0f : ((float)FLRC_DIP_H - 16.0f);

	ID2D1SolidColorBrush_SetColor(g_flrc_brush, &col_main);
	ID2D1DCRenderTarget_DrawText(g_flrc_rt, main_txt,
				     (UINT32)wcslen(main_txt),
				     g_flrc_fmt_main, &rc_main,
				     (ID2D1Brush *)g_flrc_brush,
				     D2D1_DRAW_TEXT_OPTIONS_CLIP,
				     DWRITE_MEASURING_MODE_NATURAL);

	if (has_trans) {
		col_sub = g_flrc_sub;
		col_sub.a = 1.0f;
		rc_sub.left = 16.0f;
		rc_sub.right = (float)FLRC_DIP_W - 16.0f;
		rc_sub.top = 52.0f;
		rc_sub.bottom = (float)FLRC_DIP_H - 8.0f;
		ID2D1SolidColorBrush_SetColor(g_flrc_brush, &col_sub);
		ID2D1DCRenderTarget_DrawText(g_flrc_rt, g_flrc_trans,
					     (UINT32)wcslen(g_flrc_trans),
					     g_flrc_fmt_sub, &rc_sub,
					     (ID2D1Brush *)g_flrc_brush,
					     D2D1_DRAW_TEXT_OPTIONS_CLIP,
					     DWRITE_MEASURING_MODE_NATURAL);
	}

	hr = ID2D1DCRenderTarget_EndDraw(g_flrc_rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET) {
		release_dib_surface();
		return;
	}

	/*
	 * Win32 UpdateLayeredWindow 对 alpha == 0 像素自动穿透点击；
	 * 未锁定状态下为透明区写入不可见的 alpha=1（RGB 仍为 0，视觉 100% 透明无框），
	 * 以便鼠标在歌词任意处按下即可平滑拖动；锁定态保持 alpha=0 彻底穿透。
	 */
	if (!g_flrc_locked) {
		uint8_t *px = (uint8_t *)g_flrc_bits;
		size_t total = (size_t)g_flrc_phys_w * (size_t)g_flrc_phys_h;
		size_t i;

		for (i = 0; i < total; ++i) {
			uint8_t *p = px + i * 4;

			if (p[3] == 0)
				p[3] = 1;
		}
	}

	sz.cx = g_flrc_phys_w;
	sz.cy = g_flrc_phys_h;
	memset(&bf, 0, sizeof(bf));
	bf.BlendOp = AC_SRC_OVER;
	bf.SourceConstantAlpha = 255;
	bf.AlphaFormat = AC_SRC_ALPHA;

	scr = GetDC(NULL);
	UpdateLayeredWindow(g_flrc_hwnd, scr, NULL, &sz, g_flrc_mem_dc,
			    &pt_src, 0, &bf, ULW_ALPHA);
	ReleaseDC(NULL, scr);
}

static LRESULT CALLBACK flrc_mouse_ll_proc(int code, WPARAM wp, LPARAM lp)
{
	if (code == HC_ACTION &&
	    (wp == WM_RBUTTONDOWN || wp == WM_RBUTTONUP) &&
	    g_flrc_hwnd && g_flrc_visible && g_flrc_locked &&
	    !g_flrc_menu_open) {
		const MSLLHOOKSTRUCT *ms = (const MSLLHOOKSTRUCT *)lp;
		RECT rc;

		if (ms && GetWindowRect(g_flrc_hwnd, &rc) &&
		    PtInRect(&rc, ms->pt)) {
			if (wp == WM_RBUTTONDOWN) {
				g_hook_rdown_in_flrc = true;
				return 1;
			}
			g_hook_rdown_in_flrc = false;
			PostMessageW(g_flrc_hwnd, WM_APP_FLRC_MENU,
				     (WPARAM)ms->pt.x, (LPARAM)ms->pt.y);
			return 1;
		}
		if (wp == WM_RBUTTONUP && g_hook_rdown_in_flrc)
			g_hook_rdown_in_flrc = false;
	}
	return CallNextHookEx(g_flrc_hook, code, wp, lp);
}

static void sync_lock_mouse_hook(void)
{
	bool need = g_flrc_visible && g_flrc_locked && g_flrc_hwnd != NULL;

	if (need && !g_flrc_hook) {
		g_flrc_hook = SetWindowsHookExW(WH_MOUSE_LL,
						flrc_mouse_ll_proc,
						GetModuleHandleW(NULL), 0);
	} else if (!need && g_flrc_hook) {
		UnhookWindowsHookEx(g_flrc_hook);
		g_flrc_hook = NULL;
		g_hook_rdown_in_flrc = false;
	}
}

static void show_context_menu(HWND hwnd, const POINT *opt_pt)
{
	POINT pt;
	HMENU hm;

	if (g_flrc_menu_open)
		return;
	hm = CreatePopupMenu();
	if (!hm)
		return;
	if (opt_pt)
		pt = *opt_pt;
	else
		GetCursorPos(&pt);
	AppendMenuW(hm, MF_STRING, IDM_FLRC_LOCK,
		    g_flrc_locked ? L"解锁鼠标拖动" : L"锁定歌词（鼠标穿透）");
	AppendMenuW(hm, MF_STRING, IDM_FLRC_HIDE, L"隐藏桌面悬浮歌词");
	g_flrc_menu_open = true;
	SetForegroundWindow(hwnd);
	{
		UINT cmd = (UINT)TrackPopupMenu(
			hm, TPM_RETURNCMD | TPM_RIGHTBUTTON,
			pt.x, pt.y, 0, hwnd, NULL);

		PostMessageW(hwnd, WM_NULL, 0, 0);
		if (cmd == IDM_FLRC_LOCK && g_flrc_owner)
			PostMessageW(g_flrc_owner, WM_APP_FLOAT_LRC_CMD,
				     WIN_FLRC_TOGGLE_LOCK, 0);
		else if (cmd == IDM_FLRC_HIDE && g_flrc_owner)
			PostMessageW(g_flrc_owner, WM_APP_FLOAT_LRC_CMD,
				     WIN_FLRC_HIDE, 0);
	}
	g_flrc_menu_open = false;
	DestroyMenu(hm);
}

static LRESULT CALLBACK flrc_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_NCHITTEST:
		return g_flrc_locked ? HTTRANSPARENT : HTCLIENT;
	case WM_SETCURSOR:
		if (!g_flrc_locked && LOWORD(lp) == HTCLIENT) {
			SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
			return TRUE;
		}
		return DefWindowProcW(hwnd, msg, wp, lp);
	case WM_LBUTTONDOWN:
		if (!g_flrc_locked) {
			RECT rc;

			GetWindowRect(hwnd, &rc);
			GetCursorPos(&g_drag_cursor_start);
			g_drag_wnd_start.x = rc.left;
			g_drag_wnd_start.y = rc.top;
			g_flrc_dragging = true;
			SetCapture(hwnd);
		}
		return 0;
	case WM_MOUSEMOVE:
		if (g_flrc_dragging) {
			POINT pt;
			int nx;
			int ny;
			int vx;
			int vy;
			int vw;
			int vh;

			GetCursorPos(&pt);
			nx = g_drag_wnd_start.x + (pt.x - g_drag_cursor_start.x);
			ny = g_drag_wnd_start.y + (pt.y - g_drag_cursor_start.y);
			vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
			vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
			vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
			vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
			if (nx < vx - g_flrc_phys_w + 80)
				nx = vx - g_flrc_phys_w + 80;
			if (nx > vx + vw - 80)
				nx = vx + vw - 80;
			if (ny < vy)
				ny = vy;
			if (ny > vy + vh - 32)
				ny = vy + vh - 32;
			SetWindowPos(hwnd, HWND_TOPMOST, nx, ny, 0, 0,
				     SWP_NOSIZE | SWP_NOACTIVATE |
				     SWP_NOZORDER);
		}
		return 0;
	case WM_LBUTTONUP:
		if (g_flrc_dragging) {
			g_flrc_dragging = false;
			ReleaseCapture();
		}
		return 0;
	case WM_CAPTURECHANGED:
		g_flrc_dragging = false;
		return 0;
	case WM_RBUTTONUP:
	case WM_NCRBUTTONUP:
		show_context_menu(hwnd, NULL);
		return 0;
	case WM_APP_FLRC_MENU: {
		POINT pt = { (LONG)(intptr_t)wp, (LONG)(intptr_t)lp };

		show_context_menu(hwnd, &pt);
		return 0;
	}
	case WM_DPICHANGED:
		if (g_flrc_visible)
			paint_layered();
		return 0;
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
	{
		UINT dpi = query_flrc_dpi(owner);
		int pw = MulDiv(FLRC_DIP_W, (int)dpi, 96);
		int ph = MulDiv(FLRC_DIP_H, (int)dpi, 96);

		x = (sw - pw) / 2;
		y = sh - ph - MulDiv(96, (int)dpi, 96);
		if (y < 40)
			y = 40;
		g_flrc_hwnd = CreateWindowExW(
			WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
			WS_EX_NOACTIVATE,
			FLRC_CLASS, L"LumiGTK Lyrics", WS_POPUP,
			x, y, pw, ph, NULL, NULL,
			GetModuleHandleW(NULL), NULL);
	}
}

void win_float_lrc_show(HWND owner, bool show, bool locked)
{
	g_flrc_visible = show;
	g_flrc_locked = locked;
	if (!show) {
		if (g_flrc_dragging) {
			g_flrc_dragging = false;
			ReleaseCapture();
		}
		sync_lock_mouse_hook();
		if (g_flrc_hwnd)
			ShowWindow(g_flrc_hwnd, SW_HIDE);
		return;
	}
	ensure_flrc_window(owner);
	if (!g_flrc_hwnd)
		return;
	win_float_lrc_set_locked(locked);
	ShowWindow(g_flrc_hwnd, SW_SHOWNOACTIVATE);
	SetWindowPos(g_flrc_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
		     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
		     SWP_SHOWWINDOW);
	sync_lock_mouse_hook();
	paint_layered();
}

void win_float_lrc_set_locked(bool locked)
{
	LONG_PTR ex;

	g_flrc_locked = locked;
	if (locked && g_flrc_dragging) {
		g_flrc_dragging = false;
		ReleaseCapture();
	}
	if (!g_flrc_hwnd)
		return;
	ex = GetWindowLongPtrW(g_flrc_hwnd, GWL_EXSTYLE);
	if (locked)
		ex |= WS_EX_TRANSPARENT;
	else
		ex &= ~WS_EX_TRANSPARENT;
	SetWindowLongPtrW(g_flrc_hwnd, GWL_EXSTYLE, ex);
	sync_lock_mouse_hook();
	if (g_flrc_visible)
		paint_layered();
}

void win_float_lrc_update(const wchar_t *primary, const wchar_t *trans,
			  const struct win_palette *pal)
{
	wchar_t nm[256];
	wchar_t nt[256];
	D2D1_COLOR_F nfg = g_flrc_fg;
	D2D1_COLOR_F nsub = g_flrc_sub;
	bool changed;

	win_swprintf(nm, 256, L"%ls", primary ? primary : L"");
	win_swprintf(nt, 256, L"%ls", trans ? trans : L"");
	if (pal) {
		nfg = pal->primary;
		nfg.a = 1.0f;
		nsub = pal->on_surface;
		nsub.a = 1.0f;
	}
	changed = wcscmp(nm, g_flrc_main) != 0 ||
		  wcscmp(nt, g_flrc_trans) != 0 ||
		  !color_near_eq(nfg, g_flrc_fg) ||
		  !color_near_eq(nsub, g_flrc_sub);
	if (!changed)
		return;
	win_swprintf(g_flrc_main, 256, L"%ls", nm);
	win_swprintf(g_flrc_trans, 256, L"%ls", nt);
	g_flrc_fg = nfg;
	g_flrc_sub = nsub;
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
	g_flrc_dragging = false;
	sync_lock_mouse_hook();
	release_d2d_resources();
	if (g_flrc_hwnd) {
		DestroyWindow(g_flrc_hwnd);
		g_flrc_hwnd = NULL;
	}
}
