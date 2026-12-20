/* SPDX-License-Identifier: GPL-3.0-only */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_common.h"
#include "win_dialogs.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE	20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE	33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND			2
#endif

static float get_dpi_scale(HWND hwnd)
{
	UINT dpi = GetDpiForWindow(hwnd);

	return dpi > 0 ? (float)dpi / 96.0f : 1.0f;
}

static void apply_dwm_chrome(HWND hwnd, bool dark)
{
	BOOL val = dark ? TRUE : FALSE;
	DWORD corner = DWMWCP_ROUND;

	DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &val,
			      sizeof(val));
	DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner,
			      sizeof(corner));
}

static COLORREF d2d_to_colorref(D2D1_COLOR_F c)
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

/* ---------- 系统原生壁纸选择对话框 ---------- */

bool win_pick_wallpaper(HWND owner, wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"图片 (*.png;*.jpg;*.jpeg;*.webp;*.bmp)",
		  L"*.png;*.jpg;*.jpeg;*.webp;*.bmp" },
		{ L"所有文件 (*.*)", L"*.*" },
	};
	IFileOpenDialog *dlg = NULL;
	IShellItem *item = NULL;
	PWSTR path = NULL;
	HRESULT hr;
	bool ok = false;

	if (!out || cap == 0)
		return false;
	hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
			      &IID_IFileOpenDialog, (void **)&dlg);
	if (FAILED(hr) || !dlg)
		return false;

	IFileOpenDialog_SetTitle(dlg, L"选择壁纸");
	IFileOpenDialog_SetFileTypes(dlg, 2, filters);
	IFileOpenDialog_SetFileTypeIndex(dlg, 1);

	/* 用户取消或打开失败：直接释放对话框 */
	hr = IFileOpenDialog_Show(dlg, owner);
	if (FAILED(hr))
		goto out_dlg;

	hr = IFileOpenDialog_GetResult(dlg, &item);
	if (FAILED(hr) || !item)
		goto out_dlg;

	hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path);
	if (SUCCEEDED(hr) && path) {
		_snwprintf(out, cap, L"%ls", path);
		out[cap - 1] = L'\0';
		CoTaskMemFree(path);
		ok = true;
	}
	IShellItem_Release(item);
out_dlg:
	/* 释放 COM 文件对话框 */
	IFileOpenDialog_Release(dlg);
	return ok;
}

/* ---------- Material Design 3 模态重命名对话框 ---------- */

#define ID_RENAME_EDIT		101

enum rename_hit {
	RHIT_NONE = 0,
	RHIT_OK,
	RHIT_CANCEL,
};

struct rename_state {
	HWND			hwnd;
	HWND			edit;
	struct win_gfx		*gfx;
	struct win_palette	pal;
	ID2D1HwndRenderTarget	*rt;
	ID2D1SolidColorBrush	*br;
	HFONT			font;
	HBRUSH			edit_brush;
	COLORREF		fg_col;
	COLORREF		edit_col;
	wchar_t			*out;
	size_t			cap;
	enum rename_hit		hover;
	bool			accepted;
	bool			done;
	D2D1_RECT_F		rc_field;
	D2D1_RECT_F		rc_cancel;
	D2D1_RECT_F		rc_ok;
};

static WNDPROC orig_edit_proc;

static void rename_discard_rt(struct rename_state *st)
{
	if (st->br) {
		ID2D1SolidColorBrush_Release(st->br);
		st->br = NULL;
	}
	if (st->rt) {
		ID2D1HwndRenderTarget_Release(st->rt);
		st->rt = NULL;
	}
}

