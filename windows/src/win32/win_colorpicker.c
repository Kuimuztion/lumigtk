/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Material Design 3 自定义 HSV 主题色盘对话框（对齐 Android ColorPickerDialog）：
 * - 2D 饱和度/明度色板（点击与拖拽）
 * - 360° 彩虹色相光谱滑条（点击与拖拽）
 * - 实时色球预览 + #RRGGBB HEX 输入 + 实时 OKLCH 主色应用按钮
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_colorpicker.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE	20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE	33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND			2
#endif

#define ID_HEX_EDIT		201
#define SV_BMP_W		160
#define SV_BMP_H		120

enum cp_hit {
	CPHIT_NONE = 0,
	CPHIT_SV,
	CPHIT_HUE,
	CPHIT_OK,
	CPHIT_CANCEL,
};

struct cp_state {
	HWND			hwnd;
	HWND			hex_edit;
	struct win_gfx		*gfx;
	struct win_settings	cfg_copy;
	struct win_palette	pal;
	ID2D1HwndRenderTarget	*rt;
	ID2D1SolidColorBrush	*br;
	ID2D1Bitmap		*sv_bmp;
	float			sv_bmp_hue;
	HFONT			font;
	HBRUSH			edit_brush;
	COLORREF		fg_col;
	COLORREF		edit_col;

	float			hue;
	float			sat;
	float			val;
	bool			syncing_hex;
	enum cp_hit		hover;
	enum cp_hit		drag;
	bool			tracking_leave;
	bool			accepted;
	bool			done;
	int			*out_rgb;

	D2D1_RECT_F		rc_sv;
	D2D1_RECT_F		rc_hue;
	D2D1_RECT_F		rc_preview;
	D2D1_RECT_F		rc_hex_box;
	D2D1_RECT_F		rc_cancel;
	D2D1_RECT_F		rc_ok;
};

static WNDPROC orig_hex_proc;

void win_rgb_to_hsv(const int rgb[3], float *out_h, float *out_s, float *out_v)
{
	float r = (float)rgb[0] / 255.0f;
	float g = (float)rgb[1] / 255.0f;
	float b = (float)rgb[2] / 255.0f;
	float hi = fmaxf(r, fmaxf(g, b));
	float lo = fminf(r, fminf(g, b));
	float d = hi - lo;
	float h = 0.0f;

	if (d >= 1e-5f) {
		if (hi == r)
			h = fmodf((g - b) / d, 6.0f) * 60.0f;
		else if (hi == g)
			h = ((b - r) / d + 2.0f) * 60.0f;
		else
			h = ((r - g) / d + 4.0f) * 60.0f;
		if (h < 0.0f)
			h += 360.0f;
	}
	if (out_h)
		*out_h = h;
	if (out_s)
		*out_s = hi > 1e-5f ? d / hi : 0.0f;
	if (out_v)
		*out_v = hi;
}

void win_hsv_to_rgb(float h, float s, float v, int out_rgb[3])
{
	float hue = fmodf(fmodf(h, 360.0f) + 360.0f, 360.0f);
	float c = v * s;
	float x = c * (1.0f - fabsf(fmodf(hue / 60.0f, 2.0f) - 1.0f));
	float m = v - c;
	float r1 = 0.0f;
	float g1 = 0.0f;
	float b1 = 0.0f;
	int r, g, b;

	if (hue < 60.0f) {
		r1 = c; g1 = x; b1 = 0.0f;
	} else if (hue < 120.0f) {
		r1 = x; g1 = c; b1 = 0.0f;
	} else if (hue < 180.0f) {
		r1 = 0.0f; g1 = c; b1 = x;
	} else if (hue < 240.0f) {
		r1 = 0.0f; g1 = x; b1 = c;
	} else if (hue < 300.0f) {
		r1 = x; g1 = 0.0f; b1 = c;
	} else {
		r1 = c; g1 = 0.0f; b1 = x;
	}
	r = (int)((r1 + m) * 255.0f + 0.5f);
	g = (int)((g1 + m) * 255.0f + 0.5f);
	b = (int)((b1 + m) * 255.0f + 0.5f);
	out_rgb[0] = r < 0 ? 0 : (r > 255 ? 255 : r);
	out_rgb[1] = g < 0 ? 0 : (g > 255 ? 255 : g);
	out_rgb[2] = b < 0 ? 0 : (b > 255 ? 255 : b);
}

