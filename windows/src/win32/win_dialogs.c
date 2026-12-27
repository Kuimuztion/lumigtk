/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Material Design 3 原生弹窗与可滚动设置窗口：
 * - 文件选择/保存对话框（壁纸、本地音频、cookies.txt、导出音频）
 * - M3 重命名 / 删除确认 / 手动导入音乐对话框
 * - M3 可滚动 4 卡片设置窗口（外观与 6 球自定义色盘、播放体验、曲库存储、解析组件）
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_backup.h"
#include "win_colorpicker.h"
#include "win_common.h"
#include "win_covers.h"
#include "win_dialogs.h"
#include "win_messages.h"
#include "win_playlists.h"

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

	r = r < 0 ? 0 : (r > 255 ? 255 : r);
	g = g < 0 ? 0 : (g > 255 ? 255 : g);
	b = b < 0 ? 0 : (b > 255 ? 255 : b);
	return RGB(r, g, b);
}

/* 居中于父窗口并钳制在目标显示器工作区内，避免弹窗越出屏幕边缘 */
static void calc_centered_pos(HWND owner, int pw, int ph, int *ox, int *oy)
{
	RECT orc = { 0 };
	MONITORINFO mi = { 0 };
	HMONITOR mon;
	int px, py;

	mi.cbSize = sizeof(mi);

	GetWindowRect(owner, &orc);
	px = orc.left + (orc.right - orc.left - pw) / 2;
	py = orc.top + (orc.bottom - orc.top - ph) / 2;
	mon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
	if (GetMonitorInfoW(mon, &mi)) {
		if (px + pw > mi.rcWork.right)
			px = mi.rcWork.right - pw;
		if (py + ph > mi.rcWork.bottom)
			py = mi.rcWork.bottom - ph;
		if (px < mi.rcWork.left)
			px = mi.rcWork.left;
		if (py < mi.rcWork.top)
			py = mi.rcWork.top;
	}
	*ox = px;
	*oy = py;
}

/* ---------- 通用系统原生文件打开/保存对话框 ---------- */

static bool pick_file_open(HWND owner, const wchar_t *title,
			   const COMDLG_FILTERSPEC *filters, UINT nfilters,
			   wchar_t *out, size_t cap)
{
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

	IFileOpenDialog_SetTitle(dlg, title);
	IFileOpenDialog_SetFileTypes(dlg, nfilters, filters);
	IFileOpenDialog_SetFileTypeIndex(dlg, 1);

	hr = IFileOpenDialog_Show(dlg, owner);
	if (FAILED(hr))
		goto out_dlg;

	hr = IFileOpenDialog_GetResult(dlg, &item);
	if (FAILED(hr) || !item)
		goto out_dlg;

	hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path);
	if (SUCCEEDED(hr) && path) {
		win_swprintf(out, cap, L"%ls", path);
		out[cap - 1] = L'\0';
		CoTaskMemFree(path);
		ok = true;
	}
	IShellItem_Release(item);
out_dlg:
	IFileOpenDialog_Release(dlg);
	return ok;
}

bool win_pick_wallpaper(HWND owner, wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"图片 (*.png;*.jpg;*.jpeg;*.webp;*.bmp)",
		  L"*.png;*.jpg;*.jpeg;*.webp;*.bmp" },
		{ L"所有文件 (*.*)", L"*.*" },
	};

	return pick_file_open(owner, L"选择壁纸", filters, 2, out, cap);
}

bool win_pick_cover_image(HWND owner, wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"图片 (*.png;*.jpg;*.jpeg;*.webp;*.bmp)",
		  L"*.png;*.jpg;*.jpeg;*.webp;*.bmp" },
		{ L"所有文件 (*.*)", L"*.*" },
	};

	return pick_file_open(owner, L"选择歌曲封面", filters, 2, out, cap);
}

bool win_pick_lrc_file(HWND owner, wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"LRC 歌词 (*.lrc)", L"*.lrc" },
		{ L"所有文件 (*.*)", L"*.*" },
	};

	return pick_file_open(owner, L"导入歌词文件 (.lrc)", filters, 2,
			      out, cap);
}

bool win_pick_local_audio(HWND owner, wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"音频文件 (*.flac;*.mp3;*.m4a;*.ogg;*.opus;*.wav;*.aac)",
		  L"*.flac;*.mp3;*.m4a;*.ogg;*.opus;*.wav;*.aac" },
		{ L"所有文件 (*.*)", L"*.*" },
	};

	return pick_file_open(owner, L"导入本地音频", filters, 2, out, cap);
}

bool win_pick_folder(HWND owner, wchar_t *out, size_t cap)
{
	IFileOpenDialog *dlg = NULL;
	IShellItem *item = NULL;
	PWSTR path = NULL;
	FILEOPENDIALOGOPTIONS opts = 0;
	HRESULT hr;
	bool ok = false;

	if (!out || cap == 0)
		return false;
	hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
			      &IID_IFileOpenDialog, (void **)&dlg);
	if (FAILED(hr) || !dlg)
		return false;
	IFileOpenDialog_GetOptions(dlg, &opts);
	IFileOpenDialog_SetOptions(dlg, opts | FOS_PICKFOLDERS |
					FOS_FORCEFILESYSTEM |
					FOS_PATHMUSTEXIST);
	IFileOpenDialog_SetTitle(dlg, L"选择要批量导入的本地音乐文件夹");
	hr = IFileOpenDialog_Show(dlg, owner);
	if (FAILED(hr))
		goto out_dlg;
	hr = IFileOpenDialog_GetResult(dlg, &item);
	if (FAILED(hr) || !item)
		goto out_dlg;
	hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path);
	if (SUCCEEDED(hr) && path) {
		win_swprintf(out, cap, L"%ls", path);
		CoTaskMemFree(path);
		ok = true;
	}
	IShellItem_Release(item);
out_dlg:
	IFileOpenDialog_Release(dlg);
	return ok;
}

bool win_pick_save_png(HWND owner, const wchar_t *default_name,
		       wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"PNG 高清海报 (*.png)", L"*.png" },
	};
	IFileSaveDialog *dlg = NULL;
	IShellItem *item = NULL;
	PWSTR path = NULL;
	HRESULT hr;
	bool ok = false;

	if (!out || cap == 0)
		return false;
	hr = CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER,
			      &IID_IFileSaveDialog, (void **)&dlg);
	if (FAILED(hr) || !dlg)
		return false;
	IFileSaveDialog_SetTitle(dlg, L"保存 LumiGTK 莫奈高清海报 (.png)");
	IFileSaveDialog_SetFileTypes(dlg, 1, filters);
	IFileSaveDialog_SetFileTypeIndex(dlg, 1);
	IFileSaveDialog_SetDefaultExtension(dlg, L"png");
	IFileSaveDialog_SetFileName(dlg, (default_name && *default_name)
					 ? default_name
					 : L"LumiGTK-poster.png");
	hr = IFileSaveDialog_Show(dlg, owner);
	if (FAILED(hr))
		goto out_dlg;
	hr = IFileSaveDialog_GetResult(dlg, &item);
	if (FAILED(hr) || !item)
		goto out_dlg;
	hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path);
	if (SUCCEEDED(hr) && path) {
		win_swprintf(out, cap, L"%ls", path);
		CoTaskMemFree(path);
		ok = true;
	}
	IShellItem_Release(item);
out_dlg:
	IFileSaveDialog_Release(dlg);
	return ok;
}

bool win_pick_cookies_file(HWND owner, wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"Cookies 文本 (*.txt)", L"*.txt" },
		{ L"所有文件 (*.*)", L"*.*" },
	};

	return pick_file_open(owner, L"选择 cookies.txt", filters, 2, out, cap);
}

bool win_pick_export_audio(HWND owner, const wchar_t *default_name,
			   wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"音频文件 (*.flac;*.mp3;*.m4a;*.ogg;*.opus;*.wav;*.aac)",
		  L"*.flac;*.mp3;*.m4a;*.ogg;*.opus;*.wav;*.aac" },
		{ L"所有文件 (*.*)", L"*.*" },
	};
	IFileSaveDialog *dlg = NULL;
	IShellItem *item = NULL;
	PWSTR path = NULL;
	HRESULT hr;
	bool ok = false;

	if (!out || cap == 0)
		return false;
	hr = CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER,
			      &IID_IFileSaveDialog, (void **)&dlg);
	if (FAILED(hr) || !dlg)
		return false;

	IFileSaveDialog_SetTitle(dlg, L"导出音频文件");
	IFileSaveDialog_SetFileTypes(dlg, 2, filters);
	IFileSaveDialog_SetFileTypeIndex(dlg, 1);
	if (default_name && *default_name)
		IFileSaveDialog_SetFileName(dlg, default_name);

	hr = IFileSaveDialog_Show(dlg, owner);
	if (FAILED(hr))
		goto out_dlg;
	hr = IFileSaveDialog_GetResult(dlg, &item);
	if (FAILED(hr) || !item)
		goto out_dlg;
	hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path);
	if (SUCCEEDED(hr) && path) {
		win_swprintf(out, cap, L"%ls", path);
		out[cap - 1] = L'\0';
		CoTaskMemFree(path);
		ok = true;
	}
	IShellItem_Release(item);
out_dlg:
	IFileSaveDialog_Release(dlg);
	return ok;
}

bool win_pick_backup_save(HWND owner, wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"LumiGTK 迁移备份包 (*.lumibak)", L"*.lumibak" },
		{ L"所有文件 (*.*)", L"*.*" },
	};
	IFileSaveDialog *dlg = NULL;
	IShellItem *item = NULL;
	PWSTR path = NULL;
	HRESULT hr;
	bool ok = false;

	if (!out || cap == 0)
		return false;
	hr = CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER,
			      &IID_IFileSaveDialog, (void **)&dlg);
	if (FAILED(hr) || !dlg)
		return false;
	IFileSaveDialog_SetTitle(dlg, L"导出 LumiGTK 迁移备份包");
	IFileSaveDialog_SetFileTypes(dlg, 2, filters);
	IFileSaveDialog_SetFileTypeIndex(dlg, 1);
	IFileSaveDialog_SetDefaultExtension(dlg, L"lumibak");
	IFileSaveDialog_SetFileName(dlg, L"LumiGTK-backup.lumibak");
	hr = IFileSaveDialog_Show(dlg, owner);
	if (FAILED(hr))
		goto out_dlg;
	hr = IFileSaveDialog_GetResult(dlg, &item);
	if (FAILED(hr) || !item)
		goto out_dlg;
	hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path);
	if (SUCCEEDED(hr) && path) {
		win_swprintf(out, cap, L"%ls", path);
		CoTaskMemFree(path);
		ok = true;
	}
	IShellItem_Release(item);
out_dlg:
	IFileSaveDialog_Release(dlg);
	return ok;
}

bool win_pick_backup_open(HWND owner, wchar_t *out, size_t cap)
{
	static const COMDLG_FILTERSPEC filters[] = {
		{ L"LumiGTK 迁移备份包 (*.lumibak)", L"*.lumibak" },
		{ L"所有文件 (*.*)", L"*.*" },
	};

	return pick_file_open(owner, L"选择 LumiGTK 迁移备份包 (.lumibak)",
			      filters, 2, out, cap);
}

/* ---------- 公共 Direct2D 渲染目标辅助 ---------- */

static void release_d2d_pair(ID2D1HwndRenderTarget **rt,
			     ID2D1SolidColorBrush **br)
{
	if (*br) {
		ID2D1SolidColorBrush_Release(*br);
		*br = NULL;
	}
	if (*rt) {
		ID2D1HwndRenderTarget_Release(*rt);
		*rt = NULL;
	}
}

static bool ensure_d2d_pair(HWND hwnd, ID2D1Factory *d2d,
			    ID2D1HwndRenderTarget **rt,
			    ID2D1SolidColorBrush **br)
{
	RECT cr;
	D2D1_RENDER_TARGET_PROPERTIES rtp = { 0 };
	D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp = { 0 };
	D2D1_COLOR_F black = { 0.0f, 0.0f, 0.0f, 1.0f };
	UINT dpi;

	if (*rt)
		return true;
	GetClientRect(hwnd, &cr);
	dpi = GetDpiForWindow(hwnd);
	rtp.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
	rtp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	rtp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	rtp.dpiX = (float)(dpi ? dpi : 96);
	rtp.dpiY = rtp.dpiX;
	hrtp.hwnd = hwnd;
	hrtp.pixelSize.width = (UINT32)(cr.right > 0 ? cr.right : 1);
	hrtp.pixelSize.height = (UINT32)(cr.bottom > 0 ? cr.bottom : 1);

	if (FAILED(ID2D1Factory_CreateHwndRenderTarget(d2d, &rtp, &hrtp, rt)))
		return false;
	if (FAILED(ID2D1HwndRenderTarget_CreateSolidColorBrush(*rt, &black,
							       NULL, br))) {
		release_d2d_pair(rt, br);
		return false;
	}
	return true;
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
	wchar_t			heading[96];
	enum rename_hit		hover;
	bool			tracking_leave;
	bool			accepted;
	bool			done;
	D2D1_RECT_F		rc_field;
	D2D1_RECT_F		rc_cancel;
	D2D1_RECT_F		rc_ok;
};

static WNDPROC orig_edit_proc;