static bool rename_ensure_rt(struct rename_state *st)
{
	RECT cr;
	D2D1_RENDER_TARGET_PROPERTIES rtp = { 0 };
	D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp = { 0 };
	D2D1_COLOR_F black = { 0.0f, 0.0f, 0.0f, 1.0f };
	UINT dpi;

	if (st->rt)
		return true;
	GetClientRect(st->hwnd, &cr);
	dpi = GetDpiForWindow(st->hwnd);
	rtp.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
	rtp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	rtp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	rtp.dpiX = (float)(dpi ? dpi : 96);
	rtp.dpiY = rtp.dpiX;
	hrtp.hwnd = st->hwnd;
	hrtp.pixelSize.width = (UINT32)(cr.right > 0 ? cr.right : 1);
	hrtp.pixelSize.height = (UINT32)(cr.bottom > 0 ? cr.bottom : 1);

	if (FAILED(ID2D1Factory_CreateHwndRenderTarget(st->gfx->d2d, &rtp,
						       &hrtp, &st->rt)))
		return false;
	if (FAILED(ID2D1HwndRenderTarget_CreateSolidColorBrush(st->rt, &black,
							       NULL,
							       &st->br))) {
		rename_discard_rt(st);
		return false;
	}
	return true;
}

static void rename_paint(struct rename_state *st)
{
	RECT cr;
	float sc = get_dpi_scale(st->hwnd);
	float w, h;
	HRESULT hr;

	if (!rename_ensure_rt(st))
		return;
	GetClientRect(st->hwnd, &cr);
	w = (float)cr.right / sc;
	h = (float)cr.bottom / sc;

	st->rc_field = win_d2d_rect(22.0f, 52.0f, w - 44.0f, 42.0f);
	st->rc_ok = win_d2d_rect(w - 22.0f - 88.0f, h - 20.0f - 36.0f,
				 88.0f, 36.0f);
	st->rc_cancel = win_d2d_rect(st->rc_ok.left - 10.0f - 78.0f,
				     h - 20.0f - 36.0f, 78.0f, 36.0f);

	ID2D1HwndRenderTarget_BeginDraw(st->rt);
	ID2D1HwndRenderTarget_Clear(st->rt, &st->pal.surface_high);

	win_draw_text(st->rt, st->br, st->gfx->fmt_title, L"重命名曲目",
		      win_d2d_rect(22.0f, 16.0f, w - 44.0f, 26.0f),
		      st->pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);

	/* M3 Outlined 输入框容器 */
	win_draw_round_fill(st->rt, st->br, st->rc_field, 12.0f,
			    st->pal.surface_lowest);
	win_draw_round_stroke(st->rt, st->br, st->rc_field, 12.0f, 1.8f,
			      st->pal.primary);

	/* 取消（Text 胶囊按钮）与确定（Filled 主色胶囊按钮） */
	if (st->hover == RHIT_CANCEL)
		win_draw_pill_fill(st->rt, st->br, st->rc_cancel,
				   st->pal.state_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"取消",
		      st->rc_cancel, st->pal.primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	win_draw_pill_fill(st->rt, st->br, st->rc_ok, st->pal.primary);
	if (st->hover == RHIT_OK)
		win_draw_pill_fill(st->rt, st->br, st->rc_ok,
				   st->pal.state_primary_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"确定",
		      st->rc_ok, st->pal.on_primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	hr = ID2D1HwndRenderTarget_EndDraw(st->rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		rename_discard_rt(st);
}

static LRESULT CALLBACK rename_edit_proc(HWND hwnd, UINT msg, WPARAM wp,
					 LPARAM lp)
{
	if (msg == WM_KEYDOWN) {
		if (wp == VK_RETURN) {
			SendMessageW(GetParent(hwnd), WM_USER + 1, 1, 0);
			return 0;
		}
		if (wp == VK_ESCAPE) {
			SendMessageW(GetParent(hwnd), WM_USER + 1, 0, 0);
			return 0;
		}
	}
	return CallWindowProcW(orig_edit_proc, hwnd, msg, wp, lp);
}

static LRESULT CALLBACK rename_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
					LPARAM lp)
{
	struct rename_state *st =
		(struct rename_state *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	float sc;

	if (!st)
		return DefWindowProcW(hwnd, msg, wp, lp);
	sc = get_dpi_scale(hwnd);

	switch (msg) {
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT: {
		PAINTSTRUCT ps;

		BeginPaint(hwnd, &ps);
		rename_paint(st);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_CTLCOLOREDIT:
		SetTextColor((HDC)wp, st->fg_col);
		SetBkColor((HDC)wp, st->edit_col);
		return (LRESULT)st->edit_brush;
	case WM_MOUSEMOVE: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;
		enum rename_hit nh = RHIT_NONE;

		if (win_pt_in_rect(x, y, st->rc_ok))
			nh = RHIT_OK;
		else if (win_pt_in_rect(x, y, st->rc_cancel))
			nh = RHIT_CANCEL;
		if (nh != st->hover) {
			st->hover = nh;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_LBUTTONUP: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;

		if (win_pt_in_rect(x, y, st->rc_ok))
			SendMessageW(hwnd, WM_USER + 1, 1, 0);
		else if (win_pt_in_rect(x, y, st->rc_cancel))
			SendMessageW(hwnd, WM_USER + 1, 0, 0);
		return 0;
	}
	case WM_USER + 1:
		if (wp == 1) {
			GetWindowTextW(st->edit, st->out, (int)st->cap);
			st->accepted = true;
		}
		st->done = true;
		DestroyWindow(hwnd);
		return 0;
	case WM_CLOSE:
		st->done = true;
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		rename_discard_rt(st);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static void ensure_rename_class(HINSTANCE inst)
{
	static bool registered;
	WNDCLASSW wc = { 0 };

	if (registered)
		return;
	wc.lpfnWndProc = rename_wnd_proc;
	wc.hInstance = inst;
	wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
	wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
	wc.lpszClassName = L"LumigtkRenameDlg";
	RegisterClassW(&wc);
	registered = true;
}

bool win_open_rename_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const wchar_t *old_title, wchar_t *out_title,
			    size_t cap)
{
	HINSTANCE inst = GetModuleHandleW(NULL);
	struct rename_state st = { 0 };
	bool dark = cfg->mode == WIN_THEME_DARK;
	float sc = get_dpi_scale(owner);
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	RECT wr = { 0, 0, (LONG)(420 * sc), (LONG)(166 * sc) };
	RECT orc;
	MSG msg;

	ensure_rename_class(inst);
	st.gfx = gfx;
	st.out = out_title;
	st.cap = cap;
	win_palette_compute(cfg, &st.pal);
	st.edit_col = d2d_to_colorref(st.pal.surface_lowest);
	st.fg_col = d2d_to_colorref(st.pal.on_surface);
	st.edit_brush = CreateSolidBrush(st.edit_col);
	st.font = CreateFontW(-(int)(15 * sc), 0, 0, 0, FW_NORMAL, FALSE,
			      FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
			      CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
			      DEFAULT_PITCH, L"Segoe UI Variable");

	AdjustWindowRectExForDpi(&wr, style, FALSE, WS_EX_DLGMODALFRAME,
				 GetDpiForWindow(owner));
	GetWindowRect(owner, &orc);
	st.hwnd = CreateWindowExW(
		WS_EX_DLGMODALFRAME, L"LumigtkRenameDlg", L"重命名", style,
		orc.left + (orc.right - orc.left - (wr.right - wr.left)) / 2,
		orc.top + (orc.bottom - orc.top - (wr.bottom - wr.top)) / 2,
		wr.right - wr.left, wr.bottom - wr.top,
		owner, NULL, inst, NULL);
	if (!st.hwnd) {
		/* 创建窗口失败：释放字体与画刷 */
		goto out_res;
	}

	SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, (LONG_PTR)&st);
	apply_dwm_chrome(st.hwnd, dark);

	st.edit = CreateWindowExW(
		0, L"EDIT", old_title, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
		(int)(34 * sc), (int)(62 * sc), (int)(352 * sc),
		(int)(24 * sc), st.hwnd, (HMENU)ID_RENAME_EDIT, inst, NULL);
	SendMessageW(st.edit, WM_SETFONT, (WPARAM)st.font, TRUE);
	orig_edit_proc = (WNDPROC)SetWindowLongPtrW(
		st.edit, GWLP_WNDPROC, (LONG_PTR)rename_edit_proc);

	EnableWindow(owner, FALSE);
	ShowWindow(st.hwnd, SW_SHOW);
	UpdateWindow(st.hwnd);
	SetFocus(st.edit);
	SendMessageW(st.edit, EM_SETSEL, 0, -1);

	while (!st.done && GetMessageW(&msg, NULL, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	EnableWindow(owner, TRUE);
	SetForegroundWindow(owner);

out_res:
	/* 释放重命名对话框使用的字体与画刷 */
	DeleteObject(st.font);
	DeleteObject(st.edit_brush);
	return st.accepted;
}

/* ---------- Material Design 3 Direct2D 设置窗口 ---------- */

enum settings_hit {
	SHIT_NONE = 0,
	SHIT_LIGHT,
	SHIT_DARK,
	SHIT_SEED,
	SHIT_PICK_WP,
	SHIT_CLEAR_WP,
	SHIT_ALPHA,
	SHIT_AUTOPLAY,
	SHIT_OPEN_DIR,
};

struct settings_win_state {
	HWND			hwnd;
	HWND			owner;
	struct win_gfx		*gfx;
	struct win_settings	*cfg;
	win_settings_changed_fn	on_changed;
	void			*ctx;
	ID2D1HwndRenderTarget	*rt;
	ID2D1SolidColorBrush	*br;
	wchar_t			audio_dir[WIN_PATH_CAP];
	enum settings_hit	hover;
	int			hover_seed;
	bool			dragging_alpha;

	/* 逻辑布局矩形（DIP） */
	D2D1_RECT_F		rc_card_theme;
	D2D1_RECT_F		rc_seg_mode;
	D2D1_RECT_F		rc_seeds[WIN_MONET_PRESET_COUNT];
	D2D1_RECT_F		rc_card_wp;
	D2D1_RECT_F		rc_pick;
	D2D1_RECT_F		rc_clear;
	D2D1_RECT_F		rc_alpha;
	D2D1_RECT_F		rc_card_lib;
	D2D1_RECT_F		rc_autoplay;
	D2D1_RECT_F		rc_open_dir;
};

static struct settings_win_state *swin;

static void swin_discard_rt(struct settings_win_state *s)
{
	if (s->br) {
		ID2D1SolidColorBrush_Release(s->br);
		s->br = NULL;
	}
	if (s->rt) {
		ID2D1HwndRenderTarget_Release(s->rt);
		s->rt = NULL;
	}
}

static bool swin_ensure_rt(struct settings_win_state *s)
{
	RECT cr;
	D2D1_RENDER_TARGET_PROPERTIES rtp = { 0 };
	D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp = { 0 };
	D2D1_COLOR_F black = { 0.0f, 0.0f, 0.0f, 1.0f };
	UINT dpi;

	if (s->rt)
		return true;
	GetClientRect(s->hwnd, &cr);
	dpi = GetDpiForWindow(s->hwnd);
	rtp.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
	rtp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	rtp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	rtp.dpiX = (float)(dpi ? dpi : 96);
	rtp.dpiY = rtp.dpiX;
	hrtp.hwnd = s->hwnd;
	hrtp.pixelSize.width = (UINT32)(cr.right > 0 ? cr.right : 1);
	hrtp.pixelSize.height = (UINT32)(cr.bottom > 0 ? cr.bottom : 1);

	if (FAILED(ID2D1Factory_CreateHwndRenderTarget(s->gfx->d2d, &rtp,
						       &hrtp, &s->rt)))
		return false;
	if (FAILED(ID2D1HwndRenderTarget_CreateSolidColorBrush(s->rt, &black,
							       NULL, &s->br))) {
		swin_discard_rt(s);
		return false;
	}
	return true;
}

static void swin_layout(struct settings_win_state *s, float w)
{
	float pad = 16.0f;
	float cw = w - pad * 2.0f;
	float rx = w - pad - 16.0f;
	int i;

	/* 卡片 1：外观与 Monet 种子色 */
	s->rc_card_theme = win_d2d_rect(pad, 16.0f, cw, 122.0f);
	s->rc_seg_mode = win_d2d_rect(rx - 156.0f, 30.0f, 156.0f, 36.0f);
	for (i = 0; i < WIN_MONET_PRESET_COUNT; ++i) {
		float sx = rx - (float)(WIN_MONET_PRESET_COUNT - i) * 34.0f +
			   8.0f;

		s->rc_seeds[i] = win_d2d_rect(sx, 86.0f, 26.0f, 26.0f);
	}

	/* 卡片 2：壁纸与面板透明度 */
	s->rc_card_wp = win_d2d_rect(pad, 150.0f, cw, 126.0f);
	s->rc_clear = win_d2d_rect(rx - 68.0f, 168.0f, 68.0f, 36.0f);
	s->rc_pick = win_d2d_rect(s->rc_clear.left - 8.0f - 92.0f, 168.0f,
				  92.0f, 36.0f);
	s->rc_alpha = win_d2d_rect(rx - 192.0f, 226.0f, 192.0f, 28.0f);

	/* 卡片 3：播放与歌曲目录 */
	s->rc_card_lib = win_d2d_rect(pad, 288.0f, cw, 134.0f);
	s->rc_autoplay = win_d2d_rect(rx - 52.0f, 304.0f, 52.0f, 32.0f);
	s->rc_open_dir = win_d2d_rect(rx - 92.0f, 354.0f, 92.0f, 36.0f);
}

static const wchar_t *wp_basename(const wchar_t *path)
{
	const wchar_t *p1;
	const wchar_t *p2;

	if (!path || !*path)
		return L"未设置壁纸";
	p1 = wcsrchr(path, L'\\');
	p2 = wcsrchr(path, L'/');
	if (p2 && (!p1 || p2 > p1))
		p1 = p2;
	return p1 ? p1 + 1 : path;
}

static void swin_draw_card(struct settings_win_state *s,
			   const struct win_palette *pal, D2D1_RECT_F rc)
{
	win_draw_round_fill(s->rt, s->br, rc, 20.0f, pal->surface_low);
	win_draw_round_stroke(s->rt, s->br, rc, 20.0f, 1.0f,
			      pal->outline_variant);
}

static void swin_draw_pill_btn(struct settings_win_state *s,
			       const struct win_palette *pal, D2D1_RECT_F rc,
			       const wchar_t *label, bool tonal, bool hovered)
{
	D2D1_COLOR_F fg = tonal ? pal->on_secondary_container : pal->primary;

	if (tonal) {
		win_draw_pill_fill(s->rt, s->br, rc, pal->secondary_container);
	} else {
		win_draw_pill_stroke(s->rt, s->br, rc, 1.2f, pal->outline);
	}
	if (hovered)
		win_draw_pill_fill(s->rt, s->br, rc, pal->state_hover);
	win_draw_text(s->rt, s->br, s->gfx->fmt_label, label, rc, fg,
		      DWRITE_TEXT_ALIGNMENT_CENTER);
}

static bool seed_matches(const int a[3], const int b[3])
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

static void swin_paint_theme_card(struct settings_win_state *s,
				  const struct win_palette *pal, float tx)
{
	bool dark = s->cfg->mode == WIN_THEME_DARK;
	int hover_seg = s->hover == SHIT_LIGHT ? 0
			: (s->hover == SHIT_DARK ? 1 : -1);
	int i;

	swin_draw_card(s, pal, s->rc_card_theme);
	win_draw_text(s->rt, s->br, s->gfx->fmt_header, L"主题外观",
		      win_d2d_rect(tx, 30.0f, 160.0f, 36.0f), pal->on_surface,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_segmented_2(s->rt, s->gfx, s->br, s->rc_seg_mode,
			     L"浅色", L"深色", dark ? 1 : 0, hover_seg, pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"动态主题色",
		      win_d2d_rect(tx, 84.0f, 140.0f, 30.0f), pal->on_surface,
		      DWRITE_TEXT_ALIGNMENT_LEADING);

	/* 自适应色板圆点（浅色 tone 76 / 深色 tone 52，主色高亮环） */
	for (i = 0; i < WIN_MONET_PRESET_COUNT; ++i) {
		int rgb[3];
		D2D1_COLOR_F col;
		D2D1_RECT_F rc = s->rc_seeds[i];
		bool active;

		win_monet_preset_rgb(i, rgb);
		col = win_monet_swatch_color(rgb, dark);
		active = seed_matches(s->cfg->colors[0], rgb);
		if (active) {
			D2D1_RECT_F ring = win_rect_scale(rc, 1.24f);

			win_draw_circle_stroke(s->rt, s->br, ring, 2.2f,
					       pal->primary);
		} else if (s->hover == SHIT_SEED && s->hover_seed == i) {
			D2D1_RECT_F ring = win_rect_scale(rc, 1.18f);

			win_draw_circle_stroke(s->rt, s->br, ring, 1.5f,
					       pal->outline);
		}
		win_draw_circle_fill(s->rt, s->br, rc, col);
	}
}

static void swin_paint_wp_card(struct settings_win_state *s,
			       const struct win_palette *pal, float tx)
{
	double t = (s->cfg->panel_alpha - 0.3) / 0.7;
	wchar_t pct[40];

	if (t < 0.0)
		t = 0.0;
	if (t > 1.0)
		t = 1.0;

	swin_draw_card(s, pal, s->rc_card_wp);
	win_draw_text(s->rt, s->br, s->gfx->fmt_header, L"背景壁纸",
		      win_d2d_rect(tx, 162.0f, s->rc_pick.left - tx - 10.0f,
				   22.0f),
		      pal->on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      wp_basename(s->cfg->wallpaper),
		      win_d2d_rect(tx, 186.0f, s->rc_pick.left - tx - 10.0f,
				   20.0f),
		      pal->on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);

	swin_draw_pill_btn(s, pal, s->rc_pick, L"选择壁纸", true,
			   s->hover == SHIT_PICK_WP);
	swin_draw_pill_btn(s, pal, s->rc_clear, L"清除", false,
			   s->hover == SHIT_CLEAR_WP);

	_snwprintf(pct, 40, L"面板不透明度 (%d%%)",
		   (int)(s->cfg->panel_alpha * 100.0 + 0.5));
	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, pct,
		      win_d2d_rect(tx, 226.0f, 180.0f, 28.0f), pal->on_surface,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_wavy_scrubber(
		s->rt, s->gfx, s->br, s->rc_alpha, t, 0.0f, 0.0f,
		s->hover == SHIT_ALPHA || s->dragging_alpha, pal);
}

static void swin_paint(struct settings_win_state *s)
{
	struct win_palette pal;
	RECT cr;
	float sc = get_dpi_scale(s->hwnd);
	float w;
	float tx = 32.0f;
	HRESULT hr;

	if (!swin_ensure_rt(s))
		return;
	GetClientRect(s->hwnd, &cr);
	w = (float)cr.right / sc;
	swin_layout(s, w);
	win_palette_compute(s->cfg, &pal);

	ID2D1HwndRenderTarget_BeginDraw(s->rt);
	ID2D1HwndRenderTarget_Clear(s->rt, &pal.surface);

	swin_paint_theme_card(s, &pal, tx);
	swin_paint_wp_card(s, &pal, tx);

	/* 卡片 3：播放与曲库目录 */
	swin_draw_card(s, &pal, s->rc_card_lib);
	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"导入后自动播放",
		      win_d2d_rect(tx, 304.0f, 220.0f, 32.0f), pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br, s->rc_autoplay,
			   s->cfg->autoplay_import,
			   s->hover == SHIT_AUTOPLAY, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_header,
		      L"歌曲目录（重装不会清除）",
		      win_d2d_rect(tx, 354.0f,
				   s->rc_open_dir.left - tx - 10.0f, 24.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	swin_draw_pill_btn(s, &pal, s->rc_open_dir, L"打开目录", true,
			   s->hover == SHIT_OPEN_DIR);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small, s->audio_dir,
		      win_d2d_rect(tx, 386.0f, w - 64.0f, 22.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);

	hr = ID2D1HwndRenderTarget_EndDraw(s->rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		swin_discard_rt(s);
}

static enum settings_hit swin_hit(struct settings_win_state *s, float x,
				  float y, int *out_seed)
{
	int i;

	if (out_seed)
		*out_seed = -1;
	if (win_pt_in_rect(x, y, s->rc_seg_mode)) {
		float mx = (s->rc_seg_mode.left + s->rc_seg_mode.right) * 0.5f;

		return x < mx ? SHIT_LIGHT : SHIT_DARK;
	}
	for (i = 0; i < WIN_MONET_PRESET_COUNT; ++i) {
		if (win_pt_in_circle(x, y, s->rc_seeds[i])) {
			if (out_seed)
				*out_seed = i;
			return SHIT_SEED;
		}
	}
	if (win_pt_in_rect(x, y, s->rc_pick))
		return SHIT_PICK_WP;
	if (win_pt_in_rect(x, y, s->rc_clear))
		return SHIT_CLEAR_WP;
	if (win_pt_in_rect(x, y, s->rc_alpha))
		return SHIT_ALPHA;
	if (win_pt_in_rect(x, y, s->rc_autoplay))
		return SHIT_AUTOPLAY;
	if (win_pt_in_rect(x, y, s->rc_open_dir))
		return SHIT_OPEN_DIR;
	return SHIT_NONE;
}

static void swin_update_alpha(struct settings_win_state *s, float x)
{
	float x0 = s->rc_alpha.left + 4.0f;
	float span = (s->rc_alpha.right - 4.0f) - x0;
	double t = span > 0.0f ? (double)(x - x0) / span : 0.0;

	if (t < 0.0)
		t = 0.0;
	if (t > 1.0)
		t = 1.0;
	s->cfg->panel_alpha = 0.3 + t * 0.7;
	if (s->on_changed)
		s->on_changed(false, s->ctx);
	InvalidateRect(s->hwnd, NULL, FALSE);
}

static void swin_handle_click(struct settings_win_state *s, float x, float y)
{
	int seed = -1;
	enum settings_hit h = swin_hit(s, x, y, &seed);
	wchar_t path[WIN_PATH_CAP] = { 0 };

	switch (h) {
	case SHIT_LIGHT:
		s->cfg->mode = WIN_THEME_LIGHT;
		apply_dwm_chrome(s->hwnd, false);
		s->on_changed(false, s->ctx);
		break;
	case SHIT_DARK:
		s->cfg->mode = WIN_THEME_DARK;
		apply_dwm_chrome(s->hwnd, true);
		s->on_changed(false, s->ctx);
		break;
	case SHIT_SEED:
		if (seed >= 0) {
			/* 静默切换 Monet 种子色，不弹 Toast */
			win_monet_preset_rgb(seed, s->cfg->colors[0]);
			s->on_changed(false, s->ctx);
		}
		break;
	case SHIT_PICK_WP:
		if (win_pick_wallpaper(s->hwnd, path, WIN_PATH_CAP)) {
			win_settings_set_wallpaper(s->cfg, path);
			s->on_changed(true, s->ctx);
		}
		break;
	case SHIT_CLEAR_WP:
		win_settings_clear_wallpaper(s->cfg);
		s->on_changed(true, s->ctx);
		break;
	case SHIT_ALPHA:
		s->dragging_alpha = true;
		SetCapture(s->hwnd);
		swin_update_alpha(s, x);
		break;
	case SHIT_AUTOPLAY:
		s->cfg->autoplay_import = !s->cfg->autoplay_import;
		s->on_changed(false, s->ctx);
		break;
	case SHIT_OPEN_DIR:
		ShellExecuteW(s->hwnd, L"open", s->audio_dir, NULL, NULL,
			      SW_SHOWNORMAL);
		break;
	default:
		return;
	}
	InvalidateRect(s->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
					  LPARAM lp)
{
	struct settings_win_state *s = swin;
	float sc;

	if (!s || s->hwnd != hwnd)
		return DefWindowProcW(hwnd, msg, wp, lp);

	sc = get_dpi_scale(hwnd);
	switch (msg) {
	case WM_PAINT: {
		PAINTSTRUCT ps;

		BeginPaint(hwnd, &ps);
		swin_paint(s);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_SIZE:
		if (s->rt) {
			D2D1_SIZE_U sz = { LOWORD(lp), HIWORD(lp) };

			ID2D1HwndRenderTarget_Resize(s->rt, &sz);
		}
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	case WM_MOUSEMOVE: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;
		int seed = -1;
		enum settings_hit nh;

		if (s->dragging_alpha) {
			swin_update_alpha(s, x);
			return 0;
		}
		nh = swin_hit(s, x, y, &seed);
		if (nh != s->hover || seed != s->hover_seed) {
			s->hover = nh;
			s->hover_seed = seed;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_LBUTTONDOWN:
		swin_handle_click(s, (float)GET_X_LPARAM(lp) / sc,
				  (float)GET_Y_LPARAM(lp) / sc);
		return 0;
	case WM_LBUTTONUP:
		if (s->dragging_alpha) {
			s->dragging_alpha = false;
			ReleaseCapture();
			win_settings_save(s->cfg);
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_DESTROY:
		swin_discard_rt(s);
		free(s);
		swin = NULL;
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void win_settings_open(HWND owner, struct win_gfx *gfx,
		       struct win_settings *cfg,
		       win_settings_changed_fn on_changed, void *ctx)
{
	static bool registered;
	HINSTANCE inst = GetModuleHandleW(NULL);
	float sc = get_dpi_scale(owner);
	RECT wr = { 0, 0, (LONG)(480 * sc), (LONG)(438 * sc) };
	RECT orc;
	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;

	if (swin && swin->hwnd) {
		ShowWindow(swin->hwnd, SW_RESTORE);
		SetForegroundWindow(swin->hwnd);
		return;
	}
	if (!registered) {
		WNDCLASSW wc = { 0 };

		wc.lpfnWndProc = settings_wnd_proc;
		wc.hInstance = inst;
		wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.lpszClassName = L"LumigtkSettingsWin";
		RegisterClassW(&wc);
		registered = true;
	}

	swin = calloc(1, sizeof(*swin));
	if (!swin)
		return;
	swin->owner = owner;
	swin->gfx = gfx;
	swin->cfg = cfg;
	swin->on_changed = on_changed;
	swin->ctx = ctx;
	swin->hover_seed = -1;
	win_audio_dir(swin->audio_dir, WIN_PATH_CAP);

	AdjustWindowRectExForDpi(&wr, style, FALSE, 0,
				 GetDpiForWindow(owner));
	GetWindowRect(owner, &orc);
	swin->hwnd = CreateWindowExW(
		0, L"LumigtkSettingsWin", L"设置", style,
		orc.left + (orc.right - orc.left - (wr.right - wr.left)) / 2,
		orc.top + (orc.bottom - orc.top - (wr.bottom - wr.top)) / 2,
		wr.right - wr.left, wr.bottom - wr.top,
		owner, NULL, inst, NULL);
	if (!swin->hwnd) {
		free(swin);
		swin = NULL;
		return;
	}
	apply_dwm_chrome(swin->hwnd, cfg->mode == WIN_THEME_DARK);
	ShowWindow(swin->hwnd, SW_SHOW);
	UpdateWindow(swin->hwnd);
}

void win_settings_close(void)
{
	if (swin && swin->hwnd)
		DestroyWindow(swin->hwnd);
}