bool win_parse_hex_color(const wchar_t *raw, int out_rgb[3])
{
	const wchar_t *p;
	unsigned int val = 0;
	int i;

	if (!raw || !out_rgb)
		return false;
	p = raw;
	while (*p == L' ' || *p == L'\t')
		++p;
	if (*p == L'#')
		++p;
	for (i = 0; i < 6; ++i) {
		wchar_t c = p[i];
		unsigned int d;

		if (c >= L'0' && c <= L'9')
			d = (unsigned int)(c - L'0');
		else if (c >= L'a' && c <= L'f')
			d = (unsigned int)(c - L'a' + 10);
		else if (c >= L'A' && c <= L'F')
			d = (unsigned int)(c - L'A' + 10);
		else
			return false;
		val = (val << 4) | d;
	}
	p += 6;
	while (*p == L' ' || *p == L'\t')
		++p;
	if (*p != L'\0')
		return false;
	out_rgb[0] = (int)((val >> 16) & 0xFF);
	out_rgb[1] = (int)((val >> 8) & 0xFF);
	out_rgb[2] = (int)(val & 0xFF);
	return true;
}

static float cp_dpi_scale(HWND hwnd)
{
	UINT dpi = GetDpiForWindow(hwnd);

	return dpi > 0 ? (float)dpi / 96.0f : 1.0f;
}

static COLORREF cp_d2d_to_colorref(D2D1_COLOR_F c)
{
	int r = (int)(c.r * 255.0f + 0.5f);
	int g = (int)(c.g * 255.0f + 0.5f);
	int b = (int)(c.b * 255.0f + 0.5f);

	r = r < 0 ? 0 : (r > 255 ? 255 : r);
	g = g < 0 ? 0 : (g > 255 ? 255 : g);
	b = b < 0 ? 0 : (b > 255 ? 255 : b);
	return RGB(r, g, b);
}

static void cp_discard_rt(struct cp_state *st)
{
	if (st->sv_bmp) {
		ID2D1Bitmap_Release(st->sv_bmp);
		st->sv_bmp = NULL;
	}
	if (st->br) {
		ID2D1SolidColorBrush_Release(st->br);
		st->br = NULL;
	}
	if (st->rt) {
		ID2D1HwndRenderTarget_Release(st->rt);
		st->rt = NULL;
	}
	st->sv_bmp_hue = -1.0f;
}

static bool cp_ensure_rt(struct cp_state *st)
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
		cp_discard_rt(st);
		return false;
	}
	return true;
}

/* 按当前色相生成 2D 饱和度/明度位图（BGRA 预乘，仅在色相变化时刷新） */
static void cp_update_sv_bitmap(struct cp_state *st)
{
	uint8_t *pixels;
	D2D1_SIZE_U sz = { SV_BMP_W, SV_BMP_H };
	D2D1_BITMAP_PROPERTIES bp = { 0 };
	int x, y;

	if (st->sv_bmp && fabsf(st->sv_bmp_hue - st->hue) < 0.05f)
		return;
	pixels = malloc((size_t)SV_BMP_W * SV_BMP_H * 4);
	if (!pixels)
		return;
	for (y = 0; y < SV_BMP_H; ++y) {
		float v = 1.0f - (float)y / (float)(SV_BMP_H - 1);
		uint8_t *row = pixels + y * SV_BMP_W * 4;

		for (x = 0; x < SV_BMP_W; ++x) {
			float s = (float)x / (float)(SV_BMP_W - 1);
			int rgb[3];

			win_hsv_to_rgb(st->hue, s, v, rgb);
			row[x * 4 + 0] = (uint8_t)rgb[2];
			row[x * 4 + 1] = (uint8_t)rgb[1];
			row[x * 4 + 2] = (uint8_t)rgb[0];
			row[x * 4 + 3] = 255;
		}
	}
	if (st->sv_bmp) {
		ID2D1Bitmap_CopyFromMemory(st->sv_bmp, NULL, pixels,
					   SV_BMP_W * 4);
	} else {
		bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
		bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
		bp.dpiX = 96.0f;
		bp.dpiY = 96.0f;
		ID2D1HwndRenderTarget_CreateBitmap(st->rt, sz, pixels,
						   SV_BMP_W * 4, &bp,
						   &st->sv_bmp);
	}
	free(pixels);
	st->sv_bmp_hue = st->hue;
}