static void rename_paint(struct rename_state *st)
{
	RECT cr;
	float sc = get_dpi_scale(st->hwnd);
	float w, h;
	HRESULT hr;

	if (!ensure_d2d_pair(st->hwnd, st->gfx->d2d, &st->rt, &st->br))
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

	win_draw_text(st->rt, st->br, st->gfx->fmt_title,
		      st->heading[0] ? st->heading : L"重命名曲目",
		      win_d2d_rect(22.0f, 16.0f, w - 44.0f, 26.0f),
		      st->pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);

	win_draw_round_fill(st->rt, st->br, st->rc_field, 12.0f,
			    st->pal.surface_lowest);
	win_draw_round_stroke(st->rt, st->br, st->rc_field, 12.0f, 1.8f,
			      st->pal.primary);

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
		release_d2d_pair(&st->rt, &st->br);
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

		if (!st->tracking_leave) {
			TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE,
						hwnd, 0 };

			TrackMouseEvent(&tme);
			st->tracking_leave = true;
		}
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
	case WM_MOUSELEAVE:
		st->tracking_leave = false;
		if (st->hover != RHIT_NONE) {
			st->hover = RHIT_NONE;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_KEYDOWN:
		if (wp == VK_ESCAPE) {
			SendMessageW(hwnd, WM_USER + 1, 0, 0);
			return 0;
		}
		if (wp == VK_RETURN) {
			SendMessageW(hwnd, WM_USER + 1, 1, 0);
			return 0;
		}
		return 0;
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
		release_d2d_pair(&st->rt, &st->br);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool win_open_name_dialog(HWND owner, struct win_gfx *gfx,
			  const struct win_settings *cfg,
			  const wchar_t *dlg_title,
			  const wchar_t *init_text,
			  wchar_t *out_text, size_t cap)
{
	static bool registered;
	HINSTANCE inst = GetModuleHandleW(NULL);
	struct rename_state st = { 0 };
	bool dark = cfg->mode == WIN_THEME_DARK;
	float sc = get_dpi_scale(owner);
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	RECT wr = { 0, 0, (LONG)(420 * sc), (LONG)(166 * sc) };
	const wchar_t *title = (dlg_title && *dlg_title) ? dlg_title : L"输入名称";
	int px, py;
	MSG msg;
	BOOL gm;

	if (!registered) {
		WNDCLASSW wc = { 0 };

		wc.lpfnWndProc = rename_wnd_proc;
		wc.hInstance = inst;
		wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.lpszClassName = L"LumigtkRenameDlg";
		RegisterClassW(&wc);
		registered = true;
	}

	st.gfx = gfx;
	st.out = out_text;
	st.cap = cap;
	win_swprintf(st.heading, 96, L"%ls", title);
	st.heading[95] = L'\0';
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
	calc_centered_pos(owner, wr.right - wr.left, wr.bottom - wr.top,
			  &px, &py);
	st.hwnd = CreateWindowExW(
		WS_EX_DLGMODALFRAME, L"LumigtkRenameDlg", title, style,
		px, py, wr.right - wr.left, wr.bottom - wr.top,
		owner, NULL, inst, NULL);
	if (!st.hwnd)
		goto out_res;

	SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, (LONG_PTR)&st);
	apply_dwm_chrome(st.hwnd, dark);

	st.edit = CreateWindowExW(
		0, L"EDIT", init_text ? init_text : L"",
		WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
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

	while (!st.done && (gm = GetMessageW(&msg, NULL, 0, 0)) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (!st.done && gm == 0) {
		if (IsWindow(st.hwnd))
			DestroyWindow(st.hwnd);
		PostQuitMessage((int)msg.wParam);
	}
	EnableWindow(owner, TRUE);
	SetForegroundWindow(owner);

out_res:
	DeleteObject(st.font);
	DeleteObject(st.edit_brush);
	return st.accepted;
}

bool win_open_rename_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const wchar_t *old_title, wchar_t *out_title,
			    size_t cap)
{
	return win_open_name_dialog(owner, gfx, cfg, L"重命名曲目",
				    old_title, out_title, cap);
}

/* ---------- Material Design 3 删除确认模态对话框 ---------- */

struct delete_state {
	HWND			hwnd;
	struct win_gfx		*gfx;
	struct win_palette	pal;
	ID2D1HwndRenderTarget	*rt;
	ID2D1SolidColorBrush	*br;
	wchar_t			prompt[600];
	enum rename_hit		hover;
	bool			tracking_leave;
	bool			accepted;
	bool			done;
	D2D1_RECT_F		rc_cancel;
	D2D1_RECT_F		rc_ok;
};

static void delete_paint(struct delete_state *st)
{
	RECT cr;
	float sc = get_dpi_scale(st->hwnd);
	float w, h;
	HRESULT hr;

	if (!ensure_d2d_pair(st->hwnd, st->gfx->d2d, &st->rt, &st->br))
		return;
	GetClientRect(st->hwnd, &cr);
	w = (float)cr.right / sc;
	h = (float)cr.bottom / sc;

	st->rc_ok = win_d2d_rect(w - 22.0f - 88.0f, h - 20.0f - 36.0f,
				 88.0f, 36.0f);
	st->rc_cancel = win_d2d_rect(st->rc_ok.left - 10.0f - 78.0f,
				     h - 20.0f - 36.0f, 78.0f, 36.0f);

	ID2D1HwndRenderTarget_BeginDraw(st->rt);
	ID2D1HwndRenderTarget_Clear(st->rt, &st->pal.surface_high);

	win_draw_text(st->rt, st->br, st->gfx->fmt_title, L"删除曲目",
		      win_d2d_rect(22.0f, 16.0f, w - 44.0f, 26.0f),
		      st->pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(st->rt, st->br, st->gfx->fmt_regular, st->prompt,
		      win_d2d_rect(22.0f, 52.0f, w - 44.0f, 36.0f),
		      st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_LEADING);

	if (st->hover == RHIT_CANCEL)
		win_draw_pill_fill(st->rt, st->br, st->rc_cancel,
				   st->pal.state_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"取消",
		      st->rc_cancel, st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	win_draw_pill_fill(st->rt, st->br, st->rc_ok, st->pal.error);
	if (st->hover == RHIT_OK)
		win_draw_pill_fill(st->rt, st->br, st->rc_ok,
				   st->pal.state_primary_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"删除",
		      st->rc_ok, st->pal.on_error,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	hr = ID2D1HwndRenderTarget_EndDraw(st->rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		release_d2d_pair(&st->rt, &st->br);
}

static LRESULT CALLBACK delete_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
					LPARAM lp)
{
	struct delete_state *st =
		(struct delete_state *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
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
		delete_paint(st);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_MOUSEMOVE: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;
		enum rename_hit nh = RHIT_NONE;

		if (!st->tracking_leave) {
			TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE,
						hwnd, 0 };

			TrackMouseEvent(&tme);
			st->tracking_leave = true;
		}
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
	case WM_MOUSELEAVE:
		st->tracking_leave = false;
		if (st->hover != RHIT_NONE) {
			st->hover = RHIT_NONE;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_LBUTTONUP: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;

		if (win_pt_in_rect(x, y, st->rc_ok)) {
			st->accepted = true;
			st->done = true;
			DestroyWindow(hwnd);
		} else if (win_pt_in_rect(x, y, st->rc_cancel)) {
			st->done = true;
			DestroyWindow(hwnd);
		}
		return 0;
	}
	case WM_KEYDOWN:
		if (wp == VK_ESCAPE) {
			st->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		if (wp == VK_RETURN) {
			st->accepted = true;
			st->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		return 0;
	case WM_CLOSE:
		st->done = true;
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		release_d2d_pair(&st->rt, &st->br);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool win_open_delete_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const wchar_t *track_title)
{
	static bool registered;
	HINSTANCE inst = GetModuleHandleW(NULL);
	struct delete_state st = { 0 };
	bool dark = cfg->mode == WIN_THEME_DARK;
	float sc = get_dpi_scale(owner);
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	RECT wr = { 0, 0, (LONG)(430 * sc), (LONG)(160 * sc) };
	int px, py;
	MSG msg;
	BOOL gm;

	if (!registered) {
		WNDCLASSW wc = { 0 };

		wc.lpfnWndProc = delete_wnd_proc;
		wc.hInstance = inst;
		wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.lpszClassName = L"LumigtkDeleteDlg";
		RegisterClassW(&wc);
		registered = true;
	}
	st.gfx = gfx;
	win_palette_compute(cfg, &st.pal);
	win_swprintf(st.prompt, 600,
		     L"确定要删除“%ls”吗？此操作无法撤销。",
		     track_title ? track_title : L"");

	AdjustWindowRectExForDpi(&wr, style, FALSE, WS_EX_DLGMODALFRAME,
				 GetDpiForWindow(owner));
	calc_centered_pos(owner, wr.right - wr.left, wr.bottom - wr.top,
			  &px, &py);
	st.hwnd = CreateWindowExW(
		WS_EX_DLGMODALFRAME, L"LumigtkDeleteDlg", L"删除曲目", style,
		px, py, wr.right - wr.left, wr.bottom - wr.top,
		owner, NULL, inst, NULL);
	if (!st.hwnd)
		return false;

	SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, (LONG_PTR)&st);
	apply_dwm_chrome(st.hwnd, dark);

	EnableWindow(owner, FALSE);
	ShowWindow(st.hwnd, SW_SHOW);
	UpdateWindow(st.hwnd);

	while (!st.done && (gm = GetMessageW(&msg, NULL, 0, 0)) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (!st.done && gm == 0) {
		if (IsWindow(st.hwnd))
			DestroyWindow(st.hwnd);
		PostQuitMessage((int)msg.wParam);
	}
	EnableWindow(owner, TRUE);
	SetForegroundWindow(owner);
	return st.accepted;
}

/* ---------- Material Design 3 手动导入音乐对话框 ---------- */

#define ID_IMPORT_EDIT		102
#define ID_IMPORT_START_EDIT	103
#define ID_IMPORT_END_EDIT	104

enum import_hit {
	IHIT_NONE = 0,
	IHIT_PASTE,
	IHIT_LOCAL,
	IHIT_OK,
	IHIT_CANCEL,
};

struct import_dlg_state {
	HWND			hwnd;
	HWND			edit;
	HWND			edit_start;
	HWND			edit_end;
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
	bool			*out_pick_local;
	double			*out_start_sec;
	double			*out_end_sec;
	enum import_hit		hover;
	bool			tracking_leave;
	bool			accepted;
	bool			done;
	D2D1_RECT_F		rc_field;
	D2D1_RECT_F		rc_start_field;
	D2D1_RECT_F		rc_end_field;
	D2D1_RECT_F		rc_paste;
	D2D1_RECT_F		rc_local;
	D2D1_RECT_F		rc_cancel;
	D2D1_RECT_F		rc_ok;
};

static WNDPROC orig_import_edit_proc;

static double parse_time_text(const wchar_t *s)
{
	int a = 0;
	int b = 0;
	double c = 0.0;

	if (!s)
		return -1.0;
	while (*s == L' ' || *s == L'\t')
		++s;
	if (!*s)
		return -1.0;
	if (swscanf(s, L"%d:%d:%lf", &a, &b, &c) == 3)
		return (double)a * 3600.0 + (double)b * 60.0 + c;
	if (swscanf(s, L"%d:%lf", &a, &c) == 2)
		return (double)a * 60.0 + c;
	if (swscanf(s, L"%lf", &c) == 1 && c >= 0.0)
		return c;
	return -1.0;
}

static void paste_clipboard_into_edit(HWND hwnd, HWND edit)
{
	HANDLE hdata;
	const wchar_t *clip;

	if (!OpenClipboard(hwnd))
		return;
	hdata = GetClipboardData(CF_UNICODETEXT);
	if (hdata) {
		clip = GlobalLock(hdata);
		if (clip) {
			SetWindowTextW(edit, clip);
			GlobalUnlock(hdata);
		}
	}
	CloseClipboard();
}

static void import_dlg_paint(struct import_dlg_state *st)
{
	RECT cr;
	float sc = get_dpi_scale(st->hwnd);
	float w, h;
	float half_w;
	float trim_w;
	HRESULT hr;

	if (!ensure_d2d_pair(st->hwnd, st->gfx->d2d, &st->rt, &st->br))
		return;
	GetClientRect(st->hwnd, &cr);
	w = (float)cr.right / sc;
	h = (float)cr.bottom / sc;
	half_w = (w - 44.0f - 10.0f) * 0.5f;
	trim_w = (w - 44.0f - 28.0f) * 0.5f;

	st->rc_field = win_d2d_rect(22.0f, 72.0f, w - 44.0f, 40.0f);
	st->rc_start_field = win_d2d_rect(22.0f, 142.0f, trim_w, 34.0f);
	st->rc_end_field = win_d2d_rect(22.0f + trim_w + 28.0f, 142.0f,
					trim_w, 34.0f);
	st->rc_paste = win_d2d_rect(22.0f, 188.0f, half_w, 34.0f);
	st->rc_local = win_d2d_rect(22.0f + half_w + 10.0f, 188.0f,
				    half_w, 34.0f);
	st->rc_ok = win_d2d_rect(w - 22.0f - 98.0f, h - 18.0f - 36.0f,
				 98.0f, 36.0f);
	st->rc_cancel = win_d2d_rect(st->rc_ok.left - 10.0f - 76.0f,
				     h - 18.0f - 36.0f, 76.0f, 36.0f);

	ID2D1HwndRenderTarget_BeginDraw(st->rt);
	ID2D1HwndRenderTarget_Clear(st->rt, &st->pal.surface_high);

	win_draw_text(st->rt, st->br, st->gfx->fmt_title, L"导入音乐",
		      win_d2d_rect(22.0f, 14.0f, w - 44.0f, 26.0f),
		      st->pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(st->rt, st->br, st->gfx->fmt_small,
		      L"支持 B 站、抖音、快手、YouTube、TikTok 视频链接（自动抓取封面与可选字幕）",
		      win_d2d_rect(22.0f, 44.0f, w - 44.0f, 20.0f),
		      st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_LEADING);

	win_draw_round_fill(st->rt, st->br, st->rc_field, 12.0f,
			    st->pal.surface_lowest);
	win_draw_round_stroke(st->rt, st->br, st->rc_field, 12.0f, 1.8f,
			      st->pal.primary);

	win_draw_text(st->rt, st->br, st->gfx->fmt_small,
		      L"裁剪区间（选填，留空导入完整音频，如 00:00 至 02:00）",
		      win_d2d_rect(22.0f, 118.0f, w - 44.0f, 20.0f),
		      st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_round_fill(st->rt, st->br, st->rc_start_field, 10.0f,
			    st->pal.surface_lowest);
	win_draw_round_stroke(st->rt, st->br, st->rc_start_field, 10.0f, 1.2f,
			      st->pal.outline);
	win_draw_text(st->rt, st->br, st->gfx->fmt_regular, L"~",
		      win_d2d_rect(st->rc_start_field.right, 142.0f,
				   28.0f, 34.0f),
		      st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_CENTER);
	win_draw_round_fill(st->rt, st->br, st->rc_end_field, 10.0f,
			    st->pal.surface_lowest);
	win_draw_round_stroke(st->rt, st->br, st->rc_end_field, 10.0f, 1.2f,
			      st->pal.outline);

	/* 粘贴按钮 (Tonal) */
	win_draw_pill_fill(st->rt, st->br, st->rc_paste,
			   st->pal.secondary_container);
	if (st->hover == IHIT_PASTE)
		win_draw_pill_fill(st->rt, st->br, st->rc_paste,
				   st->pal.state_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"粘贴剪贴板",
		      st->rc_paste, st->pal.on_secondary_container,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	/* 本地音频按钮 (Outlined) */
	win_draw_pill_stroke(st->rt, st->br, st->rc_local, 1.2f,
			     st->pal.outline);
	if (st->hover == IHIT_LOCAL)
		win_draw_pill_fill(st->rt, st->br, st->rc_local,
				   st->pal.state_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"选择本地音频",
		      st->rc_local, st->pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	if (st->hover == IHIT_CANCEL)
		win_draw_pill_fill(st->rt, st->br, st->rc_cancel,
				   st->pal.state_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"取消",
		      st->rc_cancel, st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	win_draw_pill_fill(st->rt, st->br, st->rc_ok, st->pal.primary);
	if (st->hover == IHIT_OK)
		win_draw_pill_fill(st->rt, st->br, st->rc_ok,
				   st->pal.state_primary_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"开始导入",
		      st->rc_ok, st->pal.on_primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	hr = ID2D1HwndRenderTarget_EndDraw(st->rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		release_d2d_pair(&st->rt, &st->br);
}

static LRESULT CALLBACK import_edit_proc(HWND hwnd, UINT msg, WPARAM wp,
					 LPARAM lp)
{
	if (msg == WM_KEYDOWN) {
		if (wp == VK_RETURN) {
			SendMessageW(GetParent(hwnd), WM_USER + 3, 1, 0);
			return 0;
		}
		if (wp == VK_ESCAPE) {
			SendMessageW(GetParent(hwnd), WM_USER + 3, 0, 0);
			return 0;
		}
	}
	return CallWindowProcW(orig_import_edit_proc, hwnd, msg, wp, lp);
}

static LRESULT CALLBACK import_dlg_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
					    LPARAM lp)
{
	struct import_dlg_state *st =
		(struct import_dlg_state *)GetWindowLongPtrW(hwnd,
							     GWLP_USERDATA);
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
		import_dlg_paint(st);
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
		enum import_hit nh = IHIT_NONE;

		if (!st->tracking_leave) {
			TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE,
						hwnd, 0 };

			TrackMouseEvent(&tme);
			st->tracking_leave = true;
		}
		if (win_pt_in_rect(x, y, st->rc_ok))
			nh = IHIT_OK;
		else if (win_pt_in_rect(x, y, st->rc_cancel))
			nh = IHIT_CANCEL;
		else if (win_pt_in_rect(x, y, st->rc_paste))
			nh = IHIT_PASTE;
		else if (win_pt_in_rect(x, y, st->rc_local))
			nh = IHIT_LOCAL;
		if (nh != st->hover) {
			st->hover = nh;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_MOUSELEAVE:
		st->tracking_leave = false;
		if (st->hover != IHIT_NONE) {
			st->hover = IHIT_NONE;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_KEYDOWN:
		if (wp == VK_ESCAPE) {
			SendMessageW(hwnd, WM_USER + 3, 0, 0);
			return 0;
		}
		if (wp == VK_RETURN) {
			SendMessageW(hwnd, WM_USER + 3, 1, 0);
			return 0;
		}
		return 0;
	case WM_LBUTTONUP: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;

		if (win_pt_in_rect(x, y, st->rc_paste)) {
			paste_clipboard_into_edit(hwnd, st->edit);
			SetFocus(st->edit);
		} else if (win_pt_in_rect(x, y, st->rc_local)) {
			if (st->out_pick_local)
				*st->out_pick_local = true;
			st->done = true;
			DestroyWindow(hwnd);
		} else if (win_pt_in_rect(x, y, st->rc_ok)) {
			SendMessageW(hwnd, WM_USER + 3, 1, 0);
		} else if (win_pt_in_rect(x, y, st->rc_cancel)) {
			SendMessageW(hwnd, WM_USER + 3, 0, 0);
		}
		return 0;
	}
	case WM_USER + 3:
		if (wp == 1) {
			wchar_t tbuf[64] = { 0 };

			GetWindowTextW(st->edit, st->out, (int)st->cap);
			if (st->out_start_sec) {
				GetWindowTextW(st->edit_start, tbuf, 64);
				*st->out_start_sec = parse_time_text(tbuf);
			}
			if (st->out_end_sec) {
				tbuf[0] = L'\0';
				GetWindowTextW(st->edit_end, tbuf, 64);
				*st->out_end_sec = parse_time_text(tbuf);
			}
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
		release_d2d_pair(&st->rt, &st->br);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool win_open_import_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    wchar_t *out_text, size_t cap,
			    bool *out_pick_local,
			    double *out_start_sec, double *out_end_sec)
{
	static bool registered;
	HINSTANCE inst = GetModuleHandleW(NULL);
	struct import_dlg_state st = { 0 };
	bool dark = cfg->mode == WIN_THEME_DARK;
	float sc = get_dpi_scale(owner);
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	RECT wr = { 0, 0, (LONG)(470 * sc), (LONG)(292 * sc) };
	int px, py;
	float trim_w;
	MSG msg;
	BOOL gm;

	if (out_pick_local)
		*out_pick_local = false;
	if (out_start_sec)
		*out_start_sec = -1.0;
	if (out_end_sec)
		*out_end_sec = -1.0;
	if (!registered) {
		WNDCLASSW wc = { 0 };

		wc.lpfnWndProc = import_dlg_wnd_proc;
		wc.hInstance = inst;
		wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.lpszClassName = L"LumigtkImportDlg";
		RegisterClassW(&wc);
		registered = true;
	}

	st.gfx = gfx;
	st.out = out_text;
	st.cap = cap;
	st.out_pick_local = out_pick_local;
	st.out_start_sec = out_start_sec;
	st.out_end_sec = out_end_sec;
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
	calc_centered_pos(owner, wr.right - wr.left, wr.bottom - wr.top,
			  &px, &py);
	st.hwnd = CreateWindowExW(
		WS_EX_DLGMODALFRAME, L"LumigtkImportDlg", L"导入音乐", style,
		px, py, wr.right - wr.left, wr.bottom - wr.top,
		owner, NULL, inst, NULL);
	if (!st.hwnd)
		goto out_res;

	SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, (LONG_PTR)&st);
	apply_dwm_chrome(st.hwnd, dark);

	st.edit = CreateWindowExW(
		0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
		(int)(34 * sc), (int)(81 * sc), (int)(402 * sc),
		(int)(24 * sc), st.hwnd, (HMENU)ID_IMPORT_EDIT, inst, NULL);
	SendMessageW(st.edit, WM_SETFONT, (WPARAM)st.font, TRUE);
	orig_import_edit_proc = (WNDPROC)SetWindowLongPtrW(
		st.edit, GWLP_WNDPROC, (LONG_PTR)import_edit_proc);

	trim_w = (470.0f - 44.0f - 28.0f) * 0.5f;
	st.edit_start = CreateWindowExW(
		0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
		(int)(32 * sc), (int)(149 * sc), (int)((trim_w - 20.0f) * sc),
		(int)(22 * sc), st.hwnd, (HMENU)ID_IMPORT_START_EDIT,
		inst, NULL);
	st.edit_end = CreateWindowExW(
		0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
		(int)((22.0f + trim_w + 38.0f) * sc), (int)(149 * sc),
		(int)((trim_w - 20.0f) * sc), (int)(22 * sc), st.hwnd,
		(HMENU)ID_IMPORT_END_EDIT, inst, NULL);
	SendMessageW(st.edit_start, WM_SETFONT, (WPARAM)st.font, TRUE);
	SendMessageW(st.edit_end, WM_SETFONT, (WPARAM)st.font, TRUE);
	SetWindowLongPtrW(st.edit_start, GWLP_WNDPROC,
			  (LONG_PTR)import_edit_proc);
	SetWindowLongPtrW(st.edit_end, GWLP_WNDPROC,
			  (LONG_PTR)import_edit_proc);

	EnableWindow(owner, FALSE);
	ShowWindow(st.hwnd, SW_SHOW);
	UpdateWindow(st.hwnd);
	SetFocus(st.edit);

	while (!st.done && (gm = GetMessageW(&msg, NULL, 0, 0)) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (!st.done && gm == 0) {
		if (IsWindow(st.hwnd))
			DestroyWindow(st.hwnd);
		PostQuitMessage((int)msg.wParam);
	}
	EnableWindow(owner, TRUE);
	SetForegroundWindow(owner);

out_res:
	DeleteObject(st.font);
	DeleteObject(st.edit_brush);
	return st.accepted;
}

/* ---------- Material Design 3 可滚动 Direct2D 设置窗口 ---------- */

#define SLEEP_CHIP_COUNT	5
#define BITRATE_CHIP_COUNT	3
#define EQ_PRESET_CHIP_COUNT	6

static const int sleep_values[SLEEP_CHIP_COUNT] = { 0, -1, 15, 30, 60 };
static const wchar_t *const sleep_labels[SLEEP_CHIP_COUNT] = {
	L"关闭", L"播完本首", L"15分", L"30分", L"60分",
};
static const int bitrate_values[BITRATE_CHIP_COUNT] = { 128, 192, 256 };
static const wchar_t *const bitrate_labels[BITRATE_CHIP_COUNT] = {
	L"128k 省空间", L"192k 均衡", L"256k 高音质",
};
static const wchar_t *const eq_preset_labels[EQ_PRESET_CHIP_COUNT] = {
	L"原声", L"流行", L"人声", L"重低音", L"ACG", L"深夜",
};

enum settings_hit {
	SHIT_NONE = 0,
	SHIT_LIGHT,
	SHIT_DARK,
	SHIT_SEED,
	SHIT_CUSTOM_COLOR,
	SHIT_PICK_WP,
	SHIT_CLEAR_WP,
	SHIT_ALPHA,
	SHIT_COVER_COLOR,
	SHIT_NP_BLUR,
	SHIT_VINYL_SPIN,
	SHIT_RING_WAVY,
	SHIT_RING_CLEAN,
	SHIT_AUTOPLAY,
	SHIT_REMEMBER,
	SHIT_KEEP_SCREEN,
	SHIT_TRAY,
	SHIT_HOTKEYS,
	SHIT_SLEEP,
	SHIT_OPT_AUDIO,
	SHIT_BITRATE,
	SHIT_IMPORT_LOCAL,
	SHIT_OPEN_DIR,
	SHIT_CLEAR_CACHE,
	SHIT_IMPORT_COOKIES,
	SHIT_CLEAR_COOKIES,
	SHIT_UPDATE_YTDL,
	SHIT_AUDIO_REACTIVE,
	SHIT_DESKTOP_LYRICS,
	SHIT_DESKTOP_LYRICS_LOCK,
	SHIT_REPLAY_GAIN,
	SHIT_CROSSFADE,
	SHIT_OPEN_STATS,
	SHIT_MINI_MODE,
	SHIT_LAN_SYNC,
	SHIT_EXPORT_BAK,
	SHIT_IMPORT_BAK,
	SHIT_CHECK_UPDATE,
	SHIT_CROP_WP,
	SHIT_EQ_ENABLE,
	SHIT_EQ_PRESET,
	SHIT_IMPORT_FOLDER,
	SHIT_STATS_POSTER,
};

#define CROSSFADE_CHIP_COUNT	4
static const int crossfade_values[CROSSFADE_CHIP_COUNT] = { 0, 600, 1500, 3000 };
static const wchar_t *const crossfade_labels[CROSSFADE_CHIP_COUNT] = {
	L"关闭", L"0.6秒", L"1.5秒", L"3.0秒",
};

struct settings_win_state {
	HWND				hwnd;
	HWND				owner;
	struct win_gfx			*gfx;
	struct win_settings		*cfg;
	struct win_settings_info	info;
	struct win_settings_callbacks	cbs;
	ID2D1HwndRenderTarget		*rt;
	ID2D1SolidColorBrush		*br;
	wchar_t				audio_dir[WIN_PATH_CAP];

	enum settings_hit		hover;
	int				hover_idx;
	bool				tracking_leave;
	bool				in_modal;
	bool				dragging_alpha;
	float				scroll_y;
	float				max_scroll;
	float				content_h;

	/* 逻辑布局矩形（内容坐标系 DIP，未减 scroll_y） */
	D2D1_RECT_F	rc_card_appear;
	D2D1_RECT_F	rc_seg_mode;
	D2D1_RECT_F	rc_seeds[WIN_MONET_PRESET_COUNT];
	D2D1_RECT_F	rc_custom_color;
	D2D1_RECT_F	rc_pick_wp;
	D2D1_RECT_F	rc_crop_wp;
	D2D1_RECT_F	rc_clear_wp;
	D2D1_RECT_F	rc_alpha;
	D2D1_RECT_F	rc_cover_color;

	D2D1_RECT_F	rc_card_nowplay;
	D2D1_RECT_F	rc_np_blur;
	D2D1_RECT_F	rc_vinyl_spin;
	D2D1_RECT_F	rc_audio_reactive;
	D2D1_RECT_F	rc_desktop_lyrics;
	D2D1_RECT_F	rc_desktop_lyrics_lock;
	D2D1_RECT_F	rc_ring_seg;

	D2D1_RECT_F	rc_card_play;
	D2D1_RECT_F	rc_autoplay;
	D2D1_RECT_F	rc_remember;
	D2D1_RECT_F	rc_keep_screen;
	D2D1_RECT_F	rc_tray;
	D2D1_RECT_F	rc_hotkeys;
	D2D1_RECT_F	rc_replay_gain;
	D2D1_RECT_F	rc_eq_enable;
	D2D1_RECT_F	rc_eq_presets[EQ_PRESET_CHIP_COUNT];
	D2D1_RECT_F	rc_crossfades[CROSSFADE_CHIP_COUNT];
	D2D1_RECT_F	rc_sleeps[SLEEP_CHIP_COUNT];

	D2D1_RECT_F	rc_card_lib;
	D2D1_RECT_F	rc_opt_audio;
	D2D1_RECT_F	rc_bitrates[BITRATE_CHIP_COUNT];
	D2D1_RECT_F	rc_import_local;
	D2D1_RECT_F	rc_import_folder;
	D2D1_RECT_F	rc_open_dir;
	D2D1_RECT_F	rc_clear_cache;

	D2D1_RECT_F	rc_card_engine;
	D2D1_RECT_F	rc_import_cookies;
	D2D1_RECT_F	rc_clear_cookies;
	D2D1_RECT_F	rc_update_ytdl;

	D2D1_RECT_F	rc_card_eco;
	D2D1_RECT_F	rc_open_stats;
	D2D1_RECT_F	rc_stats_poster;
	D2D1_RECT_F	rc_mini_mode;
	D2D1_RECT_F	rc_lan_sync;
	D2D1_RECT_F	rc_export_bak;
	D2D1_RECT_F	rc_import_bak;
	D2D1_RECT_F	rc_check_update;

	D2D1_RECT_F	rc_footer1;
	D2D1_RECT_F	rc_footer2;
};

static struct settings_win_state *swin;

static D2D1_RECT_F shift_rect(D2D1_RECT_F r, float dy)
{
	r.top += dy;
	r.bottom += dy;
	return r;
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

static bool seed_matches(const int a[3], const int b[3])
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

static bool is_custom_seed(const int cur[3])
{
	int i;

	for (i = 0; i < WIN_MONET_PRESET_COUNT; ++i) {
		int p[3];

		win_monet_preset_rgb(i, p);
		if (seed_matches(cur, p))
			return false;
	}
	return true;
}

static void swin_layout(struct settings_win_state *s, float w, float h)
{
	float pad = 16.0f;
	float cw = w - pad * 2.0f - 6.0f;
	float rx = pad + cw - 16.0f;
	float tx = pad + 16.0f;
	float inner_w = rx - tx;
	float y = 16.0f;
	float chip_w;
	int i;

	/* 卡片 1：外观与 Monet 动态配色 */
	s->rc_card_appear = win_d2d_rect(pad, y, cw, 282.0f);
	s->rc_seg_mode = win_d2d_rect(rx - 156.0f, y + 36.0f, 156.0f, 36.0f);
	for (i = 0; i < WIN_MONET_PRESET_COUNT; ++i) {
		float sx = rx - (float)(WIN_MONET_PRESET_COUNT + 1 - i) * 34.0f
			   + 6.0f;

		s->rc_seeds[i] = win_d2d_rect(sx, y + 88.0f, 26.0f, 26.0f);
	}
	s->rc_custom_color = win_d2d_rect(rx - 28.0f, y + 88.0f, 26.0f, 26.0f);
	s->rc_clear_wp = win_d2d_rect(rx - 56.0f, y + 134.0f, 56.0f, 34.0f);
	s->rc_crop_wp = win_d2d_rect(s->rc_clear_wp.left - 6.0f - 66.0f,
				     y + 134.0f, 66.0f, 34.0f);
	s->rc_pick_wp = win_d2d_rect(s->rc_crop_wp.left - 6.0f - 86.0f,
				     y + 134.0f, 86.0f, 34.0f);
	s->rc_alpha = win_d2d_rect(rx - 196.0f, y + 186.0f, 196.0f, 28.0f);
	s->rc_cover_color = win_d2d_rect(rx - 52.0f, y + 232.0f, 52.0f, 32.0f);
	y += 282.0f + 12.0f;

	/* 卡片 2：全屏播放页与动效 */
	s->rc_card_nowplay = win_d2d_rect(pad, y, cw, 328.0f);
	s->rc_np_blur = win_d2d_rect(rx - 52.0f, y + 36.0f, 52.0f, 32.0f);
	s->rc_vinyl_spin = win_d2d_rect(rx - 52.0f, y + 84.0f, 52.0f, 32.0f);
	s->rc_audio_reactive = win_d2d_rect(rx - 52.0f, y + 132.0f,
					    52.0f, 32.0f);
	s->rc_desktop_lyrics = win_d2d_rect(rx - 52.0f, y + 180.0f,
					    52.0f, 32.0f);
	s->rc_desktop_lyrics_lock = win_d2d_rect(rx - 52.0f, y + 228.0f,
						 52.0f, 32.0f);
	s->rc_ring_seg = win_d2d_rect(rx - 204.0f, y + 276.0f, 204.0f, 34.0f);
	y += 328.0f + 12.0f;

	/* 卡片 3：播放体验、原生 5 段均衡器与系统集成 */
	s->rc_card_play = win_d2d_rect(pad, y, cw, 548.0f);
	s->rc_autoplay = win_d2d_rect(rx - 52.0f, y + 36.0f, 52.0f, 32.0f);
	s->rc_remember = win_d2d_rect(rx - 52.0f, y + 84.0f, 52.0f, 32.0f);
	s->rc_keep_screen = win_d2d_rect(rx - 52.0f, y + 132.0f, 52.0f, 32.0f);
	s->rc_tray = win_d2d_rect(rx - 52.0f, y + 180.0f, 52.0f, 32.0f);
	s->rc_hotkeys = win_d2d_rect(rx - 52.0f, y + 228.0f, 52.0f, 32.0f);
	s->rc_replay_gain = win_d2d_rect(rx - 52.0f, y + 276.0f, 52.0f, 32.0f);
	s->rc_eq_enable = win_d2d_rect(rx - 52.0f, y + 324.0f, 52.0f, 32.0f);
	chip_w = (inner_w - 6.0f * (EQ_PRESET_CHIP_COUNT - 1)) /
		 EQ_PRESET_CHIP_COUNT;
	for (i = 0; i < EQ_PRESET_CHIP_COUNT; ++i) {
		s->rc_eq_presets[i] = win_d2d_rect(
			tx + (float)i * (chip_w + 6.0f), y + 368.0f,
			chip_w, 28.0f);
	}
	chip_w = (inner_w - 8.0f * (CROSSFADE_CHIP_COUNT - 1)) /
		 CROSSFADE_CHIP_COUNT;
	for (i = 0; i < CROSSFADE_CHIP_COUNT; ++i) {
		s->rc_crossfades[i] = win_d2d_rect(
			tx + (float)i * (chip_w + 8.0f), y + 432.0f,
			chip_w, 30.0f);
	}
	chip_w = (inner_w - 6.0f * (SLEEP_CHIP_COUNT - 1)) / SLEEP_CHIP_COUNT;
	for (i = 0; i < SLEEP_CHIP_COUNT; ++i) {
		s->rc_sleeps[i] = win_d2d_rect(tx + (float)i * (chip_w + 6.0f),
					       y + 500.0f, chip_w, 32.0f);
	}
	y += 548.0f + 12.0f;

	/* 卡片 4：本地曲库与存储 */
	s->rc_card_lib = win_d2d_rect(pad, y, cw, 286.0f);
	s->rc_opt_audio = win_d2d_rect(rx - 52.0f, y + 86.0f, 52.0f, 32.0f);
	chip_w = (inner_w - 8.0f * (BITRATE_CHIP_COUNT - 1)) /
		 BITRATE_CHIP_COUNT;
	for (i = 0; i < BITRATE_CHIP_COUNT; ++i) {
		s->rc_bitrates[i] = win_d2d_rect(
			tx + (float)i * (chip_w + 8.0f), y + 152.0f,
			chip_w, 32.0f);
	}
	chip_w = (inner_w - 8.0f) * 0.5f;
	s->rc_import_local = win_d2d_rect(tx, y + 196.0f, chip_w, 34.0f);
	s->rc_import_folder = win_d2d_rect(tx + chip_w + 8.0f, y + 196.0f,
					   chip_w, 34.0f);
	s->rc_open_dir = win_d2d_rect(tx, y + 238.0f, chip_w, 34.0f);
	s->rc_clear_cache = win_d2d_rect(tx + chip_w + 8.0f, y + 238.0f,
					 chip_w, 34.0f);
	y += 286.0f + 12.0f;

	/* 卡片 5：解析组件与 Cookies */
	s->rc_card_engine = win_d2d_rect(pad, y, cw, 134.0f);
	if (s->info.has_cookies) {
		s->rc_clear_cookies = win_d2d_rect(rx - 72.0f, y + 38.0f,
						   72.0f, 34.0f);
		s->rc_import_cookies = win_d2d_rect(
			tx, y + 38.0f,
			s->rc_clear_cookies.left - 8.0f - tx, 34.0f);
	} else {
		s->rc_clear_cookies = win_d2d_rect(0.0f, 0.0f, 0.0f, 0.0f);
		s->rc_import_cookies = win_d2d_rect(tx, y + 38.0f,
						    inner_w, 34.0f);
	}
	s->rc_update_ytdl = win_d2d_rect(tx, y + 84.0f, inner_w, 34.0f);
	y += 134.0f + 12.0f;

	/* 卡片 6：跨端生态、统计与维护 */
	s->rc_card_eco = win_d2d_rect(pad, y, cw, 178.0f);
	chip_w = (inner_w - 16.0f) / 3.0f;
	s->rc_open_stats = win_d2d_rect(tx, y + 38.0f, chip_w, 34.0f);
	s->rc_stats_poster = win_d2d_rect(tx + chip_w + 8.0f, y + 38.0f,
					  chip_w, 34.0f);
	s->rc_mini_mode = win_d2d_rect(tx + (chip_w + 8.0f) * 2.0f, y + 38.0f,
				       chip_w, 34.0f);
	s->rc_lan_sync = win_d2d_rect(tx, y + 84.0f, chip_w, 34.0f);
	s->rc_export_bak = win_d2d_rect(tx + chip_w + 8.0f, y + 84.0f,
					chip_w, 34.0f);
	s->rc_import_bak = win_d2d_rect(tx + (chip_w + 8.0f) * 2.0f, y + 84.0f,
					chip_w, 34.0f);
	s->rc_check_update = win_d2d_rect(tx, y + 130.0f, inner_w, 34.0f);
	y += 178.0f + 14.0f;

	/* 底部 GPL-3.0-only 许可声明 */
	s->rc_footer1 = win_d2d_rect(pad, y, cw, 18.0f);
	s->rc_footer2 = win_d2d_rect(pad, y + 20.0f, cw, 18.0f);
	s->content_h = y + 52.0f;
	s->max_scroll = s->content_h > h ? s->content_h - h : 0.0f;
	if (s->scroll_y > s->max_scroll)
		s->scroll_y = s->max_scroll;
	if (s->scroll_y < 0.0f)
		s->scroll_y = 0.0f;
}

static void swin_draw_card(struct settings_win_state *s,
			   const struct win_palette *pal, D2D1_RECT_F rc,
			   const wchar_t *title, float sy)
{
	D2D1_RECT_F r = shift_rect(rc, -sy);

	win_draw_round_fill(s->rt, s->br, r, 20.0f, pal->surface_low);
	win_draw_round_stroke(s->rt, s->br, r, 20.0f, 1.0f,
			      pal->outline_variant);
	win_draw_text(s->rt, s->br, s->gfx->fmt_label, title,
		      win_d2d_rect(r.left + 16.0f, r.top + 10.0f,
				   (r.right - r.left) - 32.0f, 20.0f),
		      pal->primary, DWRITE_TEXT_ALIGNMENT_LEADING);
}

static void swin_draw_pill_btn(struct settings_win_state *s,
			       const struct win_palette *pal, D2D1_RECT_F rc,
			       const wchar_t *label, bool tonal, bool hovered,
			       bool enabled)
{
	D2D1_COLOR_F fg = tonal ? pal->on_secondary_container : pal->on_surface;

	if (!enabled)
		fg.a *= 0.45f;
	if (tonal) {
		D2D1_COLOR_F bg = pal->secondary_container;

		if (!enabled)
			bg.a *= 0.5f;
		win_draw_pill_fill(s->rt, s->br, rc, bg);
	} else {
		win_draw_pill_stroke(s->rt, s->br, rc, 1.1f, pal->outline);
	}
	if (hovered && enabled)
		win_draw_pill_fill(s->rt, s->br, rc, pal->state_hover);
	win_draw_text(s->rt, s->br, s->gfx->fmt_label, label, rc, fg,
		      DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void swin_paint(struct settings_win_state *s)
{
	struct win_palette pal;
	RECT cr;
	float sc = get_dpi_scale(s->hwnd);
	float w, h, sy, tx, rx;
	bool dark = s->cfg->mode == WIN_THEME_DARK;
	int hover_seg;
	double t;
	wchar_t buf[128];
	int i;
	HRESULT hr;

	if (!ensure_d2d_pair(s->hwnd, s->gfx->d2d, &s->rt, &s->br))
		return;
	GetClientRect(s->hwnd, &cr);
	w = (float)cr.right / sc;
	h = (float)cr.bottom / sc;
	swin_layout(s, w, h);
	sy = s->scroll_y;
	tx = 32.0f;
	rx = w - 22.0f - 16.0f;
	win_palette_compute(s->cfg, &pal);

	ID2D1HwndRenderTarget_BeginDraw(s->rt);
	ID2D1HwndRenderTarget_Clear(s->rt, &pal.surface);

	/* 卡片 1：外观与 Monet 动态配色 */
	swin_draw_card(s, &pal, s->rc_card_appear, L"外观与 Monet 动态配色", sy);
	hover_seg = s->hover == SHIT_LIGHT ? 0
		    : (s->hover == SHIT_DARK ? 1 : -1);
	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"深浅主题",
		      win_d2d_rect(tx, s->rc_seg_mode.top - sy, 140.0f, 36.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_segmented_2(s->rt, s->gfx, s->br,
			     shift_rect(s->rc_seg_mode, -sy),
			     L"浅色", L"深色", dark ? 1 : 0, hover_seg, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"主题色种子",
		      win_d2d_rect(tx, s->rc_seeds[0].top - sy, 120.0f, 28.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	for (i = 0; i < WIN_MONET_PRESET_COUNT; ++i) {
		int rgb[3];
		D2D1_COLOR_F col;
		D2D1_RECT_F rc = shift_rect(s->rc_seeds[i], -sy);
		bool active;

		win_monet_preset_rgb(i, rgb);
		col = win_monet_swatch_color(rgb, dark);
		active = seed_matches(s->cfg->colors[0], rgb);
		if (active) {
			win_draw_circle_stroke(s->rt, s->br,
					       win_rect_scale(rc, 1.24f),
					       2.2f, pal.primary);
		} else if (s->hover == SHIT_SEED && s->hover_idx == i) {
			win_draw_circle_stroke(s->rt, s->br,
					       win_rect_scale(rc, 1.18f),
					       1.5f, pal.outline);
		}
		win_draw_circle_fill(s->rt, s->br, rc, col);
	}
	{
		D2D1_RECT_F c_rc = shift_rect(s->rc_custom_color, -sy);
		bool custom_on = is_custom_seed(s->cfg->colors[0]);

		if (custom_on)
			win_draw_circle_stroke(s->rt, s->br,
					       win_rect_scale(c_rc, 1.24f),
					       2.2f, pal.primary);
		else if (s->hover == SHIT_CUSTOM_COLOR)
			win_draw_circle_stroke(s->rt, s->br,
					       win_rect_scale(c_rc, 1.18f),
					       1.5f, pal.outline);
		win_draw_rainbow_ball(s->rt, s->gfx, s->br, c_rc, custom_on);
	}

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"背景壁纸",
		      win_d2d_rect(tx, s->rc_pick_wp.top - sy - 2.0f,
				   s->rc_pick_wp.left - tx - 8.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      wp_basename(s->cfg->wallpaper),
		      win_d2d_rect(tx, s->rc_pick_wp.top - sy + 18.0f,
				   s->rc_pick_wp.left - tx - 8.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_pick_wp, -sy),
			   L"选择壁纸", true, s->hover == SHIT_PICK_WP, true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_crop_wp, -sy),
			   L"裁剪", false, s->hover == SHIT_CROP_WP,
			   s->cfg->wallpaper[0] != L'\0');
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_clear_wp, -sy),
			   L"清除", false, s->hover == SHIT_CLEAR_WP,
			   s->cfg->wallpaper[0] != L'\0');

	t = (s->cfg->panel_alpha - 0.3) / 0.7;
	if (t < 0.0)
		t = 0.0;
	if (t > 1.0)
		t = 1.0;
	win_swprintf(buf, 128, L"面板不透明度 (%d%%)",
		   (int)(s->cfg->panel_alpha * 100.0 + 0.5));
	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, buf,
		      win_d2d_rect(tx, s->rc_alpha.top - sy, 180.0f, 28.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_wavy_scrubber(
		s->rt, s->gfx, s->br, shift_rect(s->rc_alpha, -sy), t,
		0.0f, 0.0f, s->hover == SHIT_ALPHA || s->dragging_alpha, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"随封面自动 Monet 取色",
		      win_d2d_rect(tx, s->rc_cover_color.top - sy - 2.0f,
				   280.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"仅在歌曲播放页随封面动态变色，不影响曲库主页配色",
		      win_d2d_rect(tx, s->rc_cover_color.top - sy + 18.0f,
				   320.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_cover_color, -sy),
			   s->cfg->cover_dynamic_color,
			   s->hover == SHIT_COVER_COLOR, &pal);

	/* 卡片 2：全屏播放页与动效 */
	swin_draw_card(s, &pal, s->rc_card_nowplay, L"全屏播放页与动效", sy);
	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"封面氛围模糊背景",
		      win_d2d_rect(tx, s->rc_np_blur.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"在全屏播放页将当前歌曲封面柔化为沉浸光晕底图",
		      win_d2d_rect(tx, s->rc_np_blur.top - sy + 18.0f,
				   310.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_np_blur, -sy),
			   s->cfg->now_playing_blur_bg,
			   s->hover == SHIT_NP_BLUR, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"圆形封面唱片旋转",
		      win_d2d_rect(tx, s->rc_vinyl_spin.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"播放时大圆形封面缓慢旋转，暂停时平滑停住",
		      win_d2d_rect(tx, s->rc_vinyl_spin.top - sy + 18.0f,
				   310.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_vinyl_spin, -sy),
			   s->cfg->cover_vinyl_spin,
			   s->hover == SHIT_VINYL_SPIN, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"实时音频能量律动",
		      win_d2d_rect(tx, s->rc_audio_reactive.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"按实时音轨能量包络驱动波浪振幅，零录音权限",
		      win_d2d_rect(tx, s->rc_audio_reactive.top - sy + 18.0f,
				   310.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_audio_reactive, -sy),
			   s->cfg->audio_reactive,
			   s->hover == SHIT_AUDIO_REACTIVE, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"桌面悬浮歌词条",
		      win_d2d_rect(tx, s->rc_desktop_lyrics.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"独立纯透明无阴影双语歌词，右键可锁定或解锁",
		      win_d2d_rect(tx, s->rc_desktop_lyrics.top - sy + 18.0f,
				   310.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_desktop_lyrics, -sy),
			   s->cfg->desktop_lyrics,
			   s->hover == SHIT_DESKTOP_LYRICS, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"锁定桌面歌词（穿透）",
		      win_d2d_rect(tx, s->rc_desktop_lyrics_lock.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"左键穿透不遮挡操作，右键歌词或在此随时解锁拖动",
		      win_d2d_rect(tx, s->rc_desktop_lyrics_lock.top - sy + 18.0f,
				   310.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_desktop_lyrics_lock, -sy),
			   s->cfg->desktop_lyrics_locked,
			   s->hover == SHIT_DESKTOP_LYRICS_LOCK, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"外圈进度环风格",
		      win_d2d_rect(tx, s->rc_ring_seg.top - sy, 140.0f, 34.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	hover_seg = s->hover == SHIT_RING_WAVY ? 0
		    : (s->hover == SHIT_RING_CLEAN ? 1 : -1);
	win_draw_segmented_2(s->rt, s->gfx, s->br,
			     shift_rect(s->rc_ring_seg, -sy),
			     L"动态波浪", L"极简圆环",
			     s->cfg->wavy_ring_enabled ? 0 : 1, hover_seg,
			     &pal);

	/* 卡片 3：播放体验与系统集成 */
	swin_draw_card(s, &pal, s->rc_card_play, L"播放体验与系统集成", sy);
	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"导入后自动播放",
		      win_d2d_rect(tx, s->rc_autoplay.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"视频转码或本地导入完成后立即播放",
		      win_d2d_rect(tx, s->rc_autoplay.top - sy + 18.0f,
				   280.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_autoplay, -sy),
			   s->cfg->autoplay_import,
			   s->hover == SHIT_AUTOPLAY, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"记住上次播放位置",
		      win_d2d_rect(tx, s->rc_remember.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"重启软件时自动定位到上次聆听的曲目与进度",
		      win_d2d_rect(tx, s->rc_remember.top - sy + 18.0f,
				   290.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_remember, -sy),
			   s->cfg->remember_playback,
			   s->hover == SHIT_REMEMBER, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"保持屏幕常亮",
		      win_d2d_rect(tx, s->rc_keep_screen.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"展示壁纸与波浪进度时阻止系统熄屏",
		      win_d2d_rect(tx, s->rc_keep_screen.top - sy + 18.0f,
				   280.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_keep_screen, -sy),
			   s->cfg->keep_screen_on,
			   s->hover == SHIT_KEEP_SCREEN, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"关闭时最小化到托盘",
		      win_d2d_rect(tx, s->rc_tray.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"点关闭按钮收起到右下角托盘继续后台听歌",
		      win_d2d_rect(tx, s->rc_tray.top - sy + 18.0f,
				   290.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_tray, -sy),
			   s->cfg->minimize_to_tray,
			   s->hover == SHIT_TRAY, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"全局媒体快捷键",
		      win_d2d_rect(tx, s->rc_hotkeys.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"后台支持 Ctrl+Alt+Space / ← / → 切歌与暂停",
		      win_d2d_rect(tx, s->rc_hotkeys.top - sy + 18.0f,
				   310.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_hotkeys, -sy),
			   s->cfg->global_hotkeys,
			   s->hover == SHIT_HOTKEYS, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"响度均衡 (ReplayGain)",
		      win_d2d_rect(tx, s->rc_replay_gain.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"自动平滑不同平台视频导入曲目的音量差异",
		      win_d2d_rect(tx, s->rc_replay_gain.top - sy + 18.0f,
				   310.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_replay_gain, -sy),
			   s->cfg->replay_gain,
			   s->hover == SHIT_REPLAY_GAIN, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"原生 5 段参数均衡器 (EQ)",
		      win_d2d_rect(tx, s->rc_eq_enable.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"纯 C17 浮点 Biquad 滤波 · 6 种声学预设实时切换",
		      win_d2d_rect(tx, s->rc_eq_enable.top - sy + 18.0f,
				   310.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_eq_enable, -sy),
			   s->cfg->eq_enabled, s->hover == SHIT_EQ_ENABLE,
			   &pal);
	for (i = 0; i < EQ_PRESET_CHIP_COUNT; ++i) {
		bool sel = s->cfg->eq_enabled && s->cfg->eq_preset == i;

		win_draw_pill_chip(s->rt, s->gfx, s->br,
				   shift_rect(s->rc_eq_presets[i], -sy),
				   eq_preset_labels[i], sel,
				   s->hover == SHIT_EQ_PRESET &&
				   s->hover_idx == i, &pal);
	}

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"切歌柔和淡入淡出",
		      win_d2d_rect(tx, s->rc_crossfades[0].top - sy - 24.0f,
				   180.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	for (i = 0; i < CROSSFADE_CHIP_COUNT; ++i) {
		bool sel = s->cfg->crossfade_ms == crossfade_values[i];

		win_draw_pill_chip(s->rt, s->gfx, s->br,
				   shift_rect(s->rc_crossfades[i], -sy),
				   crossfade_labels[i], sel,
				   s->hover == SHIT_CROSSFADE &&
				   s->hover_idx == i, &pal);
	}

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"睡眠定时关闭",
		      win_d2d_rect(tx, s->rc_sleeps[0].top - sy - 24.0f,
				   140.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	if (s->info.sleep_selected_min == -1) {
		win_draw_text(s->rt, s->br, s->gfx->fmt_mono, L"播完本首后停",
			      win_d2d_rect(rx - 140.0f,
					   s->rc_sleeps[0].top - sy - 24.0f,
					   140.0f, 20.0f),
			      pal.primary, DWRITE_TEXT_ALIGNMENT_TRAILING);
	} else if (s->info.sleep_remaining_sec > 0) {
		int rem = s->info.sleep_remaining_sec;

		win_swprintf(buf, 128, L"剩余 %02d:%02d", rem / 60, rem % 60);
		win_draw_text(s->rt, s->br, s->gfx->fmt_mono, buf,
			      win_d2d_rect(rx - 120.0f,
					   s->rc_sleeps[0].top - sy - 24.0f,
					   120.0f, 20.0f),
			      pal.primary, DWRITE_TEXT_ALIGNMENT_TRAILING);
	}
	for (i = 0; i < SLEEP_CHIP_COUNT; ++i) {
		int mins = sleep_values[i];
		bool sel = mins == 0
			   ? (s->info.sleep_remaining_sec == 0 &&
			      s->info.sleep_selected_min == 0)
			   : (mins == -1
			      ? (s->info.sleep_selected_min == -1)
			      : (s->info.sleep_remaining_sec > 0 &&
				 s->info.sleep_selected_min == mins));

		win_draw_pill_chip(s->rt, s->gfx, s->br,
				   shift_rect(s->rc_sleeps[i], -sy),
				   sleep_labels[i], sel,
				   s->hover == SHIT_SLEEP && s->hover_idx == i,
				   &pal);
	}

	/* 卡片 4：本地曲库与存储 */
	swin_draw_card(s, &pal, s->rc_card_lib, L"本地曲库与存储", sy);
	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"当前曲库统计",
		      win_d2d_rect(tx, s->rc_card_lib.top - sy + 36.0f,
				   140.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_swprintf(buf, 128, L"%d 首 · %.1f MB", s->info.track_count,
		   (double)s->info.total_library_bytes / (1024.0 * 1024.0));
	win_draw_text(s->rt, s->br, s->gfx->fmt_mono, buf,
		      win_d2d_rect(rx - 170.0f, s->rc_card_lib.top - sy + 36.0f,
				   170.0f, 20.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_TRAILING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small, s->audio_dir,
		      win_d2d_rect(tx, s->rc_card_lib.top - sy + 60.0f,
				   rx - tx, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"自动优化曲库体积",
		      win_d2d_rect(tx, s->rc_opt_audio.top - sy - 2.0f,
				   240.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"将大体积无损自动转码为高兼容 M4A（已优化曲目不重复处理）",
		      win_d2d_rect(tx, s->rc_opt_audio.top - sy + 18.0f,
				   320.0f, 18.0f),
		      pal.on_surface_variant, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_m3_switch(s->rt, s->gfx, s->br,
			   shift_rect(s->rc_opt_audio, -sy),
			   s->cfg->optimize_audio,
			   s->hover == SHIT_OPT_AUDIO, &pal);

	win_draw_text(s->rt, s->br, s->gfx->fmt_regular, L"压缩目标音质",
		      win_d2d_rect(tx, s->rc_bitrates[0].top - sy - 22.0f,
				   160.0f, 20.0f),
		      pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	for (i = 0; i < BITRATE_CHIP_COUNT; ++i) {
		bool sel = s->cfg->audio_bitrate_kbps == bitrate_values[i];

		win_draw_pill_chip(s->rt, s->gfx, s->br,
				   shift_rect(s->rc_bitrates[i], -sy),
				   bitrate_labels[i], sel,
				   s->hover == SHIT_BITRATE &&
				   s->hover_idx == i, &pal);
	}
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_import_local, -sy),
			   L"导入本地音频", true,
			   s->hover == SHIT_IMPORT_LOCAL, true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_import_folder, -sy),
			   L"整夹扫描导入", true,
			   s->hover == SHIT_IMPORT_FOLDER, true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_open_dir, -sy),
			   L"打开曲库目录", false, s->hover == SHIT_OPEN_DIR,
			   true);
	if (s->info.temp_cache_bytes == 0) {
		win_swprintf(buf, 128, L"清缓存 (0 B)");
	} else if (s->info.temp_cache_bytes < 1024ULL) {
		win_swprintf(buf, 128, L"清缓存 (%llu B)",
			   (unsigned long long)s->info.temp_cache_bytes);
	} else if (s->info.temp_cache_bytes < 1024ULL * 1024ULL) {
		win_swprintf(buf, 128, L"清缓存 (%.1f KB)",
			   (double)s->info.temp_cache_bytes / 1024.0);
	} else if (s->info.temp_cache_bytes < 1024ULL * 1024ULL * 1024ULL) {
		win_swprintf(buf, 128, L"清缓存 (%.1f MB)",
			   (double)s->info.temp_cache_bytes /
			   (1024.0 * 1024.0));
	} else {
		win_swprintf(buf, 128, L"清缓存 (%.2f GB)",
			   (double)s->info.temp_cache_bytes /
			   (1024.0 * 1024.0 * 1024.0));
	}
	buf[127] = L'\0';
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_clear_cache, -sy),
			   buf, false, s->hover == SHIT_CLEAR_CACHE, true);

	/* 卡片 4：解析组件与 Cookies */
	swin_draw_card(s, &pal, s->rc_card_engine, L"解析组件与 Cookies", sy);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_import_cookies, -sy),
			   s->info.has_cookies ? L"更换 cookies.txt"
					       : L"导入 cookies.txt",
			   true, s->hover == SHIT_IMPORT_COOKIES, true);
	if (s->info.has_cookies) {
		swin_draw_pill_btn(s, &pal,
				   shift_rect(s->rc_clear_cookies, -sy),
				   L"清除", false,
				   s->hover == SHIT_CLEAR_COOKIES, true);
	}
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_update_ytdl, -sy),
			   s->info.updating_ytdl ? L"正在更新 yt-dlp 组件…"
						 : L"在线更新 yt-dlp 解析组件",
			   false, s->hover == SHIT_UPDATE_YTDL,
			   !s->info.updating_ytdl);

	/* 卡片 6：跨端生态、统计与维护 */
	swin_draw_card(s, &pal, s->rc_card_eco, L"跨端生态、统计与维护", sy);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_open_stats, -sy),
			   L"听歌足迹", true, s->hover == SHIT_OPEN_STATS,
			   true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_stats_poster, -sy),
			   L"足迹海报 PNG", false,
			   s->hover == SHIT_STATS_POSTER, true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_mini_mode, -sy),
			   L"迷你模式", false, s->hover == SHIT_MINI_MODE,
			   true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_lan_sync, -sy),
			   L"局域网同步", true, s->hover == SHIT_LAN_SYNC,
			   true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_export_bak, -sy),
			   L"导出备份", false, s->hover == SHIT_EXPORT_BAK,
			   true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_import_bak, -sy),
			   L"恢复备份", false, s->hover == SHIT_IMPORT_BAK,
			   true);
	swin_draw_pill_btn(s, &pal, shift_rect(s->rc_check_update, -sy),
			   L"检查官方服务器更新", true,
			   s->hover == SHIT_CHECK_UPDATE, true);

	/* 底部 GPL-3.0-only 版权声明 */
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"GPL-3.0-only授权许可证",
		      shift_rect(s->rc_footer1, -sy), pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_CENTER);
	win_draw_text(s->rt, s->br, s->gfx->fmt_small,
		      L"版权归 linus trevian 所有",
		      shift_rect(s->rc_footer2, -sy), pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	/* 右侧细滚动条 */
	if (s->max_scroll > 0.0f) {
		float th = h * (h / s->content_h);
		float ty;
		D2D1_COLOR_F sb = pal.outline;

		if (th < 28.0f)
			th = 28.0f;
		ty = (s->scroll_y / s->max_scroll) * (h - th - 12.0f) + 6.0f;
		sb.a = 0.45f;
		win_draw_round_fill(s->rt, s->br,
				    win_d2d_rect(w - 7.0f, ty, 4.0f, th),
				    2.0f, sb);
	}

	hr = ID2D1HwndRenderTarget_EndDraw(s->rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		release_d2d_pair(&s->rt, &s->br);
}

static enum settings_hit swin_hit(struct settings_win_state *s, float x,
				  float y, int *out_idx)
{
	float cy = y + s->scroll_y;
	int i;

	if (out_idx)
		*out_idx = -1;
	if (win_pt_in_rect(x, cy, s->rc_seg_mode)) {
		float mx = (s->rc_seg_mode.left + s->rc_seg_mode.right) * 0.5f;

		return x < mx ? SHIT_LIGHT : SHIT_DARK;
	}
	for (i = 0; i < WIN_MONET_PRESET_COUNT; ++i) {
		if (win_pt_in_circle(x, cy, s->rc_seeds[i])) {
			if (out_idx)
				*out_idx = i;
			return SHIT_SEED;
		}
	}
	if (win_pt_in_circle(x, cy, s->rc_custom_color))
		return SHIT_CUSTOM_COLOR;
	if (win_pt_in_rect(x, cy, s->rc_pick_wp))
		return SHIT_PICK_WP;
	if (win_pt_in_rect(x, cy, s->rc_crop_wp) && s->cfg->wallpaper[0])
		return SHIT_CROP_WP;
	if (win_pt_in_rect(x, cy, s->rc_clear_wp) && s->cfg->wallpaper[0])
		return SHIT_CLEAR_WP;
	if (win_pt_in_rect(x, cy, s->rc_alpha))
		return SHIT_ALPHA;
	if (win_pt_in_rect(x, cy, s->rc_cover_color))
		return SHIT_COVER_COLOR;
	if (win_pt_in_rect(x, cy, s->rc_np_blur))
		return SHIT_NP_BLUR;
	if (win_pt_in_rect(x, cy, s->rc_vinyl_spin))
		return SHIT_VINYL_SPIN;
	if (win_pt_in_rect(x, cy, s->rc_audio_reactive))
		return SHIT_AUDIO_REACTIVE;
	if (win_pt_in_rect(x, cy, s->rc_desktop_lyrics))
		return SHIT_DESKTOP_LYRICS;
	if (win_pt_in_rect(x, cy, s->rc_desktop_lyrics_lock))
		return SHIT_DESKTOP_LYRICS_LOCK;
	if (win_pt_in_rect(x, cy, s->rc_ring_seg)) {
		float mx = (s->rc_ring_seg.left + s->rc_ring_seg.right) * 0.5f;

		return x < mx ? SHIT_RING_WAVY : SHIT_RING_CLEAN;
	}
	if (win_pt_in_rect(x, cy, s->rc_autoplay))
		return SHIT_AUTOPLAY;
	if (win_pt_in_rect(x, cy, s->rc_remember))
		return SHIT_REMEMBER;
	if (win_pt_in_rect(x, cy, s->rc_keep_screen))
		return SHIT_KEEP_SCREEN;
	if (win_pt_in_rect(x, cy, s->rc_tray))
		return SHIT_TRAY;
	if (win_pt_in_rect(x, cy, s->rc_hotkeys))
		return SHIT_HOTKEYS;
	if (win_pt_in_rect(x, cy, s->rc_replay_gain))
		return SHIT_REPLAY_GAIN;
	if (win_pt_in_rect(x, cy, s->rc_eq_enable))
		return SHIT_EQ_ENABLE;
	for (i = 0; i < EQ_PRESET_CHIP_COUNT; ++i) {
		if (win_pt_in_rect(x, cy, s->rc_eq_presets[i])) {
			if (out_idx)
				*out_idx = i;
			return SHIT_EQ_PRESET;
		}
	}
	for (i = 0; i < CROSSFADE_CHIP_COUNT; ++i) {
		if (win_pt_in_rect(x, cy, s->rc_crossfades[i])) {
			if (out_idx)
				*out_idx = i;
			return SHIT_CROSSFADE;
		}
	}
	for (i = 0; i < SLEEP_CHIP_COUNT; ++i) {
		if (win_pt_in_rect(x, cy, s->rc_sleeps[i])) {
			if (out_idx)
				*out_idx = i;
			return SHIT_SLEEP;
		}
	}
	if (win_pt_in_rect(x, cy, s->rc_opt_audio))
		return SHIT_OPT_AUDIO;
	for (i = 0; i < BITRATE_CHIP_COUNT; ++i) {
		if (win_pt_in_rect(x, cy, s->rc_bitrates[i])) {
			if (out_idx)
				*out_idx = i;
			return SHIT_BITRATE;
		}
	}
	if (win_pt_in_rect(x, cy, s->rc_import_local))
		return SHIT_IMPORT_LOCAL;
	if (win_pt_in_rect(x, cy, s->rc_import_folder))
		return SHIT_IMPORT_FOLDER;
	if (win_pt_in_rect(x, cy, s->rc_open_dir))
		return SHIT_OPEN_DIR;
	if (win_pt_in_rect(x, cy, s->rc_clear_cache))
		return SHIT_CLEAR_CACHE;
	if (win_pt_in_rect(x, cy, s->rc_import_cookies))
		return SHIT_IMPORT_COOKIES;
	if (s->info.has_cookies && win_pt_in_rect(x, cy, s->rc_clear_cookies))
		return SHIT_CLEAR_COOKIES;
	if (!s->info.updating_ytdl && win_pt_in_rect(x, cy, s->rc_update_ytdl))
		return SHIT_UPDATE_YTDL;
	if (win_pt_in_rect(x, cy, s->rc_open_stats))
		return SHIT_OPEN_STATS;
	if (win_pt_in_rect(x, cy, s->rc_stats_poster))
		return SHIT_STATS_POSTER;
	if (win_pt_in_rect(x, cy, s->rc_mini_mode))
		return SHIT_MINI_MODE;
	if (win_pt_in_rect(x, cy, s->rc_lan_sync))
		return SHIT_LAN_SYNC;
	if (win_pt_in_rect(x, cy, s->rc_export_bak))
		return SHIT_EXPORT_BAK;
	if (win_pt_in_rect(x, cy, s->rc_import_bak))
		return SHIT_IMPORT_BAK;
	if (win_pt_in_rect(x, cy, s->rc_check_update))
		return SHIT_CHECK_UPDATE;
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
	/* 拖动期间仅实时重绘不落盘，避免每像素写磁盘导致卡顿 */
	if (s->cbs.on_changed)
		s->cbs.on_changed(false, false, s->cbs.ctx);
	InvalidateRect(s->hwnd, NULL, FALSE);
}

static void swin_handle_click(struct settings_win_state *s, float x, float y)
{
	HWND self = s->hwnd;
	int idx = -1;
	enum settings_hit h = swin_hit(s, x, y, &idx);
	wchar_t path[WIN_PATH_CAP] = { 0 };
	int picked_rgb[3];

	if (s->in_modal)
		return;
	switch (h) {
	case SHIT_LIGHT:
		s->cfg->mode = WIN_THEME_LIGHT;
		apply_dwm_chrome(s->hwnd, false);
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_DARK:
		s->cfg->mode = WIN_THEME_DARK;
		apply_dwm_chrome(s->hwnd, true);
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_SEED:
		if (idx >= 0) {
			win_monet_preset_rgb(idx, s->cfg->colors[0]);
			if (s->cbs.on_changed)
				s->cbs.on_changed(false, true, s->cbs.ctx);
		}
		break;
	case SHIT_CUSTOM_COLOR:
		s->in_modal = true;
		if (win_open_color_picker_dialog(self, s->gfx, s->cfg,
						 picked_rgb)) {
			if (swin != s || !IsWindow(self))
				return;
			memcpy(s->cfg->colors[0], picked_rgb,
			       sizeof(picked_rgb));
			if (s->cbs.on_changed)
				s->cbs.on_changed(false, true, s->cbs.ctx);
		}
		if (swin != s || !IsWindow(self))
			return;
		s->in_modal = false;
		break;
	case SHIT_PICK_WP:
		s->in_modal = true;
		if (win_pick_wallpaper(self, path, WIN_PATH_CAP)) {
			float cx = 0.0f, cy = 0.0f, cw = 1.0f, ch = 1.0f;

			if (swin != s || !IsWindow(self))
				return;
			if (win_open_crop_dialog(self, s->gfx, s->cfg,
						 L"调整壁纸位置与裁剪", path,
						 16.0f / 9.0f, false,
						 &cx, &cy, &cw, &ch)) {
				if (swin != s || !IsWindow(self))
					return;
				if (!win_settings_set_wallpaper_cropped(
					    s->cfg, path, cx, cy, cw, ch))
					win_settings_set_wallpaper(s->cfg,
								   path);
				if (s->cbs.on_changed)
					s->cbs.on_changed(true, true,
							  s->cbs.ctx);
			}
		}
		if (swin != s || !IsWindow(self))
			return;
		s->in_modal = false;
		break;
	case SHIT_CROP_WP:
		if (s->cfg->wallpaper[0]) {
			float cx = 0.0f, cy = 0.0f, cw = 1.0f, ch = 1.0f;
			wchar_t cur_wp[WIN_PATH_CAP];

			win_swprintf(cur_wp, WIN_PATH_CAP, L"%ls",
				     s->cfg->wallpaper);
			s->in_modal = true;
			if (win_open_crop_dialog(self, s->gfx, s->cfg,
						 L"调整当前壁纸裁剪", cur_wp,
						 16.0f / 9.0f, false,
						 &cx, &cy, &cw, &ch)) {
				if (swin != s || !IsWindow(self))
					return;
				if (win_settings_set_wallpaper_cropped(
					    s->cfg, cur_wp, cx, cy, cw, ch) &&
				    s->cbs.on_changed)
					s->cbs.on_changed(true, true,
							  s->cbs.ctx);
			}
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_CLEAR_WP:
		win_settings_clear_wallpaper(s->cfg);
		if (s->cbs.on_changed)
			s->cbs.on_changed(true, true, s->cbs.ctx);
		break;
	case SHIT_ALPHA:
		s->dragging_alpha = true;
		SetCapture(s->hwnd);
		swin_update_alpha(s, x);
		break;
	case SHIT_COVER_COLOR:
		s->cfg->cover_dynamic_color = !s->cfg->cover_dynamic_color;
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_NP_BLUR:
		s->cfg->now_playing_blur_bg = !s->cfg->now_playing_blur_bg;
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_VINYL_SPIN:
		s->cfg->cover_vinyl_spin = !s->cfg->cover_vinyl_spin;
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_RING_WAVY:
		s->cfg->wavy_ring_enabled = true;
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_RING_CLEAN:
		s->cfg->wavy_ring_enabled = false;
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_AUTOPLAY:
		s->cfg->autoplay_import = !s->cfg->autoplay_import;
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_REMEMBER:
		s->cfg->remember_playback = !s->cfg->remember_playback;
		if (s->cbs.on_changed)
			s->cbs.on_changed(false, true, s->cbs.ctx);
		break;
	case SHIT_KEEP_SCREEN:
		s->cfg->keep_screen_on = !s->cfg->keep_screen_on;
		if (s->cbs.on_keep_screen_changed)
			s->cbs.on_keep_screen_changed(s->cfg->keep_screen_on,
						      s->cbs.ctx);
		break;
	case SHIT_TRAY:
		s->cfg->minimize_to_tray = !s->cfg->minimize_to_tray;
		if (s->cbs.on_tray_changed)
			s->cbs.on_tray_changed(s->cfg->minimize_to_tray,
					       s->cbs.ctx);
		break;
	case SHIT_HOTKEYS:
		s->cfg->global_hotkeys = !s->cfg->global_hotkeys;
		if (s->cbs.on_hotkeys_changed)
			s->cbs.on_hotkeys_changed(s->cfg->global_hotkeys,
						  s->cbs.ctx);
		break;
	case SHIT_SLEEP:
		if (idx >= 0 && idx < SLEEP_CHIP_COUNT &&
		    s->cbs.on_sleep_timer_select)
			s->cbs.on_sleep_timer_select(sleep_values[idx],
						     s->cbs.ctx);
		break;
	case SHIT_OPT_AUDIO:
		s->cfg->optimize_audio = !s->cfg->optimize_audio;
		if (s->cbs.on_optimize_changed)
			s->cbs.on_optimize_changed(s->cfg->optimize_audio,
						   s->cbs.ctx);
		break;
	case SHIT_BITRATE:
		if (idx >= 0 && idx < BITRATE_CHIP_COUNT) {
			s->cfg->audio_bitrate_kbps = bitrate_values[idx];
			if (s->cbs.on_bitrate_changed)
				s->cbs.on_bitrate_changed(bitrate_values[idx],
							  s->cbs.ctx);
		}
		break;
	case SHIT_IMPORT_LOCAL:
		if (s->cbs.on_import_local_audio) {
			s->in_modal = true;
			s->cbs.on_import_local_audio(s->cbs.ctx);
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_IMPORT_FOLDER:
		if (s->cbs.on_import_local_folder) {
			s->in_modal = true;
			s->cbs.on_import_local_folder(s->cbs.ctx);
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_OPEN_DIR:
		ShellExecuteW(s->hwnd, L"open", s->audio_dir, NULL, NULL,
			      SW_SHOWNORMAL);
		break;
	case SHIT_CLEAR_CACHE:
		if (s->cbs.on_clear_temp_cache)
			s->cbs.on_clear_temp_cache(s->cbs.ctx);
		break;
	case SHIT_IMPORT_COOKIES:
		if (s->cbs.on_import_cookies) {
			s->in_modal = true;
			s->cbs.on_import_cookies(s->cbs.ctx);
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_CLEAR_COOKIES:
		if (s->cbs.on_clear_cookies)
			s->cbs.on_clear_cookies(s->cbs.ctx);
		break;
	case SHIT_UPDATE_YTDL:
		if (s->cbs.on_update_ytdl)
			s->cbs.on_update_ytdl(s->cbs.ctx);
		break;
	case SHIT_AUDIO_REACTIVE:
		s->cfg->audio_reactive = !s->cfg->audio_reactive;
		if (s->cbs.on_audio_reactive_changed)
			s->cbs.on_audio_reactive_changed(s->cfg->audio_reactive,
							 s->cbs.ctx);
		break;
	case SHIT_DESKTOP_LYRICS:
		s->cfg->desktop_lyrics = !s->cfg->desktop_lyrics;
		if (s->cbs.on_desktop_lyrics_changed)
			s->cbs.on_desktop_lyrics_changed(s->cfg->desktop_lyrics,
							 s->cbs.ctx);
		break;
	case SHIT_DESKTOP_LYRICS_LOCK:
		s->cfg->desktop_lyrics_locked = !s->cfg->desktop_lyrics_locked;
		if (s->cbs.on_desktop_lyrics_lock_changed)
			s->cbs.on_desktop_lyrics_lock_changed(
				s->cfg->desktop_lyrics_locked, s->cbs.ctx);
		break;
	case SHIT_REPLAY_GAIN:
		s->cfg->replay_gain = !s->cfg->replay_gain;
		if (s->cbs.on_replay_gain_changed)
			s->cbs.on_replay_gain_changed(s->cfg->replay_gain,
						       s->cbs.ctx);
		break;
	case SHIT_EQ_ENABLE:
		s->cfg->eq_enabled = !s->cfg->eq_enabled;
		if (s->cbs.on_eq_changed)
			s->cbs.on_eq_changed(s->cfg->eq_enabled,
					     s->cfg->eq_preset,
					     s->cfg->eq_bands, s->cbs.ctx);
		break;
	case SHIT_EQ_PRESET:
		if (idx >= 0 && idx < EQ_PRESET_CHIP_COUNT) {
			s->cfg->eq_enabled = true;
			s->cfg->eq_preset = idx;
			win_eq_preset_gains(idx, s->cfg->eq_bands);
			if (s->cbs.on_eq_changed)
				s->cbs.on_eq_changed(true, idx,
						     s->cfg->eq_bands,
						     s->cbs.ctx);
		}
		break;
	case SHIT_CROSSFADE:
		if (idx >= 0 && idx < CROSSFADE_CHIP_COUNT) {
			s->cfg->crossfade_ms = crossfade_values[idx];
			if (s->cbs.on_crossfade_changed)
				s->cbs.on_crossfade_changed(
					crossfade_values[idx], s->cbs.ctx);
		}
		break;
	case SHIT_OPEN_STATS:
		if (s->cbs.on_open_stats) {
			s->in_modal = true;
			s->cbs.on_open_stats(s->cbs.ctx);
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_STATS_POSTER:
		if (s->cbs.on_export_stats_poster) {
			s->in_modal = true;
			s->cbs.on_export_stats_poster(s->cbs.ctx);
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_MINI_MODE:
		if (s->cbs.on_toggle_mini_mode)
			s->cbs.on_toggle_mini_mode(s->cbs.ctx);
		break;
	case SHIT_LAN_SYNC:
		if (s->cbs.on_open_lan_sync) {
			s->in_modal = true;
			s->cbs.on_open_lan_sync(s->cbs.ctx);
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_EXPORT_BAK:
		if (s->cbs.on_export_backup) {
			s->in_modal = true;
			s->cbs.on_export_backup(s->cbs.ctx);
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_IMPORT_BAK:
		if (s->cbs.on_import_backup) {
			s->in_modal = true;
			s->cbs.on_import_backup(s->cbs.ctx);
			if (swin != s || !IsWindow(self))
				return;
			s->in_modal = false;
		}
		break;
	case SHIT_CHECK_UPDATE:
		if (s->cbs.on_check_update)
			s->cbs.on_check_update(s->cbs.ctx);
		break;
	default:
		return;
	}
	InvalidateRect(s->hwnd, NULL, FALSE);
}

#define WM_SWIN_CACHE_READY	(WM_APP + 210)

static DWORD WINAPI swin_cache_scan_worker(LPVOID arg)
{
	HWND target = (HWND)arg;
	uint64_t *bytes = malloc(sizeof(*bytes));

	if (!bytes)
		return 0;
	*bytes = win_temp_cache_bytes() + win_covers_orphan_bytes() +
		 win_playlists_orphan_bytes();
	if (!PostMessageW(target, WM_SWIN_CACHE_READY, 0, (LPARAM)bytes))
		free(bytes);
	return 0;
}

static void swin_trigger_async_cache_scan(HWND hwnd)
{
	HANDLE th;

	if (!hwnd)
		return;
	th = CreateThread(NULL, 0, swin_cache_scan_worker, hwnd, 0, NULL);
	if (th)
		CloseHandle(th);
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
	case WM_DPICHANGED: {
		const RECT *nr = (const RECT *)lp;
		UINT dpi = HIWORD(wp);

		if (s->rt)
			ID2D1HwndRenderTarget_SetDpi(s->rt, (float)dpi,
						     (float)dpi);
		SetWindowPos(hwnd, NULL, nr->left, nr->top,
			     nr->right - nr->left, nr->bottom - nr->top,
			     SWP_NOZORDER | SWP_NOACTIVATE);
		return 0;
	}
	case WM_SIZE:
		if (s->rt && LOWORD(lp) > 0 && HIWORD(lp) > 0) {
			D2D1_SIZE_U sz = { LOWORD(lp), HIWORD(lp) };

			ID2D1HwndRenderTarget_Resize(s->rt, &sz);
		}
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	case WM_MOUSEWHEEL: {
		short delta = GET_WHEEL_DELTA_WPARAM(wp);

		s->scroll_y -= ((float)delta / 120.0f) * 48.0f;
		if (s->scroll_y < 0.0f)
			s->scroll_y = 0.0f;
		if (s->scroll_y > s->max_scroll)
			s->scroll_y = s->max_scroll;
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	}
	case WM_MOUSEMOVE: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;
		int idx = -1;
		enum settings_hit nh;

		if (!s->tracking_leave) {
			TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE,
						hwnd, 0 };

			TrackMouseEvent(&tme);
			s->tracking_leave = true;
		}
		if (s->dragging_alpha) {
			swin_update_alpha(s, x);
			return 0;
		}
		nh = swin_hit(s, x, y, &idx);
		if (nh != s->hover || idx != s->hover_idx) {
			s->hover = nh;
			s->hover_idx = idx;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_MOUSELEAVE:
		s->tracking_leave = false;
		if (s->hover != SHIT_NONE) {
			s->hover = SHIT_NONE;
			s->hover_idx = -1;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_CAPTURECHANGED:
		if (s->dragging_alpha) {
			s->dragging_alpha = false;
			win_settings_save(s->cfg);
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_CLOSE:
		if (s->in_modal)
			return 0;
		DestroyWindow(hwnd);
		return 0;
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
	case WM_SWIN_CACHE_READY: {
		uint64_t *bytes = (uint64_t *)lp;

		if (bytes) {
			if (*bytes != s->info.temp_cache_bytes) {
				s->info.temp_cache_bytes = *bytes;
				InvalidateRect(hwnd, NULL, FALSE);
			}
			free(bytes);
		}
		return 0;
	}
	case WM_TIMER:
		if (wp == 1) {
			swin_trigger_async_cache_scan(hwnd);
			return 0;
		}
		break;
	case WM_DESTROY:
		KillTimer(hwnd, 1);
		release_d2d_pair(&s->rt, &s->br);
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
		       const struct win_settings_info *info,
		       const struct win_settings_callbacks *cbs)
{
	static bool registered;
	HINSTANCE inst = GetModuleHandleW(NULL);
	float sc = get_dpi_scale(owner);
	RECT wr = { 0, 0, (LONG)(510 * sc), (LONG)(640 * sc) };
	int px, py;
	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;

	if (swin && swin->hwnd) {
		if (info)
			swin->info = *info;
		ShowWindow(swin->hwnd, SW_RESTORE);
		SetForegroundWindow(swin->hwnd);
		InvalidateRect(swin->hwnd, NULL, FALSE);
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
	if (info)
		swin->info = *info;
	if (cbs)
		swin->cbs = *cbs;
	swin->hover_idx = -1;
	win_audio_dir(swin->audio_dir, WIN_PATH_CAP);

	AdjustWindowRectExForDpi(&wr, style, FALSE, 0,
				 GetDpiForWindow(owner));
	calc_centered_pos(owner, wr.right - wr.left, wr.bottom - wr.top,
			  &px, &py);
	swin->hwnd = CreateWindowExW(
		0, L"LumigtkSettingsWin", L"外观与播放设置", style,
		px, py, wr.right - wr.left, wr.bottom - wr.top,
		owner, NULL, inst, NULL);
	if (!swin->hwnd) {
		free(swin);
		swin = NULL;
		return;
	}
	apply_dwm_chrome(swin->hwnd, cfg->mode == WIN_THEME_DARK);
	swin_trigger_async_cache_scan(swin->hwnd);
	SetTimer(swin->hwnd, 1, 5000, NULL);
	ShowWindow(swin->hwnd, SW_SHOW);
	UpdateWindow(swin->hwnd);
}

void win_settings_refresh(const struct win_settings_info *info)
{
	if (!swin || !swin->hwnd || !info)
		return;
	swin->info = *info;
	InvalidateRect(swin->hwnd, NULL, FALSE);
}

bool win_settings_is_open(void)
{
	return swin != NULL && swin->hwnd != NULL && IsWindow(swin->hwnd);
}

void win_settings_close(void)
{
	if (swin && swin->hwnd)
		DestroyWindow(swin->hwnd);
}


/* ---------- Material Design 3 可视化图片位置调整与裁剪弹窗 ---------- */

enum crop_hit {
	CHIT_NONE = 0,
	CHIT_CANVAS,
	CHIT_ZOOM,
	CHIT_RESET,
	CHIT_CANCEL,
	CHIT_APPLY,
};

struct crop_state {
	HWND			hwnd;
	struct win_gfx		*gfx;
	struct win_palette	pal;
	ID2D1HwndRenderTarget	*rt;
	ID2D1SolidColorBrush	*br;
	ID2D1Bitmap		*bmp;
	struct win_image_buf	img;
	wchar_t			heading[96];
	float			aspect;
	bool			circle_guide;
	float			zoom;		/* 1.0 .. 4.0 */
	float			pan_x;		/* DIP 偏移（相对于居中位置） */
	float			pan_y;
	bool			dragging_img;
	bool			dragging_zoom;
	float			drag_start_x;
	float			drag_start_y;
	float			drag_orig_px;
	float			drag_orig_py;
	enum crop_hit		hover;
	D2D1_RECT_F		rc_canvas;
	D2D1_RECT_F		rc_box;
	D2D1_RECT_F		rc_zoom;
	D2D1_RECT_F		rc_reset;
	D2D1_RECT_F		rc_cancel;
	D2D1_RECT_F		rc_apply;
	bool			accepted;
	bool			done;
};

static void crop_compute_layout(struct crop_state *st, float w, float h)
{
	float pad = 20.0f;
	float cw = w - pad * 2.0f;
	float ch = h - 156.0f;
	float bw;
	float bh;
	float max_bw = cw - 36.0f;
	float max_bh = ch - 28.0f;

	st->rc_canvas = win_d2d_rect(pad, 52.0f, cw, ch);
	if (max_bw / max_bh >= st->aspect) {
		bh = max_bh;
		bw = bh * st->aspect;
	} else {
		bw = max_bw;
		bh = bw / st->aspect;
	}
	st->rc_box = win_d2d_rect(
		st->rc_canvas.left + (cw - bw) * 0.5f,
		st->rc_canvas.top + (ch - bh) * 0.5f, bw, bh);
	st->rc_zoom = win_d2d_rect(pad + 64.0f, st->rc_canvas.bottom + 18.0f,
				   cw - 128.0f, 24.0f);
	st->rc_reset = win_d2d_rect(pad, h - 54.0f, 96.0f, 36.0f);
	st->rc_apply = win_d2d_rect(w - pad - 108.0f, h - 54.0f, 108.0f, 36.0f);
	st->rc_cancel = win_d2d_rect(st->rc_apply.left - 10.0f - 84.0f,
				     h - 54.0f, 84.0f, 36.0f);
}

static void crop_image_draw_rect(const struct crop_state *st,
				 D2D1_RECT_F *out_rc)
{
	float bw = st->rc_box.right - st->rc_box.left;
	float bh = st->rc_box.bottom - st->rc_box.top;
	float iw = (float)(st->img.width ? st->img.width : 1);
	float ih = (float)(st->img.height ? st->img.height : 1);
	float base_scale = (bw / iw > bh / ih) ? (bw / iw) : (bh / ih);
	float sc = base_scale * st->zoom;
	float dw = iw * sc;
	float dh = ih * sc;
	float cx = (st->rc_box.left + st->rc_box.right) * 0.5f + st->pan_x;
	float cy = (st->rc_box.top + st->rc_box.bottom) * 0.5f + st->pan_y;

	out_rc->left = cx - dw * 0.5f;
	out_rc->top = cy - dh * 0.5f;
	out_rc->right = cx + dw * 0.5f;
	out_rc->bottom = cy + dh * 0.5f;
}

static void crop_clamp_pan(struct crop_state *st)
{
	float bw = st->rc_box.right - st->rc_box.left;
	float bh = st->rc_box.bottom - st->rc_box.top;
	float iw = (float)(st->img.width ? st->img.width : 1);
	float ih = (float)(st->img.height ? st->img.height : 1);
	float base_scale = (bw / iw > bh / ih) ? (bw / iw) : (bh / ih);
	float dw = iw * base_scale * st->zoom;
	float dh = ih * base_scale * st->zoom;
	float max_x = (dw - bw) * 0.5f;
	float max_y = (dh - bh) * 0.5f;

	if (max_x < 0.0f)
		max_x = 0.0f;
	if (max_y < 0.0f)
		max_y = 0.0f;
	if (st->pan_x < -max_x)
		st->pan_x = -max_x;
	if (st->pan_x > max_x)
		st->pan_x = max_x;
	if (st->pan_y < -max_y)
		st->pan_y = -max_y;
	if (st->pan_y > max_y)
		st->pan_y = max_y;
}

static void crop_extract_norm(const struct crop_state *st,
			      float *cx, float *cy, float *cw, float *ch)
{
	D2D1_RECT_F irc;
	float dw;
	float dh;

	crop_image_draw_rect(st, &irc);
	dw = irc.right - irc.left;
	dh = irc.bottom - irc.top;
	if (dw <= 1.0f || dh <= 1.0f) {
		*cx = 0.0f;
		*cy = 0.0f;
		*cw = 1.0f;
		*ch = 1.0f;
		return;
	}
	*cx = (st->rc_box.left - irc.left) / dw;
	*cy = (st->rc_box.top - irc.top) / dh;
	*cw = (st->rc_box.right - st->rc_box.left) / dw;
	*ch = (st->rc_box.bottom - st->rc_box.top) / dh;
	if (*cx < 0.0f)
		*cx = 0.0f;
	if (*cy < 0.0f)
		*cy = 0.0f;
	if (*cw > 1.0f - *cx)
		*cw = 1.0f - *cx;
	if (*ch > 1.0f - *cy)
		*ch = 1.0f - *cy;
}

static void crop_ensure_bmp(struct crop_state *st)
{
	D2D1_BITMAP_PROPERTIES bp = { 0 };
	D2D1_SIZE_U sz;

	if (st->bmp || !st->rt || !st->img.pixels)
		return;
	bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	bp.dpiX = 96.0f;
	bp.dpiY = 96.0f;
	sz.width = st->img.width;
	sz.height = st->img.height;
	ID2D1HwndRenderTarget_CreateBitmap(st->rt, sz, st->img.pixels,
					   st->img.stride, &bp, &st->bmp);
}

static void crop_paint(struct crop_state *st)
{
	RECT cr;
	float sc;
	D2D1_SIZE_F sz;
	D2D1_RECT_F irc;
	D2D1_COLOR_F scrim = { 0.0f, 0.0f, 0.0f, 0.56f };
	D2D1_COLOR_F white = { 1.0f, 1.0f, 1.0f, 0.92f };
	D2D1_COLOR_F guide = { 1.0f, 1.0f, 1.0f, 0.55f };
	wchar_t zbuf[32];
	float zt;

	if (!ensure_d2d_pair(st->hwnd, st->gfx->d2d, &st->rt, &st->br))
		return;
	crop_ensure_bmp(st);
	GetClientRect(st->hwnd, &cr);
	sc = get_dpi_scale(st->hwnd);
	sz.width = (float)cr.right / sc;
	sz.height = (float)cr.bottom / sc;
	crop_compute_layout(st, sz.width, sz.height);
	crop_clamp_pan(st);
	crop_image_draw_rect(st, &irc);

	ID2D1HwndRenderTarget_BeginDraw(st->rt);
	ID2D1HwndRenderTarget_Clear(st->rt, &st->pal.surface_high);

	win_draw_text(st->rt, st->br, st->gfx->fmt_title, st->heading,
		      win_d2d_rect(20.0f, 12.0f, sz.width - 200.0f, 28.0f),
		      st->pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_text(st->rt, st->br, st->gfx->fmt_small,
		      L"拖动调整位置 · 滚轮缩放",
		      win_d2d_rect(sz.width - 196.0f, 16.0f, 176.0f, 22.0f),
		      st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_TRAILING);

	/* 裁剪画布与遮罩 */
	win_draw_round_fill(st->rt, st->br, st->rc_canvas, 14.0f,
			    st->pal.surface_lowest);
	ID2D1HwndRenderTarget_PushAxisAlignedClip(
		st->rt, &st->rc_canvas, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
	if (st->bmp) {
		ID2D1HwndRenderTarget_DrawBitmap(
			st->rt, st->bmp, &irc, 1.0f,
			D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, NULL);
	}
	/* 四周暗色遮罩衬托取景框 */
	ID2D1SolidColorBrush_SetColor(st->br, &scrim);
	{
		D2D1_RECT_F top_m = { st->rc_canvas.left, st->rc_canvas.top,
				      st->rc_canvas.right, st->rc_box.top };
		D2D1_RECT_F bot_m = { st->rc_canvas.left, st->rc_box.bottom,
				      st->rc_canvas.right,
				      st->rc_canvas.bottom };
		D2D1_RECT_F lft_m = { st->rc_canvas.left, st->rc_box.top,
				      st->rc_box.left, st->rc_box.bottom };
		D2D1_RECT_F rgt_m = { st->rc_box.right, st->rc_box.top,
				      st->rc_canvas.right, st->rc_box.bottom };

		ID2D1HwndRenderTarget_FillRectangle(st->rt, &top_m,
						    (ID2D1Brush *)st->br);
		ID2D1HwndRenderTarget_FillRectangle(st->rt, &bot_m,
						    (ID2D1Brush *)st->br);
		ID2D1HwndRenderTarget_FillRectangle(st->rt, &lft_m,
						    (ID2D1Brush *)st->br);
		ID2D1HwndRenderTarget_FillRectangle(st->rt, &rgt_m,
						    (ID2D1Brush *)st->br);
	}
	/* 九宫格三分辅助线 */
	{
		float bw = st->rc_box.right - st->rc_box.left;
		float bh = st->rc_box.bottom - st->rc_box.top;
		D2D1_COLOR_F grid = { 1.0f, 1.0f, 1.0f, 0.24f };
		int k;

		ID2D1SolidColorBrush_SetColor(st->br, &grid);
		for (k = 1; k <= 2; ++k) {
			D2D1_POINT_2F p0 = { st->rc_box.left + bw * k / 3.0f,
					     st->rc_box.top };
			D2D1_POINT_2F p1 = { p0.x, st->rc_box.bottom };
			D2D1_POINT_2F q0 = { st->rc_box.left,
					     st->rc_box.top + bh * k / 3.0f };
			D2D1_POINT_2F q1 = { st->rc_box.right, q0.y };

			ID2D1HwndRenderTarget_DrawLine(st->rt, p0, p1,
						       (ID2D1Brush *)st->br,
						       1.0f, NULL);
			ID2D1HwndRenderTarget_DrawLine(st->rt, q0, q1,
						       (ID2D1Brush *)st->br,
						       1.0f, NULL);
		}
	}
	ID2D1SolidColorBrush_SetColor(st->br, &white);
	ID2D1HwndRenderTarget_DrawRectangle(st->rt, &st->rc_box,
					    (ID2D1Brush *)st->br, 2.0f, NULL);
	if (st->circle_guide)
		win_draw_circle_stroke(st->rt, st->br, st->rc_box, 1.6f, guide);
	ID2D1HwndRenderTarget_PopAxisAlignedClip(st->rt);
	win_draw_round_stroke(st->rt, st->br, st->rc_canvas, 14.0f, 1.0f,
			      st->pal.outline_variant);

	/* 缩放滑块 */
	zt = (st->zoom - 1.0f) / 3.0f;
	if (zt < 0.0f)
		zt = 0.0f;
	if (zt > 1.0f)
		zt = 1.0f;
	win_draw_text(st->rt, st->br, st->gfx->fmt_small, L"缩放",
		      win_d2d_rect(20.0f, st->rc_zoom.top, 56.0f, 24.0f),
		      st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
	win_draw_wavy_scrubber(st->rt, st->gfx, st->br, st->rc_zoom, zt,
			       0.0f, 0.0f,
			       st->hover == CHIT_ZOOM || st->dragging_zoom,
			       &st->pal);
	win_swprintf(zbuf, 32, L"%.2fx", st->zoom);
	win_draw_text(st->rt, st->br, st->gfx->fmt_small, zbuf,
		      win_d2d_rect(st->rc_zoom.right + 8.0f, st->rc_zoom.top,
				   54.0f, 24.0f),
		      st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_TRAILING);

	/* 底部操作按钮 */
	win_draw_pill_fill(st->rt, st->br, st->rc_reset,
			   st->hover == CHIT_RESET ? st->pal.state_hover
						   : st->pal.surface_highest);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"重置居中",
		      st->rc_reset, st->pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	win_draw_pill_fill(st->rt, st->br, st->rc_cancel,
			   st->hover == CHIT_CANCEL ? st->pal.state_hover
						    : st->pal.surface_highest);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"取消",
		      st->rc_cancel, st->pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	win_draw_pill_fill(st->rt, st->br, st->rc_apply, st->pal.primary);
	if (st->hover == CHIT_APPLY)
		win_draw_pill_fill(st->rt, st->br, st->rc_apply,
				   st->pal.state_primary_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"应用裁剪",
		      st->rc_apply, st->pal.on_primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	if (ID2D1HwndRenderTarget_EndDraw(st->rt, NULL, NULL) ==
	    D2DERR_RECREATE_TARGET) {
		if (st->bmp) {
			ID2D1Bitmap_Release(st->bmp);
			st->bmp = NULL;
		}
		release_d2d_pair(&st->rt, &st->br);
	}
}

static enum crop_hit crop_hit_test(const struct crop_state *st, float x,
				   float y)
{
	if (win_pt_in_rect(x, y, st->rc_apply))
		return CHIT_APPLY;
	if (win_pt_in_rect(x, y, st->rc_cancel))
		return CHIT_CANCEL;
	if (win_pt_in_rect(x, y, st->rc_reset))
		return CHIT_RESET;
	if (win_pt_in_rect(x, y, st->rc_zoom))
		return CHIT_ZOOM;
	if (win_pt_in_rect(x, y, st->rc_canvas))
		return CHIT_CANVAS;
	return CHIT_NONE;
}

static void crop_set_zoom_from_x(struct crop_state *st, float x)
{
	float w = st->rc_zoom.right - st->rc_zoom.left;
	float t = w > 1.0f ? (x - st->rc_zoom.left) / w : 0.0f;

	if (t < 0.0f)
		t = 0.0f;
	if (t > 1.0f)
		t = 1.0f;
	st->zoom = 1.0f + t * 3.0f;
	crop_clamp_pan(st);
	InvalidateRect(st->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK crop_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
				      LPARAM lp)
{
	struct crop_state *st =
		(struct crop_state *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	float sc;

	if (!st)
		return DefWindowProcW(hwnd, msg, wp, lp);
	sc = get_dpi_scale(hwnd);

	switch (msg) {
	case WM_PAINT: {
		PAINTSTRUCT ps;

		BeginPaint(hwnd, &ps);
		crop_paint(st);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_MOUSEMOVE: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;

		if (st->dragging_img) {
			st->pan_x = st->drag_orig_px + (x - st->drag_start_x);
			st->pan_y = st->drag_orig_py + (y - st->drag_start_y);
			crop_clamp_pan(st);
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (st->dragging_zoom) {
			crop_set_zoom_from_x(st, x);
			return 0;
		}
		{
			enum crop_hit nh = crop_hit_test(st, x, y);

			if (nh != st->hover) {
				st->hover = nh;
				InvalidateRect(hwnd, NULL, FALSE);
			}
			SetCursor(LoadCursorW(
				NULL,
				nh == CHIT_CANVAS ? IDC_SIZEALL
						  : (nh != CHIT_NONE
							     ? IDC_HAND
							     : IDC_ARROW)));
		}
		return 0;
	}
	case WM_LBUTTONDOWN: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;
		enum crop_hit h = crop_hit_test(st, x, y);

		if (h == CHIT_CANVAS) {
			st->dragging_img = true;
			st->drag_start_x = x;
			st->drag_start_y = y;
			st->drag_orig_px = st->pan_x;
			st->drag_orig_py = st->pan_y;
			SetCapture(hwnd);
		} else if (h == CHIT_ZOOM) {
			st->dragging_zoom = true;
			SetCapture(hwnd);
			crop_set_zoom_from_x(st, x);
		} else if (h == CHIT_RESET) {
			st->zoom = 1.0f;
			st->pan_x = 0.0f;
			st->pan_y = 0.0f;
			InvalidateRect(hwnd, NULL, FALSE);
		} else if (h == CHIT_CANCEL) {
			st->done = true;
			DestroyWindow(hwnd);
		} else if (h == CHIT_APPLY) {
			st->accepted = true;
			st->done = true;
			DestroyWindow(hwnd);
		}
		return 0;
	}
	case WM_LBUTTONUP:
		if (st->dragging_img || st->dragging_zoom) {
			st->dragging_img = false;
			st->dragging_zoom = false;
			ReleaseCapture();
		}
		return 0;
	case WM_CAPTURECHANGED:
		st->dragging_img = false;
		st->dragging_zoom = false;
		return 0;
	case WM_MOUSEWHEEL: {
		int delta = GET_WHEEL_DELTA_WPARAM(wp);
		float step = (float)delta / 120.0f * 0.15f;

		st->zoom += step;
		if (st->zoom < 1.0f)
			st->zoom = 1.0f;
		if (st->zoom > 4.0f)
			st->zoom = 4.0f;
		crop_clamp_pan(st);
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	}
	case WM_KEYDOWN:
		if (wp == VK_ESCAPE) {
			st->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		if (wp == VK_RETURN) {
			st->accepted = true;
			st->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		break;
	case WM_CLOSE:
		st->done = true;
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		if (st->bmp) {
			ID2D1Bitmap_Release(st->bmp);
			st->bmp = NULL;
		}
		release_d2d_pair(&st->rt, &st->br);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool win_open_crop_dialog(HWND owner, struct win_gfx *gfx,
			  const struct win_settings *cfg,
			  const wchar_t *dlg_title, const wchar_t *img_path,
			  float target_aspect, bool circle_guide,
			  float *out_cx, float *out_cy,
			  float *out_cw, float *out_ch)
{
	static bool registered;
	HINSTANCE inst = GetModuleHandleW(NULL);
	struct crop_state st = { 0 };
	bool dark = cfg->mode == WIN_THEME_DARK;
	float sc = get_dpi_scale(owner);
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	RECT wr = { 0, 0, (LONG)(560 * sc), (LONG)(520 * sc) };
	const wchar_t *title = (dlg_title && *dlg_title)
			       ? dlg_title : L"调整图片位置与裁剪";
	int px, py;
	MSG msg;
	BOOL gm;

	if (!img_path || !*img_path || !out_cx || !out_cy || !out_cw || !out_ch)
		return false;
	if (!win_decode_wallpaper(img_path, 1024, &st.img))
		return false;

	if (!registered) {
		WNDCLASSW wc = { 0 };

		wc.lpfnWndProc = crop_wnd_proc;
		wc.hInstance = inst;
		wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.lpszClassName = L"LumigtkCropDlg";
		RegisterClassW(&wc);
		registered = true;
	}

	st.gfx = gfx;
	st.aspect = target_aspect > 0.1f ? target_aspect : 1.0f;
	st.circle_guide = circle_guide;
	st.zoom = 1.0f;
	win_swprintf(st.heading, 96, L"%ls", title);
	win_palette_compute(cfg, &st.pal);

	AdjustWindowRectExForDpi(&wr, style, FALSE, WS_EX_DLGMODALFRAME,
				 GetDpiForWindow(owner));
	calc_centered_pos(owner, wr.right - wr.left, wr.bottom - wr.top,
			  &px, &py);
	st.hwnd = CreateWindowExW(
		WS_EX_DLGMODALFRAME, L"LumigtkCropDlg", title, style,
		px, py, wr.right - wr.left, wr.bottom - wr.top,
		owner, NULL, inst, NULL);
	if (!st.hwnd) {
		win_image_free(&st.img);
		return false;
	}
	SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, (LONG_PTR)&st);
	apply_dwm_chrome(st.hwnd, dark);
	crop_compute_layout(&st, 560.0f, 520.0f);

	EnableWindow(owner, FALSE);
	ShowWindow(st.hwnd, SW_SHOW);
	UpdateWindow(st.hwnd);

	while (!st.done && (gm = GetMessageW(&msg, NULL, 0, 0)) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (!st.done && gm == 0) {
		if (IsWindow(st.hwnd))
			DestroyWindow(st.hwnd);
		PostQuitMessage((int)msg.wParam);
	}
	EnableWindow(owner, TRUE);
	SetForegroundWindow(owner);

	if (st.accepted)
		crop_extract_norm(&st, out_cx, out_cy, out_cw, out_ch);
	win_image_free(&st.img);
	return st.accepted;
}

/* ---------- Material Design 3 更新详情与自动更新弹窗 ---------- */

#define ID_UPD_NOTES_EDIT	301

enum upd_hit {
	UHIT_NONE = 0,
	UHIT_TOGGLE_NOTES,
	UHIT_WEB,
	UHIT_AUTO_UPD,
	UHIT_CLOSE,
};

struct upd_dlg_state {
	HWND				hwnd;
	HWND				notes_edit;
	struct win_gfx			*gfx;
	struct win_palette		pal;
	const struct win_update_check_res *info;
	ID2D1HwndRenderTarget		*rt;
	ID2D1SolidColorBrush		*br;
	HFONT				font;
	HBRUSH				edit_brush;
	COLORREF			edit_bg;
	COLORREF			edit_fg;
	bool				notes_expanded;
	bool				downloading;
	float				dl_frac;
	wchar_t				dl_status[192];
	wchar_t				ready_installer[WIN_PATH_CAP];
	bool				done;
	enum upd_hit			hover;
	D2D1_RECT_F			rc_toggle;
	D2D1_RECT_F			rc_notes_box;
	D2D1_RECT_F			rc_prog_bar;
	D2D1_RECT_F			rc_web;
	D2D1_RECT_F			rc_auto;
	D2D1_RECT_F			rc_close;
};

static wchar_t *notes_to_crlf(const wchar_t *src)
{
	size_t n = 0;
	const wchar_t *p;
	wchar_t *out;
	wchar_t *w;

	if (!src)
		return _wcsdup(L"");
	for (p = src; *p; ++p)
		n += (*p == L'\n') ? 2 : 1;
	out = malloc((n + 1) * sizeof(wchar_t));
	if (!out)
		return NULL;
	w = out;
	for (p = src; *p; ++p) {
		if (*p == L'\n')
			*w++ = L'\r';
		*w++ = *p;
	}
	*w = L'\0';
	return out;
}

static void upd_compute_layout(struct upd_dlg_state *st, float w, float h)
{
	float pad = 20.0f;
	float cw = w - pad * 2.0f;

	st->rc_toggle = win_d2d_rect(w - pad - 124.0f, 102.0f, 124.0f, 30.0f);
	st->rc_notes_box = win_d2d_rect(pad, 138.0f, cw,
					st->notes_expanded ? (h - 246.0f) : 0.0f);
	st->rc_prog_bar = win_d2d_rect(pad, h - 84.0f, cw, 10.0f);
	st->rc_close = win_d2d_rect(w - pad - 88.0f, h - 54.0f, 88.0f, 36.0f);
	st->rc_auto = win_d2d_rect(st->rc_close.left - 10.0f - 144.0f,
				   h - 54.0f, 144.0f, 36.0f);
	st->rc_web = win_d2d_rect(pad, h - 54.0f, 112.0f, 36.0f);
}

static void upd_sync_notes_widget(struct upd_dlg_state *st)
{
	float sc;
	RECT cr;
	float w, h;

	if (!st->notes_edit)
		return;
	sc = get_dpi_scale(st->hwnd);
	GetClientRect(st->hwnd, &cr);
	w = (float)cr.right / sc;
	h = (float)cr.bottom / sc;
	upd_compute_layout(st, w, h);
	if (st->notes_expanded &&
	    st->rc_notes_box.bottom > st->rc_notes_box.top + 20.0f) {
		MoveWindow(
			st->notes_edit,
			(int)((st->rc_notes_box.left + 8.0f) * sc),
			(int)((st->rc_notes_box.top + 8.0f) * sc),
			(int)((st->rc_notes_box.right - st->rc_notes_box.left -
			       16.0f) * sc),
			(int)((st->rc_notes_box.bottom - st->rc_notes_box.top -
			       16.0f) * sc),
			TRUE);
		ShowWindow(st->notes_edit, SW_SHOW);
	} else {
		ShowWindow(st->notes_edit, SW_HIDE);
	}
}

static void upd_paint(struct upd_dlg_state *st)
{
	RECT cr;
	float sc;
	D2D1_SIZE_F sz;
	wchar_t hdr[160];
	wchar_t sub[256];
	bool can_auto;

	if (!ensure_d2d_pair(st->hwnd, st->gfx->d2d, &st->rt, &st->br))
		return;
	GetClientRect(st->hwnd, &cr);
	sc = get_dpi_scale(st->hwnd);
	sz.width = (float)cr.right / sc;
	sz.height = (float)cr.bottom / sc;
	upd_compute_layout(st, sz.width, sz.height);
	can_auto = st->info->ok && st->info->has_update &&
		   st->info->asset_url[0] != L'\0' &&
		   st->info->asset_sha256[0] != L'\0';

	ID2D1HwndRenderTarget_BeginDraw(st->rt);
	ID2D1HwndRenderTarget_Clear(st->rt, &st->pal.surface_high);

	if (st->info->has_update)
		win_swprintf(hdr, 160, L"发现新版本 %ls",
			     st->info->release_title[0]
				     ? st->info->release_title
				     : st->info->latest_ver);
	else
		win_swprintf(hdr, 160, L"版本检测 · %ls",
			     st->info->current_ver);
	win_draw_text(st->rt, st->br, st->gfx->fmt_headline, hdr,
		      win_d2d_rect(20.0f, 16.0f, sz.width - 40.0f, 30.0f),
		      st->pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);

	if (st->info->has_update) {
		if (st->info->ok && st->info->asset_size > 0)
			win_swprintf(
				sub, 256,
				L"当前 %ls  →  线上 %ls · 安装包 %.2f MB · SHA-256 自动核验",
				st->info->current_ver, st->info->latest_ver,
				(double)st->info->asset_size /
					(1024.0 * 1024.0));
		else
			win_swprintf(sub, 256, L"%ls", st->info->summary);
		win_draw_text(st->rt, st->br, st->gfx->fmt_small, sub,
			      win_d2d_rect(20.0f, 52.0f, sz.width - 40.0f,
					   22.0f),
			      st->pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_LEADING);

		win_draw_text(st->rt, st->br, st->gfx->fmt_small,
			      st->info->summary,
			      win_d2d_rect(20.0f, 76.0f, sz.width - 40.0f,
					   20.0f),
			      st->pal.primary, DWRITE_TEXT_ALIGNMENT_LEADING);

		win_draw_text(st->rt, st->br, st->gfx->fmt_label,
			      L"本次更新内容说明",
			      win_d2d_rect(20.0f, 106.0f, 200.0f, 24.0f),
			      st->pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_LEADING);

		win_draw_pill_fill(st->rt, st->br, st->rc_toggle,
				   st->hover == UHIT_TOGGLE_NOTES
					   ? st->pal.state_hover
					   : st->pal.surface_highest);
		win_draw_text(st->rt, st->br, st->gfx->fmt_small,
			      st->notes_expanded ? L"收起更新说明 ▲"
						 : L"展开更新说明 ▼",
			      st->rc_toggle, st->pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_CENTER);

		if (st->notes_expanded) {
			win_draw_round_fill(st->rt, st->br, st->rc_notes_box,
					    12.0f, st->pal.surface_lowest);
			win_draw_round_stroke(st->rt, st->br, st->rc_notes_box,
					      12.0f, 1.0f,
					      st->pal.outline_variant);
		}
	} else {
		win_draw_text(st->rt, st->br, st->gfx->fmt_regular,
			      st->info->summary,
			      win_d2d_rect(20.0f, 56.0f, sz.width - 40.0f,
					   44.0f),
			      st->pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
	}

	/* 自动下载进度与状态提示 */
	if (st->dl_status[0]) {
		win_draw_text(
			st->rt, st->br, st->gfx->fmt_small, st->dl_status,
			win_d2d_rect(20.0f, st->rc_prog_bar.top - 22.0f,
				     sz.width - 40.0f, 20.0f),
			st->pal.on_surface_variant,
			DWRITE_TEXT_ALIGNMENT_LEADING);
	}
	if (st->downloading || st->dl_frac > 0.0f) {
		D2D1_RECT_F fill = st->rc_prog_bar;
		float f = st->dl_frac;

		if (f < 0.0f)
			f = 0.0f;
		if (f > 1.0f)
			f = 1.0f;
		fill.right = fill.left +
			     (st->rc_prog_bar.right - st->rc_prog_bar.left) * f;
		win_draw_pill_fill(st->rt, st->br, st->rc_prog_bar,
				   st->pal.surface_highest);
		if (fill.right > fill.left + 4.0f)
			win_draw_pill_fill(st->rt, st->br, fill,
					   st->pal.primary);
	}

	/* 底部按钮 */
	win_draw_pill_fill(st->rt, st->br, st->rc_web,
			   st->hover == UHIT_WEB ? st->pal.state_hover
						 : st->pal.surface_highest);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"官方下载页",
		      st->rc_web, st->pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	if (can_auto) {
		win_draw_pill_fill(st->rt, st->br, st->rc_auto,
				   st->downloading ? st->pal.error
						   : st->pal.primary);
		if (st->hover == UHIT_AUTO_UPD)
			win_draw_pill_fill(st->rt, st->br, st->rc_auto,
					   st->pal.state_primary_hover);
		win_draw_text(st->rt, st->br, st->gfx->fmt_label,
			      st->downloading ? L"取消下载" : L"立即自动更新",
			      st->rc_auto, st->pal.on_primary,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}

	win_draw_pill_fill(st->rt, st->br, st->rc_close,
			   st->hover == UHIT_CLOSE ? st->pal.state_hover
						   : st->pal.surface_highest);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"关闭",
		      st->rc_close, st->pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	if (ID2D1HwndRenderTarget_EndDraw(st->rt, NULL, NULL) ==
	    D2DERR_RECREATE_TARGET)
		release_d2d_pair(&st->rt, &st->br);
}

static enum upd_hit upd_hit_test(const struct upd_dlg_state *st, float x,
				 float y)
{
	bool can_auto = st->info->ok && st->info->has_update &&
			st->info->asset_url[0] != L'\0' &&
			st->info->asset_sha256[0] != L'\0';

	if (st->info->has_update && win_pt_in_rect(x, y, st->rc_toggle))
		return UHIT_TOGGLE_NOTES;
	if (win_pt_in_rect(x, y, st->rc_close))
		return UHIT_CLOSE;
	if (can_auto && win_pt_in_rect(x, y, st->rc_auto))
		return UHIT_AUTO_UPD;
	if (win_pt_in_rect(x, y, st->rc_web))
		return UHIT_WEB;
	return UHIT_NONE;
}

static LRESULT CALLBACK upd_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
				     LPARAM lp)
{
	struct upd_dlg_state *st =
		(struct upd_dlg_state *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	float sc;

	if (!st)
		return DefWindowProcW(hwnd, msg, wp, lp);
	sc = get_dpi_scale(hwnd);

	switch (msg) {
	case WM_PAINT: {
		PAINTSTRUCT ps;

		BeginPaint(hwnd, &ps);
		upd_paint(st);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_CTLCOLORSTATIC:
	case WM_CTLCOLOREDIT: {
		HDC hdc = (HDC)wp;

		SetTextColor(hdc, st->edit_fg);
		SetBkColor(hdc, st->edit_bg);
		return (LRESULT)st->edit_brush;
	}
	case WM_MOUSEMOVE: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;
		enum upd_hit nh = upd_hit_test(st, x, y);

		if (nh != st->hover) {
			st->hover = nh;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		SetCursor(LoadCursorW(NULL, nh != UHIT_NONE ? IDC_HAND
							    : IDC_ARROW));
		return 0;
	}
	case WM_LBUTTONDOWN: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;
		enum upd_hit h = upd_hit_test(st, x, y);

		if (h == UHIT_TOGGLE_NOTES) {
			st->notes_expanded = !st->notes_expanded;
			upd_sync_notes_widget(st);
			InvalidateRect(hwnd, NULL, FALSE);
		} else if (h == UHIT_WEB) {
			if (wcsncmp(st->info->download_url,
				    L"https://lumigtk.mikutrive.us.ci/",
				    32) == 0) {
				ShellExecuteW(hwnd, L"open",
					      st->info->download_url, NULL,
					      NULL, SW_SHOWNORMAL);
			}
		} else if (h == UHIT_AUTO_UPD) {
			if (st->downloading) {
				win_update_cancel_download();
				win_swprintf(st->dl_status, 192,
					     L"正在取消下载…");
			} else if (win_update_download_async(
					   hwnd, st->info->asset_url,
					   st->info->asset_name,
					   st->info->asset_sha256,
					   st->info->asset_size)) {
				st->downloading = true;
				st->dl_frac = 0.02f;
				win_swprintf(st->dl_status, 192,
					     L"正在连接官方服务器下载安装包…");
			} else {
				win_swprintf(st->dl_status, 192,
					     L"无法启动自动更新下载任务");
			}
			InvalidateRect(hwnd, NULL, FALSE);
		} else if (h == UHIT_CLOSE) {
			if (st->downloading)
				win_update_cancel_download();
			st->done = true;
			DestroyWindow(hwnd);
		}
		return 0;
	}
	case WM_APP_UPDATE_DL_PROGRESS: {
		struct win_update_dl_prog *ev =
			(struct win_update_dl_prog *)lp;

		if (ev) {
			if (ev->total > 0) {
				st->dl_frac = (float)((double)ev->downloaded /
						      (double)ev->total);
				if (st->dl_frac > 1.0f)
					st->dl_frac = 1.0f;
			}
			if (ev->status[0])
				win_swprintf(st->dl_status, 192, L"%ls",
					     ev->status);
			free(ev);
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_APP_UPDATE_DL_DONE: {
		struct win_update_dl_done *ev =
			(struct win_update_dl_done *)lp;

		st->downloading = false;
		if (ev) {
			win_swprintf(st->dl_status, 192, L"%ls", ev->message);
			if (ev->ok) {
				st->dl_frac = 1.0f;
				win_swprintf(st->ready_installer, WIN_PATH_CAP,
					     L"%ls", ev->installer_path);
				st->done = true;
				free(ev);
				DestroyWindow(hwnd);
				return 0;
			} else if (ev->cancelled) {
				st->dl_frac = 0.0f;
			}
			free(ev);
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_CLOSE:
		if (st->downloading)
			win_update_cancel_download();
		st->done = true;
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		release_d2d_pair(&st->rt, &st->br);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void win_open_update_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const struct win_update_check_res *info,
			    wchar_t *out_installer_path, size_t path_cap)
{
	static bool registered;
	HINSTANCE inst = GetModuleHandleW(NULL);
	struct upd_dlg_state st = { 0 };
	bool dark = cfg->mode == WIN_THEME_DARK;
	HWND modal_owner = (swin && swin->hwnd && IsWindow(swin->hwnd))
			   ? swin->hwnd : owner;
	bool prev_swin_modal = (swin && modal_owner == swin->hwnd)
			       ? swin->in_modal : false;
	float sc = get_dpi_scale(modal_owner);
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
	int dlg_w = (info && info->has_update) ? 560 : 460;
	int dlg_h = (info && info->has_update) ? 500 : 186;
	RECT wr = { 0, 0, (LONG)(dlg_w * sc), (LONG)(dlg_h * sc) };
	wchar_t *crlf_notes = NULL;
	int px, py;
	MSG msg;
	BOOL gm;

	if (out_installer_path && path_cap > 0)
		out_installer_path[0] = L'\0';
	if (!info)
		return;
	if (!registered) {
		WNDCLASSW wc = { 0 };

		wc.lpfnWndProc = upd_wnd_proc;
		wc.hInstance = inst;
		wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.lpszClassName = L"LumigtkUpdateDlg";
		RegisterClassW(&wc);
		registered = true;
	}

	st.gfx = gfx;
	st.info = info;
	st.notes_expanded = info->has_update;
	win_palette_compute(cfg, &st.pal);
	st.edit_bg = d2d_to_colorref(st.pal.surface_lowest);
	st.edit_fg = d2d_to_colorref(st.pal.on_surface);
	st.edit_brush = CreateSolidBrush(st.edit_bg);
	st.font = CreateFontW(-(int)(13 * sc), 0, 0, 0, FW_NORMAL, FALSE,
			      FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
			      CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
			      DEFAULT_PITCH, L"Segoe UI Variable");

	AdjustWindowRectExForDpi(&wr, style, FALSE, WS_EX_DLGMODALFRAME,
				 GetDpiForWindow(modal_owner));
	calc_centered_pos(modal_owner, wr.right - wr.left, wr.bottom - wr.top,
			  &px, &py);
	st.hwnd = CreateWindowExW(
		WS_EX_DLGMODALFRAME, L"LumigtkUpdateDlg",
		info->has_update ? L"发现 LumiGTK 新版本" : L"检查更新",
		style, px, py, wr.right - wr.left, wr.bottom - wr.top,
		modal_owner, NULL, inst, NULL);
	if (!st.hwnd)
		goto out_res;

	SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, (LONG_PTR)&st);
	apply_dwm_chrome(st.hwnd, dark);

	if (info->has_update) {
		crlf_notes = notes_to_crlf(info->release_notes);
		st.notes_edit = CreateWindowExW(
			0, L"EDIT", crlf_notes ? crlf_notes : L"",
			WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_LEFT |
			ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
			(int)(28 * sc), (int)(146 * sc), (int)(504 * sc),
			(int)(238 * sc), st.hwnd, (HMENU)ID_UPD_NOTES_EDIT,
			inst, NULL);
		SendMessageW(st.notes_edit, WM_SETFONT, (WPARAM)st.font, TRUE);
		upd_sync_notes_widget(&st);
	}

	if (swin && modal_owner == swin->hwnd)
		swin->in_modal = true;
	EnableWindow(modal_owner, FALSE);
	if (owner && owner != modal_owner)
		EnableWindow(owner, FALSE);
	ShowWindow(st.hwnd, SW_SHOW);
	UpdateWindow(st.hwnd);

	while (!st.done && (gm = GetMessageW(&msg, NULL, 0, 0)) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (!st.done && gm == 0) {
		if (IsWindow(st.hwnd))
			DestroyWindow(st.hwnd);
		PostQuitMessage((int)msg.wParam);
	}
	if (owner && owner != modal_owner && IsWindow(owner))
		EnableWindow(owner, TRUE);
	if (IsWindow(modal_owner)) {
		EnableWindow(modal_owner, TRUE);
		SetForegroundWindow(modal_owner);
	}
	if (swin && modal_owner == swin->hwnd)
		swin->in_modal = prev_swin_modal;
	if (out_installer_path && path_cap > 0 && st.ready_installer[0])
		win_swprintf(out_installer_path, path_cap, L"%ls",
			     st.ready_installer);

out_res:
	free(crlf_notes);
	if (st.font)
		DeleteObject(st.font);
	if (st.edit_brush)
		DeleteObject(st.edit_brush);
}

/* ---------- 应用内多行 LRC 歌词编辑器模态弹窗 ---------- */

#define ID_LRCED_EDIT	4101
#define ID_LRCED_OK	4102
#define ID_LRCED_CANCEL	4103

struct lrc_ed_state {
	HWND	hwnd;
	HWND	edit;
	HFONT	font;
	bool	done;
	bool	accepted;
	wchar_t	*result;
};

static LRESULT CALLBACK lrc_ed_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	struct lrc_ed_state *st =
		(struct lrc_ed_state *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

	if (!st)
		return DefWindowProcW(hwnd, msg, wp, lp);
	switch (msg) {
	case WM_COMMAND:
		if (LOWORD(wp) == ID_LRCED_OK) {
			int len = GetWindowTextLengthW(st->edit);

			if (len >= 0 && len < 2 * 1024 * 1024) {
				st->result = malloc((size_t)(len + 1) *
						    sizeof(wchar_t));
				if (st->result) {
					GetWindowTextW(st->edit, st->result,
						       len + 1);
					st->accepted = true;
				}
			}
			st->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		if (LOWORD(wp) == ID_LRCED_CANCEL) {
			st->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		break;
	case WM_CLOSE:
		st->done = true;
		DestroyWindow(hwnd);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool win_open_lyrics_editor(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const wchar_t *track_title,
			    const wchar_t *init_text, wchar_t **out_text)
{
	static bool reg;
	struct lrc_ed_state st;
	HINSTANCE inst = GetModuleHandleW(NULL);
	float sc = get_dpi_scale(owner);
	RECT wr = { 0, 0, (LONG)(560 * sc), (LONG)(460 * sc) };
	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
	int px, py;
	wchar_t title[256];
	wchar_t *crlf = NULL;
	MSG msg;
	BOOL gm;

	(void)gfx;
	if (!out_text)
		return false;
	*out_text = NULL;
	memset(&st, 0, sizeof(st));
	if (!reg) {
		WNDCLASSW wc = { 0 };

		wc.lpfnWndProc = lrc_ed_proc;
		wc.hInstance = inst;
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
		wc.lpszClassName = L"LumigtkLyricsEditorDlg";
		RegisterClassW(&wc);
		reg = true;
	}
	win_swprintf(title, 256, L"编辑歌词 · %ls",
		     (track_title && *track_title) ? track_title : L"当前曲目");
	AdjustWindowRectExForDpi(&wr, style, FALSE, WS_EX_DLGMODALFRAME,
				 GetDpiForWindow(owner));
	calc_centered_pos(owner, wr.right - wr.left, wr.bottom - wr.top,
			  &px, &py);
	st.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME,
				  L"LumigtkLyricsEditorDlg", title, style,
				  px, py, wr.right - wr.left,
				  wr.bottom - wr.top, owner, NULL, inst, NULL);
	if (!st.hwnd)
		return false;
	SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, (LONG_PTR)&st);
	apply_dwm_chrome(st.hwnd, cfg && cfg->mode == WIN_THEME_DARK);
	st.font = CreateFontW(-(int)(14 * sc), 0, 0, 0, FW_NORMAL, FALSE,
			      FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
			      CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
			      DEFAULT_PITCH, L"Consolas");
	crlf = notes_to_crlf(init_text ? init_text
				       : L"[00:00.00] 在此编辑 LRC / 逐字 ELRC 歌词");
	st.edit = CreateWindowExW(
		WS_EX_CLIENTEDGE, L"EDIT", crlf ? crlf : L"",
		WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_LEFT |
		ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN,
		(int)(16 * sc), (int)(16 * sc), (int)(528 * sc),
		(int)(380 * sc), st.hwnd, (HMENU)ID_LRCED_EDIT, inst, NULL);
	SendMessageW(st.edit, WM_SETFONT, (WPARAM)st.font, TRUE);
	SendMessageW(st.edit, EM_SETLIMITTEXT, (WPARAM)(2 * 1024 * 1024), 0);
	{
		HWND b_ok = CreateWindowExW(
			0, L"BUTTON", L"保存歌词",
			WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
			(int)(436 * sc), (int)(408 * sc), (int)(108 * sc),
			(int)(34 * sc), st.hwnd, (HMENU)ID_LRCED_OK, inst,
			NULL);
		HWND b_ca = CreateWindowExW(
			0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE,
			(int)(324 * sc), (int)(408 * sc), (int)(100 * sc),
			(int)(34 * sc), st.hwnd, (HMENU)ID_LRCED_CANCEL, inst,
			NULL);

		SendMessageW(b_ok, WM_SETFONT, (WPARAM)st.font, TRUE);
		SendMessageW(b_ca, WM_SETFONT, (WPARAM)st.font, TRUE);
	}
	free(crlf);
	EnableWindow(owner, FALSE);
	ShowWindow(st.hwnd, SW_SHOW);
	UpdateWindow(st.hwnd);
	SetFocus(st.edit);
	while (!st.done && (gm = GetMessageW(&msg, NULL, 0, 0)) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (!st.done && gm == 0) {
		if (IsWindow(st.hwnd))
			DestroyWindow(st.hwnd);
		PostQuitMessage((int)msg.wParam);
	}
	EnableWindow(owner, TRUE);
	SetForegroundWindow(owner);
	if (st.font)
		DeleteObject(st.font);
	if (st.accepted && st.result) {
		*out_text = st.result;
		return true;
	}
	free(st.result);
	return false;
}