static void cp_sync_hex_text(struct cp_state *st)
{
	int rgb[3];
	wchar_t hex[16];

	win_hsv_to_rgb(st->hue, st->sat, st->val, rgb);
	win_swprintf(hex, 16, L"#%02X%02X%02X", rgb[0], rgb[1], rgb[2]);
	st->syncing_hex = true;
	SetWindowTextW(st->hex_edit, hex);
	st->syncing_hex = false;
}

static void cp_draw_hue_bar(struct cp_state *st)
{
	static const D2D1_GRADIENT_STOP stops[7] = {
		{ 0.000f, { 1.0f, 0.0f, 0.0f, 1.0f } },
		{ 0.167f, { 1.0f, 1.0f, 0.0f, 1.0f } },
		{ 0.333f, { 0.0f, 1.0f, 0.0f, 1.0f } },
		{ 0.500f, { 0.0f, 1.0f, 1.0f, 1.0f } },
		{ 0.667f, { 0.0f, 0.0f, 1.0f, 1.0f } },
		{ 0.833f, { 1.0f, 0.0f, 1.0f, 1.0f } },
		{ 1.000f, { 1.0f, 0.0f, 0.0f, 1.0f } },
	};
	ID2D1RenderTarget *base_rt = (ID2D1RenderTarget *)st->rt;
	ID2D1GradientStopCollection *gsc = NULL;
	ID2D1LinearGradientBrush *lgb = NULL;
	D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lgp = {
		{ st->rc_hue.left, st->rc_hue.top },
		{ st->rc_hue.right, st->rc_hue.top },
	};
	float r = (st->rc_hue.bottom - st->rc_hue.top) * 0.5f;
	D2D1_ROUNDED_RECT rr = { st->rc_hue, r, r };
	float cx;
	float cy = (st->rc_hue.top + st->rc_hue.bottom) * 0.5f;
	D2D1_COLOR_F black_ring = { 0.0f, 0.0f, 0.0f, 0.45f };
	D2D1_COLOR_F white_ring = { 1.0f, 1.0f, 1.0f, 1.0f };

	if (SUCCEEDED(base_rt->lpVtbl->CreateGradientStopCollection(
			base_rt, stops, 7, D2D1_GAMMA_2_2,
			D2D1_EXTEND_MODE_CLAMP, &gsc)) && gsc) {
		if (SUCCEEDED(ID2D1HwndRenderTarget_CreateLinearGradientBrush(
				st->rt, &lgp, NULL, gsc, &lgb)) && lgb) {
			ID2D1HwndRenderTarget_FillRoundedRectangle(
				st->rt, &rr, (ID2D1Brush *)lgb);
			ID2D1LinearGradientBrush_Release(lgb);
		}
		ID2D1GradientStopCollection_Release(gsc);
	}
	cx = st->rc_hue.left + (st->hue / 360.0f) *
	     (st->rc_hue.right - st->rc_hue.left);
	if (cx < st->rc_hue.left + 9.0f)
		cx = st->rc_hue.left + 9.0f;
	if (cx > st->rc_hue.right - 9.0f)
		cx = st->rc_hue.right - 9.0f;
	win_draw_circle_stroke(st->rt, st->br,
			       win_d2d_rect(cx - 10.0f, cy - 10.0f,
					    20.0f, 20.0f),
			       2.8f, black_ring);
	win_draw_circle_stroke(st->rt, st->br,
			       win_d2d_rect(cx - 8.5f, cy - 8.5f,
					    17.0f, 17.0f),
			       2.4f, white_ring);
}

static void cp_paint(struct cp_state *st)
{
	RECT cr;
	float sc = cp_dpi_scale(st->hwnd);
	float w, h;
	int picked[3];
	struct win_settings prev_cfg;
	struct win_palette prev_pal;
	D2D1_COLOR_F picked_col;
	D2D1_COLOR_F black_ring = { 0.0f, 0.0f, 0.0f, 0.45f };
	D2D1_COLOR_F white_ring = { 1.0f, 1.0f, 1.0f, 1.0f };
	float sx, sy;
	HRESULT hr;

	if (!cp_ensure_rt(st))
		return;
	GetClientRect(st->hwnd, &cr);
	w = (float)cr.right / sc;
	h = (float)cr.bottom / sc;

	st->rc_sv = win_d2d_rect(22.0f, 52.0f, w - 44.0f, 176.0f);
	st->rc_hue = win_d2d_rect(22.0f, 242.0f, w - 44.0f, 26.0f);
	st->rc_preview = win_d2d_rect(22.0f, 282.0f, 42.0f, 42.0f);
	st->rc_hex_box = win_d2d_rect(76.0f, 282.0f, w - 98.0f, 42.0f);
	st->rc_ok = win_d2d_rect(w - 22.0f - 102.0f, h - 20.0f - 36.0f,
				 102.0f, 36.0f);
	st->rc_cancel = win_d2d_rect(st->rc_ok.left - 10.0f - 76.0f,
				     h - 20.0f - 36.0f, 76.0f, 36.0f);

	win_hsv_to_rgb(st->hue, st->sat, st->val, picked);
	picked_col.r = (float)picked[0] / 255.0f;
	picked_col.g = (float)picked[1] / 255.0f;
	picked_col.b = (float)picked[2] / 255.0f;
	picked_col.a = 1.0f;

	prev_cfg = st->cfg_copy;
	prev_cfg.colors[0][0] = picked[0];
	prev_cfg.colors[0][1] = picked[1];
	prev_cfg.colors[0][2] = picked[2];
	win_palette_compute(&prev_cfg, &prev_pal);

	cp_update_sv_bitmap(st);

	ID2D1HwndRenderTarget_BeginDraw(st->rt);
	ID2D1HwndRenderTarget_Clear(st->rt, &st->pal.surface_high);

	win_draw_text(st->rt, st->br, st->gfx->fmt_title, L"自定义主题色盘",
		      win_d2d_rect(22.0f, 16.0f, w - 44.0f, 26.0f),
		      st->pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);

	/* 2D SV 色板 */
	if (st->sv_bmp) {
		ID2D1HwndRenderTarget_DrawBitmap(
			st->rt, st->sv_bmp, &st->rc_sv, 1.0f,
			D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, NULL);
	}
	win_draw_round_stroke(st->rt, st->br, st->rc_sv, 2.0f, 1.0f,
			      st->pal.outline_variant);
	sx = st->rc_sv.left + st->sat * (st->rc_sv.right - st->rc_sv.left);
	sy = st->rc_sv.top + (1.0f - st->val) *
	     (st->rc_sv.bottom - st->rc_sv.top);
	win_draw_circle_stroke(st->rt, st->br,
			       win_d2d_rect(sx - 10.0f, sy - 10.0f,
					    20.0f, 20.0f),
			       2.8f, black_ring);
	win_draw_circle_stroke(st->rt, st->br,
			       win_d2d_rect(sx - 8.5f, sy - 8.5f,
					    17.0f, 17.0f),
			       2.4f, white_ring);

	/* 360° 彩虹色相滑条 */
	cp_draw_hue_bar(st);

	/* 预览圆球 + HEX 容器 */
	win_draw_circle_fill(st->rt, st->br, st->rc_preview, picked_col);
	win_draw_circle_stroke(st->rt, st->br, st->rc_preview, 2.2f,
			       prev_pal.primary);
	win_draw_round_fill(st->rt, st->br, st->rc_hex_box, 12.0f,
			    st->pal.surface_lowest);
	win_draw_round_stroke(st->rt, st->br, st->rc_hex_box, 12.0f, 1.6f,
			      prev_pal.primary);

	/* 取消 / 应用配色（实时 OKLCH 主色预览） */
	if (st->hover == CPHIT_CANCEL)
		win_draw_pill_fill(st->rt, st->br, st->rc_cancel,
				   st->pal.state_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"取消",
		      st->rc_cancel, st->pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	win_draw_pill_fill(st->rt, st->br, st->rc_ok, prev_pal.primary);
	if (st->hover == CPHIT_OK)
		win_draw_pill_fill(st->rt, st->br, st->rc_ok,
				   prev_pal.state_primary_hover);
	win_draw_text(st->rt, st->br, st->gfx->fmt_label, L"应用配色",
		      st->rc_ok, prev_pal.on_primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	hr = ID2D1HwndRenderTarget_EndDraw(st->rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		cp_discard_rt(st);
}

static void cp_apply_sv_pos(struct cp_state *st, float x, float y)
{
	float w = st->rc_sv.right - st->rc_sv.left;
	float h = st->rc_sv.bottom - st->rc_sv.top;
	float s = w > 0.0f ? (x - st->rc_sv.left) / w : 0.0f;
	float v = h > 0.0f ? 1.0f - (y - st->rc_sv.top) / h : 0.0f;

	st->sat = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
	st->val = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
	cp_sync_hex_text(st);
	InvalidateRect(st->hwnd, NULL, FALSE);
}

static void cp_apply_hue_pos(struct cp_state *st, float x)
{
	float w = st->rc_hue.right - st->rc_hue.left;
	float f = w > 0.0f ? (x - st->rc_hue.left) / w : 0.0f;

	if (f < 0.0f)
		f = 0.0f;
	if (f > 1.0f)
		f = 1.0f;
	st->hue = f * 360.0f;
	cp_sync_hex_text(st);
	InvalidateRect(st->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK cp_hex_edit_proc(HWND hwnd, UINT msg, WPARAM wp,
					 LPARAM lp)
{
	if (msg == WM_KEYDOWN) {
		if (wp == VK_RETURN) {
			SendMessageW(GetParent(hwnd), WM_USER + 2, 1, 0);
			return 0;
		}
		if (wp == VK_ESCAPE) {
			SendMessageW(GetParent(hwnd), WM_USER + 2, 0, 0);
			return 0;
		}
	}
	return CallWindowProcW(orig_hex_proc, hwnd, msg, wp, lp);
}

static LRESULT CALLBACK cp_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	struct cp_state *st =
		(struct cp_state *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	float sc;

	if (!st)
		return DefWindowProcW(hwnd, msg, wp, lp);
	sc = cp_dpi_scale(hwnd);

	switch (msg) {
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT: {
		PAINTSTRUCT ps;

		BeginPaint(hwnd, &ps);
		cp_paint(st);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_CTLCOLOREDIT:
		SetTextColor((HDC)wp, st->fg_col);
		SetBkColor((HDC)wp, st->edit_col);
		return (LRESULT)st->edit_brush;
	case WM_COMMAND:
		if (LOWORD(wp) == ID_HEX_EDIT && HIWORD(wp) == EN_CHANGE &&
		    !st->syncing_hex) {
			wchar_t buf[32] = { 0 };
			int rgb[3];

			GetWindowTextW(st->hex_edit, buf, 32);
			if (win_parse_hex_color(buf, rgb)) {
				win_rgb_to_hsv(rgb, &st->hue, &st->sat,
					       &st->val);
				InvalidateRect(hwnd, NULL, FALSE);
			}
		}
		return 0;
	case WM_MOUSEMOVE: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;
		enum cp_hit nh = CPHIT_NONE;

		if (!st->tracking_leave) {
			TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE,
						hwnd, 0 };

			TrackMouseEvent(&tme);
			st->tracking_leave = true;
		}
		if (st->drag == CPHIT_SV) {
			cp_apply_sv_pos(st, x, y);
			return 0;
		}
		if (st->drag == CPHIT_HUE) {
			cp_apply_hue_pos(st, x);
			return 0;
		}
		if (win_pt_in_rect(x, y, st->rc_ok))
			nh = CPHIT_OK;
		else if (win_pt_in_rect(x, y, st->rc_cancel))
			nh = CPHIT_CANCEL;
		if (nh != st->hover) {
			st->hover = nh;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_MOUSELEAVE:
		st->tracking_leave = false;
		if (st->hover != CPHIT_NONE) {
			st->hover = CPHIT_NONE;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_CAPTURECHANGED:
		st->drag = CPHIT_NONE;
		return 0;
	case WM_KEYDOWN:
		if (wp == VK_ESCAPE) {
			SendMessageW(hwnd, WM_USER + 2, 0, 0);
			return 0;
		}
		if (wp == VK_RETURN) {
			SendMessageW(hwnd, WM_USER + 2, 1, 0);
			return 0;
		}
		return 0;
	case WM_LBUTTONDOWN: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;

		if (win_pt_in_rect(x, y, st->rc_sv)) {
			st->drag = CPHIT_SV;
			SetCapture(hwnd);
			cp_apply_sv_pos(st, x, y);
			return 0;
		}
		if (win_pt_in_rect(x, y, st->rc_hue)) {
			st->drag = CPHIT_HUE;
			SetCapture(hwnd);
			cp_apply_hue_pos(st, x);
			return 0;
		}
		return 0;
	}
	case WM_LBUTTONUP: {
		float x = (float)GET_X_LPARAM(lp) / sc;
		float y = (float)GET_Y_LPARAM(lp) / sc;

		if (st->drag != CPHIT_NONE) {
			st->drag = CPHIT_NONE;
			ReleaseCapture();
			return 0;
		}
		if (win_pt_in_rect(x, y, st->rc_ok))
			SendMessageW(hwnd, WM_USER + 2, 1, 0);
		else if (win_pt_in_rect(x, y, st->rc_cancel))
			SendMessageW(hwnd, WM_USER + 2, 0, 0);
		return 0;
	}
	case WM_USER + 2:
		if (wp == 1 && st->out_rgb) {
			win_hsv_to_rgb(st->hue, st->sat, st->val, st->out_rgb);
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
		cp_discard_rt(st);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool win_open_color_picker_dialog(HWND owner, struct win_gfx *gfx,
				  const struct win_settings *cfg,
				  int out_rgb[3])
{
	static bool registered;
	HINSTANCE inst = GetModuleHandleW(NULL);
	struct cp_state st = { 0 };
	bool dark;
	float sc;
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	RECT wr;
	RECT orc;
	MONITORINFO mi = { 0 };
	HMONITOR mon;
	int px, py, pw, ph;
	BOOL dval;
	DWORD corner = DWMWCP_ROUND;
	MSG msg;
	BOOL gm;

	if (!owner || !gfx || !cfg || !out_rgb)
		return false;
	mi.cbSize = sizeof(mi);
	dark = cfg->mode == WIN_THEME_DARK;
	sc = cp_dpi_scale(owner);
	dval = dark ? TRUE : FALSE;
	wr.left = 0;
	wr.top = 0;
	wr.right = (LONG)(420 * sc);
	wr.bottom = (LONG)(394 * sc);

	if (!registered) {
		WNDCLASSW wc = { 0 };

		wc.lpfnWndProc = cp_wnd_proc;
		wc.hInstance = inst;
		wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.lpszClassName = L"LumigtkColorPickerDlg";
		RegisterClassW(&wc);
		registered = true;
	}

	st.gfx = gfx;
	st.cfg_copy = *cfg;
	st.out_rgb = out_rgb;
	st.sv_bmp_hue = -1.0f;
	win_rgb_to_hsv(cfg->colors[0], &st.hue, &st.sat, &st.val);
	win_palette_compute(cfg, &st.pal);
	st.edit_col = cp_d2d_to_colorref(st.pal.surface_lowest);
	st.fg_col = cp_d2d_to_colorref(st.pal.on_surface);
	st.edit_brush = CreateSolidBrush(st.edit_col);
	st.font = CreateFontW(-(int)(15 * sc), 0, 0, 0, FW_NORMAL, FALSE,
			      FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
			      CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
			      FIXED_PITCH, L"Cascadia Mono");

	AdjustWindowRectExForDpi(&wr, style, FALSE, WS_EX_DLGMODALFRAME,
				 GetDpiForWindow(owner));
	GetWindowRect(owner, &orc);
	pw = wr.right - wr.left;
	ph = wr.bottom - wr.top;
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
	st.hwnd = CreateWindowExW(
		WS_EX_DLGMODALFRAME, L"LumigtkColorPickerDlg", L"自定义主题色盘",
		style, px, py, pw, ph, owner, NULL, inst, NULL);
	if (!st.hwnd)
		goto out_res;

	SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, (LONG_PTR)&st);
	DwmSetWindowAttribute(st.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dval,
			      sizeof(dval));
	DwmSetWindowAttribute(st.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner,
			      sizeof(corner));

	st.hex_edit = CreateWindowExW(
		0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
		(int)(88 * sc), (int)(292 * sc), (int)(298 * sc),
		(int)(22 * sc), st.hwnd, (HMENU)ID_HEX_EDIT, inst, NULL);
	SendMessageW(st.hex_edit, WM_SETFONT, (WPARAM)st.font, TRUE);
	orig_hex_proc = (WNDPROC)SetWindowLongPtrW(
		st.hex_edit, GWLP_WNDPROC, (LONG_PTR)cp_hex_edit_proc);
	cp_sync_hex_text(&st);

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

out_res:
	DeleteObject(st.font);
	DeleteObject(st.edit_brush);
	return st.accepted;
}
