/* SPDX-License-Identifier: GPL-3.0-only */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <initguid.h>
#include <d2d1.h>
#include <dwrite.h>
#include <math.h>
#include <string.h>
#include <wchar.h>

#include "win_draw.h"

#define PI_F	3.14159265f

static IDWriteTextFormat *create_fmt(IDWriteFactory *dw, const wchar_t *family,
				     float size, DWRITE_FONT_WEIGHT weight)
{
	IDWriteTextFormat *fmt = NULL;
	IDWriteInlineObject *trim_sign = NULL;
	DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
	HRESULT hr;

	hr = IDWriteFactory_CreateTextFormat(dw, family, NULL, weight,
					     DWRITE_FONT_STYLE_NORMAL,
					     DWRITE_FONT_STRETCH_NORMAL, size,
					     L"zh-CN", &fmt);
	if (FAILED(hr) || !fmt)
		return NULL;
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

bool win_gfx_init(struct win_gfx *g)
{
	D2D1_STROKE_STYLE_PROPERTIES sp = { 0 };
	HRESULT hr;

	memset(g, 0, sizeof(*g));
	hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
			       &IID_ID2D1Factory, NULL, (void **)&g->d2d);
	if (FAILED(hr) || !g->d2d)
		return false;

	sp.startCap = D2D1_CAP_STYLE_ROUND;
	sp.endCap = D2D1_CAP_STYLE_ROUND;
	sp.dashCap = D2D1_CAP_STYLE_ROUND;
	sp.lineJoin = D2D1_LINE_JOIN_ROUND;
	sp.miterLimit = 10.0f;
	sp.dashStyle = D2D1_DASH_STYLE_SOLID;
	ID2D1Factory_CreateStrokeStyle(g->d2d, &sp, NULL, 0, &g->stroke_round);

	hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
				 &IID_IDWriteFactory, (IUnknown **)&g->dw);
	if (FAILED(hr) || !g->dw) {
		win_gfx_shutdown(g);
		return false;
	}

	/* Segoe UI Variable 提供 M3 拉丁字形并自动回退雅黑 */
	g->fmt_headline = create_fmt(g->dw, L"Segoe UI Variable", 23.0f,
				     DWRITE_FONT_WEIGHT_BOLD);
	g->fmt_title = create_fmt(g->dw, L"Segoe UI Variable", 16.0f,
				  DWRITE_FONT_WEIGHT_SEMI_BOLD);
	g->fmt_header = create_fmt(g->dw, L"Segoe UI Variable", 14.5f,
				   DWRITE_FONT_WEIGHT_SEMI_BOLD);
	g->fmt_regular = create_fmt(g->dw, L"Segoe UI Variable", 14.0f,
				    DWRITE_FONT_WEIGHT_NORMAL);
	g->fmt_label = create_fmt(g->dw, L"Segoe UI Variable", 13.0f,
				  DWRITE_FONT_WEIGHT_SEMI_BOLD);
	g->fmt_small = create_fmt(g->dw, L"Segoe UI Variable", 12.0f,
				  DWRITE_FONT_WEIGHT_NORMAL);
	g->fmt_mono = create_fmt(g->dw, L"Cascadia Mono", 12.5f,
				 DWRITE_FONT_WEIGHT_NORMAL);
	g->fmt_lyric_active = create_fmt(g->dw, L"Segoe UI Variable", 18.0f,
					 DWRITE_FONT_WEIGHT_SEMI_BOLD);
	g->fmt_lyric_dim = create_fmt(g->dw, L"Segoe UI Variable", 14.5f,
				      DWRITE_FONT_WEIGHT_NORMAL);
	if (!g->fmt_headline || !g->fmt_title || !g->fmt_header ||
	    !g->fmt_regular || !g->fmt_label || !g->fmt_small ||
	    !g->fmt_mono || !g->fmt_lyric_active || !g->fmt_lyric_dim) {
		win_gfx_shutdown(g);
		return false;
	}
	return true;
}

void win_gfx_shutdown(struct win_gfx *g)
{
	if (!g)
		return;
	if (g->fmt_lyric_dim)
		IDWriteTextFormat_Release(g->fmt_lyric_dim);
	if (g->fmt_lyric_active)
		IDWriteTextFormat_Release(g->fmt_lyric_active);
	if (g->fmt_mono)
		IDWriteTextFormat_Release(g->fmt_mono);
	if (g->fmt_small)
		IDWriteTextFormat_Release(g->fmt_small);
	if (g->fmt_label)
		IDWriteTextFormat_Release(g->fmt_label);
	if (g->fmt_regular)
		IDWriteTextFormat_Release(g->fmt_regular);
	if (g->fmt_header)
		IDWriteTextFormat_Release(g->fmt_header);
	if (g->fmt_title)
		IDWriteTextFormat_Release(g->fmt_title);
	if (g->fmt_headline)
		IDWriteTextFormat_Release(g->fmt_headline);
	if (g->stroke_round)
		ID2D1StrokeStyle_Release(g->stroke_round);
	if (g->dw)
		IDWriteFactory_Release(g->dw);
	if (g->d2d)
		ID2D1Factory_Release(g->d2d);
	memset(g, 0, sizeof(*g));
}

D2D1_RECT_F win_d2d_rect(float x, float y, float w, float h)
{
	D2D1_RECT_F r = { x, y, x + w, y + h };

	return r;
}

D2D1_RECT_F win_rect_scale(D2D1_RECT_F rc, float scale)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float hw = (rc.right - rc.left) * 0.5f * scale;
	float hh = (rc.bottom - rc.top) * 0.5f * scale;
	D2D1_RECT_F out = { cx - hw, cy - hh, cx + hw, cy + hh };

	return out;
}

bool win_pt_in_rect(float x, float y, D2D1_RECT_F r)
{
	return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

bool win_pt_in_circle(float x, float y, D2D1_RECT_F r)
{
	float cx = (r.left + r.right) * 0.5f;
	float cy = (r.top + r.bottom) * 0.5f;
	float rad = (r.right - r.left) < (r.bottom - r.top)
		    ? (r.right - r.left) * 0.5f
		    : (r.bottom - r.top) * 0.5f;
	float dx = x - cx;
	float dy = y - cy;

	return dx * dx + dy * dy <= rad * rad;
}

void win_draw_round_fill(ID2D1HwndRenderTarget *rt,
			 ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			 float radius, D2D1_COLOR_F color)
{
	D2D1_ROUNDED_RECT rr = { rc, radius, radius };

	ID2D1SolidColorBrush_SetColor(br, &color);
	ID2D1HwndRenderTarget_FillRoundedRectangle(rt, &rr, (ID2D1Brush *)br);
}

void win_draw_round_stroke(ID2D1HwndRenderTarget *rt,
			   ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			   float radius, float width, D2D1_COLOR_F color)
{
	D2D1_ROUNDED_RECT rr = { rc, radius, radius };

	ID2D1SolidColorBrush_SetColor(br, &color);
	ID2D1HwndRenderTarget_DrawRoundedRectangle(rt, &rr, (ID2D1Brush *)br,
						   width, NULL);
}

void win_draw_pill_fill(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			D2D1_RECT_F rc, D2D1_COLOR_F color)
{
	float r = (rc.bottom - rc.top) * 0.5f;

	win_draw_round_fill(rt, br, rc, r, color);
}

void win_draw_pill_stroke(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			  D2D1_RECT_F rc, float width, D2D1_COLOR_F color)
{
	float r = (rc.bottom - rc.top) * 0.5f;

	win_draw_round_stroke(rt, br, rc, r, width, color);
}

void win_draw_circle_fill(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			  D2D1_RECT_F rc, D2D1_COLOR_F color)
{
	float w = rc.right - rc.left;
	float h = rc.bottom - rc.top;
	float rad = (w < h ? w : h) * 0.5f;
	D2D1_ELLIPSE el = {
		{ (rc.left + rc.right) * 0.5f, (rc.top + rc.bottom) * 0.5f },
		rad, rad,
	};

	ID2D1SolidColorBrush_SetColor(br, &color);
	ID2D1HwndRenderTarget_FillEllipse(rt, &el, (ID2D1Brush *)br);
}

void win_draw_circle_stroke(ID2D1HwndRenderTarget *rt,
			    ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			    float width, D2D1_COLOR_F color)
{
	float w = rc.right - rc.left;
	float h = rc.bottom - rc.top;
	float rad = (w < h ? w : h) * 0.5f;
	D2D1_ELLIPSE el = {
		{ (rc.left + rc.right) * 0.5f, (rc.top + rc.bottom) * 0.5f },
		rad, rad,
	};

	ID2D1SolidColorBrush_SetColor(br, &color);
	ID2D1HwndRenderTarget_DrawEllipse(rt, &el, (ID2D1Brush *)br, width,
					  NULL);
}

void win_draw_soft_shadow(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			  D2D1_RECT_F rc, float radius, bool dark)
{
	static const float spread[3] = { 8.0f, 4.0f, 1.5f };
	static const float dy[3] = { 5.0f, 3.0f, 1.0f };
	float base_a = dark ? 0.16f : 0.08f;
	int i;

	for (i = 0; i < 3; ++i) {
		D2D1_RECT_F sr = {
			rc.left - spread[i], rc.top - spread[i] * 0.4f + dy[i],
			rc.right + spread[i], rc.bottom + spread[i] + dy[i],
		};
		D2D1_COLOR_F sc = { 0.0f, 0.0f, 0.0f,
				    base_a * (0.55f + 0.25f * (float)i) };

		win_draw_round_fill(rt, br, sr, radius + spread[i] * 0.5f, sc);
	}
}

static D2D1_LAYER_PARAMETERS make_mask_layer_params(D2D1_RECT_F bounds,
						    ID2D1Geometry *mask)
{
	D2D1_LAYER_PARAMETERS lp;

	lp.contentBounds = bounds;
	lp.geometricMask = mask;
	lp.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
	lp.maskTransform._11 = 1.0f;
	lp.maskTransform._12 = 0.0f;
	lp.maskTransform._21 = 0.0f;
	lp.maskTransform._22 = 1.0f;
	lp.maskTransform._31 = 0.0f;
	lp.maskTransform._32 = 0.0f;
	lp.opacity = 1.0f;
	lp.opacityBrush = NULL;
	lp.layerOptions = D2D1_LAYER_OPTIONS_NONE;
	return lp;
}

void win_draw_clipped_ripple(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			     ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			     float radius, float ox, float oy,
			     float progress, D2D1_COLOR_F color)
{
	D2D1_ROUNDED_RECT rr = { rc, radius, radius };
	ID2D1RoundedRectangleGeometry *geo = NULL;
	ID2D1Layer *layer = NULL;
	D2D1_LAYER_PARAMETERS lp;
	D2D1_ELLIPSE wave;
	float w = rc.right - rc.left;
	float h = rc.bottom - rc.top;
	D2D1_SIZE_F lsz = { w > 1.0f ? w : 1.0f, h > 1.0f ? h : 1.0f };
	float max_r;

	if (progress <= 0.0f || progress >= 1.0f)
		return;
	if (FAILED(ID2D1Factory_CreateRoundedRectangleGeometry(d2d, &rr, &geo))
	    || !geo)
		return;
	if (FAILED(ID2D1HwndRenderTarget_CreateLayer(rt, &lsz, &layer)) ||
	    !layer) {
		ID2D1RoundedRectangleGeometry_Release(geo);
		return;
	}

	max_r = sqrtf(w * w + h * h) * 0.85f;
	wave.point.x = ox;
	wave.point.y = oy;
	wave.radiusX = max_r * progress;
	wave.radiusY = wave.radiusX;
	color.a *= (1.0f - progress);

	lp = make_mask_layer_params(rc, (ID2D1Geometry *)geo);
	ID2D1HwndRenderTarget_PushLayer(rt, &lp, layer);
	ID2D1SolidColorBrush_SetColor(br, &color);
	ID2D1HwndRenderTarget_FillEllipse(rt, &wave, (ID2D1Brush *)br);
	ID2D1HwndRenderTarget_PopLayer(rt);

	ID2D1Layer_Release(layer);
	ID2D1RoundedRectangleGeometry_Release(geo);
}

void win_draw_text(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
		   IDWriteTextFormat *fmt, const wchar_t *text,
		   D2D1_RECT_F rc, D2D1_COLOR_F color,
		   DWRITE_TEXT_ALIGNMENT align)
{
	if (!text || !*text)
		return;
	IDWriteTextFormat_SetTextAlignment(fmt, align);
	ID2D1SolidColorBrush_SetColor(br, &color);
	ID2D1HwndRenderTarget_DrawText(rt, text, (UINT32)wcslen(text), fmt,
				       &rc, (ID2D1Brush *)br,
				       D2D1_DRAW_TEXT_OPTIONS_CLIP,
				       DWRITE_MEASURING_MODE_NATURAL);
}

void win_draw_text_over_wp(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			   IDWriteTextFormat *fmt, const wchar_t *text,
			   D2D1_RECT_F rc, D2D1_COLOR_F color,
			   DWRITE_TEXT_ALIGNMENT align,
			   bool with_shadow, bool dark_mode)
{
	UINT32 len;

	if (!text || !*text)
		return;
	len = (UINT32)wcslen(text);
	IDWriteTextFormat_SetTextAlignment(fmt, align);
	if (with_shadow) {
		D2D1_RECT_F sh = {
			rc.left, rc.top + 1.2f,
			rc.right, rc.bottom + 1.2f,
		};
		D2D1_COLOR_F scol = dark_mode
			? (D2D1_COLOR_F){ 0.0f, 0.0f, 0.0f, 0.62f * color.a }
			: (D2D1_COLOR_F){ 1.0f, 1.0f, 1.0f, 0.72f * color.a };

		ID2D1SolidColorBrush_SetColor(br, &scol);
		ID2D1HwndRenderTarget_DrawText(rt, text, len, fmt, &sh,
					       (ID2D1Brush *)br,
					       D2D1_DRAW_TEXT_OPTIONS_CLIP,
					       DWRITE_MEASURING_MODE_NATURAL);
	}
	ID2D1SolidColorBrush_SetColor(br, &color);
	ID2D1HwndRenderTarget_DrawText(rt, text, len, fmt, &rc,
				       (ID2D1Brush *)br,
				       D2D1_DRAW_TEXT_OPTIONS_CLIP,
				       DWRITE_MEASURING_MODE_NATURAL);
}

void win_draw_cover_bitmap(ID2D1HwndRenderTarget *rt, ID2D1Bitmap *bmp,
			   uint32_t bw, uint32_t bh, float dw, float dh)
{
	float b_aspect;
	float d_aspect;
	D2D1_RECT_F src;
	D2D1_RECT_F dst = { 0.0f, 0.0f, dw, dh };

	if (!bmp || bw == 0 || bh == 0 || dw <= 0.0f || dh <= 0.0f)
		return;
	b_aspect = (float)bw / (float)bh;
	d_aspect = dw / dh;
	if (b_aspect > d_aspect) {
		float sw = (float)bh * d_aspect;
		float sx = ((float)bw - sw) * 0.5f;

		src.left = sx;
		src.top = 0.0f;
		src.right = sx + sw;
		src.bottom = (float)bh;
	} else {
		float sh = (float)bw / d_aspect;
		float sy = ((float)bh - sh) * 0.5f;

		src.left = 0.0f;
		src.top = sy;
		src.right = (float)bw;
		src.bottom = sy + sh;
	}
	ID2D1HwndRenderTarget_DrawBitmap(rt, bmp, &dst, 1.0f,
					 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
					 &src);
}

/* ---------- M3 Expressive 复合控件 ---------- */

static void draw_wave_segment(ID2D1HwndRenderTarget *rt,
			      const struct win_gfx *g,
			      ID2D1SolidColorBrush *br, float x0, float x1,
			      float cy, float phase, float amp,
			      D2D1_COLOR_F col)
{
	ID2D1PathGeometry *geo = NULL;
	ID2D1GeometrySink *sink = NULL;
	float span = x1 - x0;
	int steps;
	int i;

	if (span <= 1.0f)
		return;
	if (amp <= 0.08f) {
		D2D1_POINT_2F a = { x0, cy };
		D2D1_POINT_2F b = { x1, cy };

		ID2D1SolidColorBrush_SetColor(br, &col);
		ID2D1HwndRenderTarget_DrawLine(rt, a, b, (ID2D1Brush *)br,
					       3.4f, g->stroke_round);
		return;
	}
	if (FAILED(ID2D1Factory_CreatePathGeometry(g->d2d, &geo)) || !geo)
		return;
	steps = (int)(span / 4.5f);
	if (steps < 8)
		steps = 8;
	if (steps > 128)
		steps = 128;
	if (SUCCEEDED(ID2D1PathGeometry_Open(geo, &sink)) && sink) {
		for (i = 0; i <= steps; ++i) {
			float t = (float)i / (float)steps;
			float x = x0 + span * t;
			/* 两端渐隐波幅，避免与圆帽/滑块连接处突兀跳变 */
			float edge = sinf(t * PI_F);
			float env = edge < 0.35f ? edge / 0.35f : 1.0f;
			float y = cy + sinf(x * 0.24f - phase) * amp * env;
			D2D1_POINT_2F pt = { x, y };

			if (i == 0)
				ID2D1GeometrySink_BeginFigure(
					sink, pt, D2D1_FIGURE_BEGIN_HOLLOW);
			else
				ID2D1GeometrySink_AddLine(sink, pt);
		}
		ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_OPEN);
		ID2D1GeometrySink_Close(sink);
		ID2D1GeometrySink_Release(sink);
		ID2D1SolidColorBrush_SetColor(br, &col);
		ID2D1HwndRenderTarget_DrawGeometry(rt, (ID2D1Geometry *)geo,
						   (ID2D1Brush *)br, 3.4f,
						   g->stroke_round);
	}
	ID2D1PathGeometry_Release(geo);
}

void win_draw_wavy_scrubber(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			    ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			    double frac, float phase, float wave_amp,
			    bool active, const struct win_palette *pal)
{
	float cy = (rc.top + rc.bottom) * 0.5f;
	float x0 = rc.left + 4.0f;
	float x1 = rc.right - 4.0f;
	float tx;
	float gap = active ? 8.0f : 7.0f;
	float hw = active ? 5.0f : 4.0f;
	float hh = active ? 22.0f : 18.0f;
	D2D1_COLOR_F inactive_col = pal->outline_variant;
	D2D1_RECT_F handle;

	if (frac < 0.0)
		frac = 0.0;
	if (frac > 1.0)
		frac = 1.0;
	tx = x0 + (float)frac * (x1 - x0);
	inactive_col.a = 0.85f;

	/* 已播段：播放时呈流动正弦波，暂停时平滑拉直 */
	if (tx - gap > x0 + 2.0f)
		draw_wave_segment(rt, g, br, x0, tx - gap, cy, phase, wave_amp,
				  pal->primary);

	/* 未播段：直轨道 + M3 末端停止圆点 */
	if (tx + gap < x1 - 2.0f) {
		D2D1_POINT_2F a = { tx + gap, cy };
		D2D1_POINT_2F b = { x1, cy };
		D2D1_ELLIPSE stop = { { x1, cy }, 2.2f, 2.2f };

		ID2D1SolidColorBrush_SetColor(br, &inactive_col);
		ID2D1HwndRenderTarget_DrawLine(rt, a, b, (ID2D1Brush *)br,
					       4.0f, g->stroke_round);
		ID2D1SolidColorBrush_SetColor(br, &pal->primary);
		ID2D1HwndRenderTarget_FillEllipse(rt, &stop, (ID2D1Brush *)br);
	}

	/* M3 Expressive 竖向胶囊手柄 */
	handle = win_d2d_rect(tx - hw * 0.5f, cy - hh * 0.5f, hw, hh);
	win_draw_pill_fill(rt, br, handle, pal->primary);
}

void win_draw_m3_switch(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			bool on, bool hovered, const struct win_palette *pal)
{
	float h = rc.bottom - rc.top;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float r = on ? 11.0f : (hovered ? 8.5f : 7.5f);
	float cx = on ? rc.right - h * 0.5f : rc.left + h * 0.5f;
	D2D1_RECT_F trc = { cx - r, cy - r, cx + r, cy + r };

	if (on) {
		win_draw_pill_fill(rt, br, rc, pal->primary);
		if (hovered)
			win_draw_pill_fill(rt, br, rc,
					   pal->state_primary_hover);
		win_draw_circle_fill(rt, br, trc, pal->on_primary);
		win_draw_icon_check(rt, g, br, trc, pal->primary);
	} else {
		win_draw_pill_fill(rt, br, rc, pal->surface_highest);
		if (hovered)
			win_draw_pill_fill(rt, br, rc, pal->state_hover);
		win_draw_pill_stroke(rt, br, rc, 1.8f, pal->outline);
		win_draw_circle_fill(rt, br, trc, pal->outline);
	}
}

void win_draw_segmented_2(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  const wchar_t *left_lbl, const wchar_t *right_lbl,
			  int active_idx, int hover_idx,
			  const struct win_palette *pal)
{
	float rad = (rc.bottom - rc.top) * 0.5f;
	float mx = (rc.left + rc.right) * 0.5f;
	D2D1_RECT_F lrc = { rc.left, rc.top, mx, rc.bottom };
	D2D1_RECT_F rrc = { mx, rc.top, rc.right, rc.bottom };
	D2D1_ROUNDED_RECT rr = { rc, rad, rad };
	ID2D1RoundedRectangleGeometry *geo = NULL;
	ID2D1Layer *layer = NULL;
	D2D1_POINT_2F d0 = { mx, rc.top };
	D2D1_POINT_2F d1 = { mx, rc.bottom };

	/* 严格裁切在完整跑道轮廓内，彻底杜绝圆角溢色 */
	if (SUCCEEDED(ID2D1Factory_CreateRoundedRectangleGeometry(g->d2d, &rr,
								  &geo)) &&
	    geo && SUCCEEDED(ID2D1HwndRenderTarget_CreateLayer(rt, NULL,
							       &layer)) &&
	    layer) {
		D2D1_LAYER_PARAMETERS lp =
			make_mask_layer_params(rc, (ID2D1Geometry *)geo);
		D2D1_RECT_F active_rc = active_idx == 0 ? lrc : rrc;

		ID2D1HwndRenderTarget_PushLayer(rt, &lp, layer);
		ID2D1SolidColorBrush_SetColor(br, &pal->secondary_container);
		ID2D1HwndRenderTarget_FillRectangle(rt, &active_rc,
						    (ID2D1Brush *)br);
		if (hover_idx == 0 || hover_idx == 1) {
			D2D1_RECT_F hrc = hover_idx == 0 ? lrc : rrc;

			ID2D1SolidColorBrush_SetColor(br, &pal->state_hover);
			ID2D1HwndRenderTarget_FillRectangle(rt, &hrc,
							    (ID2D1Brush *)br);
		}
		ID2D1SolidColorBrush_SetColor(br, &pal->outline);
		ID2D1HwndRenderTarget_DrawLine(rt, d0, d1, (ID2D1Brush *)br,
					       1.0f, NULL);
		ID2D1HwndRenderTarget_PopLayer(rt);
	}
	if (layer)
		ID2D1Layer_Release(layer);
	if (geo)
		ID2D1RoundedRectangleGeometry_Release(geo);

	win_draw_pill_stroke(rt, br, rc, 1.2f, pal->outline);

	if (active_idx == 0) {
		D2D1_RECT_F chk = win_d2d_rect(lrc.left + 12.0f, lrc.top,
					       16.0f, lrc.bottom - lrc.top);
		D2D1_RECT_F txt = lrc;

		txt.left += 14.0f;
		win_draw_icon_check(rt, g, br, chk,
				    pal->on_secondary_container);
		win_draw_text(rt, br, g->fmt_label, left_lbl, txt,
			      pal->on_secondary_container,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
		win_draw_text(rt, br, g->fmt_label, right_lbl, rrc,
			      pal->on_surface, DWRITE_TEXT_ALIGNMENT_CENTER);
	} else {
		D2D1_RECT_F chk = win_d2d_rect(rrc.left + 12.0f, rrc.top,
					       16.0f, rrc.bottom - rrc.top);
		D2D1_RECT_F txt = rrc;

		txt.left += 14.0f;
		win_draw_text(rt, br, g->fmt_label, left_lbl, lrc,
			      pal->on_surface, DWRITE_TEXT_ALIGNMENT_CENTER);
		win_draw_icon_check(rt, g, br, chk,
				    pal->on_secondary_container);
		win_draw_text(rt, br, g->fmt_label, right_lbl, txt,
			      pal->on_secondary_container,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}
}

/* ---------- 矢量图标 ---------- */

static void fill_triangle(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			  ID2D1SolidColorBrush *br, D2D1_POINT_2F p0,
			  D2D1_POINT_2F p1, D2D1_POINT_2F p2,
			  D2D1_COLOR_F col)
{
	ID2D1PathGeometry *geo = NULL;
	ID2D1GeometrySink *sink = NULL;

	if (FAILED(ID2D1Factory_CreatePathGeometry(d2d, &geo)) || !geo)
		return;
	if (SUCCEEDED(ID2D1PathGeometry_Open(geo, &sink)) && sink) {
		ID2D1GeometrySink_BeginFigure(sink, p0,
					      D2D1_FIGURE_BEGIN_FILLED);
		ID2D1GeometrySink_AddLine(sink, p1);
		ID2D1GeometrySink_AddLine(sink, p2);
		ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
		ID2D1GeometrySink_Close(sink);
		ID2D1GeometrySink_Release(sink);
		ID2D1SolidColorBrush_SetColor(br, &col);
		ID2D1HwndRenderTarget_FillGeometry(rt, (ID2D1Geometry *)geo,
						   (ID2D1Brush *)br, NULL);
	}
	ID2D1PathGeometry_Release(geo);
}

void win_draw_icon_prev(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_RECT_F bar = { cx - 6.2f, cy - 5.8f, cx - 4.0f, cy + 5.8f };
	D2D1_POINT_2F p0 = { cx - 3.2f, cy };
	D2D1_POINT_2F p1 = { cx + 5.8f, cy - 5.8f };
	D2D1_POINT_2F p2 = { cx + 5.8f, cy + 5.8f };

	win_draw_round_fill(rt, br, bar, 1.0f, col);
	fill_triangle(rt, d2d, br, p0, p1, p2, col);
}

void win_draw_icon_next(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_RECT_F bar = { cx + 4.0f, cy - 5.8f, cx + 6.2f, cy + 5.8f };
	D2D1_POINT_2F p0 = { cx + 3.2f, cy };
	D2D1_POINT_2F p1 = { cx - 5.8f, cy - 5.8f };
	D2D1_POINT_2F p2 = { cx - 5.8f, cy + 5.8f };

	win_draw_round_fill(rt, br, bar, 1.0f, col);
	fill_triangle(rt, d2d, br, p0, p1, p2, col);
}

void win_draw_icon_play(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_POINT_2F p0 = { cx - 4.2f, cy - 7.0f };
	D2D1_POINT_2F p1 = { cx + 7.2f, cy };
	D2D1_POINT_2F p2 = { cx - 4.2f, cy + 7.0f };

	fill_triangle(rt, d2d, br, p0, p1, p2, col);
}

void win_draw_icon_pause(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			 D2D1_RECT_F rc, D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_RECT_F lbar = { cx - 5.2f, cy - 6.5f, cx - 1.7f, cy + 6.5f };
	D2D1_RECT_F rbar = { cx + 1.7f, cy - 6.5f, cx + 5.2f, cy + 6.5f };

	win_draw_round_fill(rt, br, lbar, 1.6f, col);
	win_draw_round_fill(rt, br, rbar, 1.6f, col);
}

void win_draw_icon_gear(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_ELLIPSE ring = { { cx, cy }, 4.2f, 4.2f };
	int i;

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawEllipse(rt, &ring, (ID2D1Brush *)br, 1.7f,
					  g->stroke_round);
	for (i = 0; i < 8; ++i) {
		float ang = (float)i * (PI_F / 4.0f);
		D2D1_POINT_2F a = { cx + cosf(ang) * 4.9f,
				    cy + sinf(ang) * 4.9f };
		D2D1_POINT_2F b = { cx + cosf(ang) * 7.0f,
				    cy + sinf(ang) * 7.0f };

		ID2D1HwndRenderTarget_DrawLine(rt, a, b, (ID2D1Brush *)br,
					       1.8f, g->stroke_round);
	}
}

void win_draw_icon_import(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_POINT_2F st = { cx, cy - 5.5f };
	D2D1_POINT_2F sb = { cx, cy + 2.0f };
	D2D1_POINT_2F al = { cx - 3.5f, cy - 1.3f };
	D2D1_POINT_2F ar = { cx + 3.5f, cy - 1.3f };
	D2D1_POINT_2F tl = { cx - 5.5f, cy + 5.2f };
	D2D1_POINT_2F tr = { cx + 5.5f, cy + 5.2f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawLine(rt, st, sb, (ID2D1Brush *)br, 1.7f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, al, sb, (ID2D1Brush *)br, 1.7f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, ar, sb, (ID2D1Brush *)br, 1.7f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, tl, tr, (ID2D1Brush *)br, 1.7f,
				       g->stroke_round);
}

void win_draw_icon_chevron(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			   ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			   D2D1_COLOR_F col, bool flipped)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float dir = flipped ? -1.0f : 1.0f;
	D2D1_POINT_2F a = { cx - 3.8f, cy - 1.8f * dir };
	D2D1_POINT_2F b = { cx, cy + 2.0f * dir };
	D2D1_POINT_2F c = { cx + 3.8f, cy - 1.8f * dir };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawLine(rt, a, b, (ID2D1Brush *)br, 1.6f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, b, c, (ID2D1Brush *)br, 1.6f,
				       g->stroke_round);
}

void win_draw_icon_check(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			 ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			 D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_POINT_2F a = { cx - 4.2f, cy + 0.2f };
	D2D1_POINT_2F b = { cx - 1.2f, cy + 3.4f };
	D2D1_POINT_2F c = { cx + 4.5f, cy - 3.2f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawLine(rt, a, b, (ID2D1Brush *)br, 1.8f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, b, c, (ID2D1Brush *)br, 1.8f,
				       g->stroke_round);
}

void win_draw_icon_note(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_ELLIPSE head = { { cx - 2.0f, cy + 3.6f }, 2.6f, 2.0f };
	D2D1_POINT_2F stem0 = { cx + 0.4f, cy + 3.4f };
	D2D1_POINT_2F stem1 = { cx + 0.4f, cy - 5.2f };
	D2D1_POINT_2F flag = { cx + 4.8f, cy - 3.6f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_FillEllipse(rt, &head, (ID2D1Brush *)br);
	ID2D1HwndRenderTarget_DrawLine(rt, stem0, stem1, (ID2D1Brush *)br,
				       1.7f, g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, stem1, flag, (ID2D1Brush *)br,
				       1.9f, g->stroke_round);
}

static void draw_loop_icon(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			   ID2D1SolidColorBrush *br, float cx, float cy,
			   bool single, D2D1_COLOR_F col)
{
	D2D1_RECT_F box = { cx - 5.5f, cy - 4.0f, cx + 5.5f, cy + 4.0f };
	D2D1_ROUNDED_RECT rr = { box, 3.0f, 3.0f };
	D2D1_POINT_2F a1 = { cx + 2.5f, cy - 6.2f };
	D2D1_POINT_2F a2 = { cx + 5.0f, cy - 4.0f };
	D2D1_POINT_2F a3 = { cx + 2.5f, cy - 1.8f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawRoundedRectangle(rt, &rr, (ID2D1Brush *)br,
						   1.5f, g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, a1, a2, (ID2D1Brush *)br, 1.5f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, a3, a2, (ID2D1Brush *)br, 1.5f,
				       g->stroke_round);
	if (single) {
		D2D1_ELLIPSE dot = { { cx, cy }, 1.6f, 1.6f };

		ID2D1HwndRenderTarget_FillEllipse(rt, &dot, (ID2D1Brush *)br);
	}
}

void win_draw_icon_mode(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc, int mode,
			D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;

	ID2D1SolidColorBrush_SetColor(br, &col);
	if (mode == 1 || mode == 2) {
		draw_loop_icon(rt, g, br, cx, cy, mode == 2, col);
		return;
	}
	if (mode == 3) {
		/* 随机播放：交叉双向箭头 */
		D2D1_POINT_2F p0 = { cx - 5.5f, cy - 4.0f };
		D2D1_POINT_2F p1 = { cx + 5.5f, cy + 4.0f };
		D2D1_POINT_2F p2 = { cx - 5.5f, cy + 4.0f };
		D2D1_POINT_2F p3 = { cx + 5.5f, cy - 4.0f };
		D2D1_POINT_2F h1 = { cx + 2.5f, cy - 4.0f };
		D2D1_POINT_2F h2 = { cx + 5.5f, cy - 1.2f };

		ID2D1HwndRenderTarget_DrawLine(rt, p0, p1, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		ID2D1HwndRenderTarget_DrawLine(rt, p2, p3, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		ID2D1HwndRenderTarget_DrawLine(rt, h1, p3, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		ID2D1HwndRenderTarget_DrawLine(rt, h2, p3, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		return;
	}
	/* 顺序播放：三条对齐列表线 + 右向小箭头 */
	{
		D2D1_POINT_2F l0 = { cx - 5.5f, cy - 4.0f };
		D2D1_POINT_2F r0 = { cx + 5.5f, cy - 4.0f };
		D2D1_POINT_2F l1 = { cx - 5.5f, cy };
		D2D1_POINT_2F r1 = { cx + 5.5f, cy };
		D2D1_POINT_2F l2 = { cx - 5.5f, cy + 4.0f };
		D2D1_POINT_2F r2 = { cx + 1.5f, cy + 4.0f };

		ID2D1HwndRenderTarget_DrawLine(rt, l0, r0, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		ID2D1HwndRenderTarget_DrawLine(rt, l1, r1, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		ID2D1HwndRenderTarget_DrawLine(rt, l2, r2, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
	}
}

void win_draw_icon_win_btn(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			   ID2D1SolidColorBrush *br, D2D1_RECT_F rc, int kind,
			   bool maximized, D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;

	ID2D1SolidColorBrush_SetColor(br, &col);
	if (kind == WIN_CAP_MIN) {
		D2D1_POINT_2F a = { cx - 4.5f, cy };
		D2D1_POINT_2F b = { cx + 4.5f, cy };

		ID2D1HwndRenderTarget_DrawLine(rt, a, b, (ID2D1Brush *)br,
					       1.4f, g->stroke_round);
		return;
	}
	if (kind == WIN_CAP_MAX) {
		if (!maximized) {
			D2D1_RECT_F r = { cx - 4.2f, cy - 4.2f,
					  cx + 4.2f, cy + 4.2f };
			D2D1_ROUNDED_RECT rr = { r, 1.5f, 1.5f };

			ID2D1HwndRenderTarget_DrawRoundedRectangle(
				rt, &rr, (ID2D1Brush *)br, 1.3f, NULL);
		} else {
			D2D1_RECT_F front = { cx - 4.2f, cy - 2.2f,
					      cx + 2.2f, cy + 4.2f };
			D2D1_POINT_2F t0 = { cx - 2.0f, cy - 4.2f };
			D2D1_POINT_2F t1 = { cx + 4.2f, cy - 4.2f };
			D2D1_POINT_2F t2 = { cx + 4.2f, cy + 2.0f };

			ID2D1HwndRenderTarget_DrawRectangle(rt, &front,
							    (ID2D1Brush *)br,
							    1.3f, NULL);
			ID2D1HwndRenderTarget_DrawLine(rt, t0, t1,
						       (ID2D1Brush *)br, 1.3f,
						       g->stroke_round);
			ID2D1HwndRenderTarget_DrawLine(rt, t1, t2,
						       (ID2D1Brush *)br, 1.3f,
						       g->stroke_round);
		}
		return;
	}
	if (kind == WIN_CAP_CLOSE) {
		D2D1_POINT_2F a = { cx - 4.2f, cy - 4.2f };
		D2D1_POINT_2F b = { cx + 4.2f, cy + 4.2f };
		D2D1_POINT_2F c = { cx + 4.2f, cy - 4.2f };
		D2D1_POINT_2F d = { cx - 4.2f, cy + 4.2f };

		ID2D1HwndRenderTarget_DrawLine(rt, a, b, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		ID2D1HwndRenderTarget_DrawLine(rt, c, d, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
	}
}

void win_draw_rainbow_ball(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			   ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			   bool active)
{
	static const D2D1_GRADIENT_STOP stops[6] = {
		{ 0.00f, { 1.00f, 0.29f, 0.29f, 1.0f } },
		{ 0.20f, { 1.00f, 0.76f, 0.03f, 1.0f } },
		{ 0.40f, { 0.30f, 0.69f, 0.31f, 1.0f } },
		{ 0.60f, { 0.00f, 0.74f, 0.83f, 1.0f } },
		{ 0.80f, { 0.25f, 0.32f, 0.71f, 1.0f } },
		{ 1.00f, { 0.88f, 0.25f, 0.98f, 1.0f } },
	};
	ID2D1RenderTarget *base_rt = (ID2D1RenderTarget *)rt;
	ID2D1GradientStopCollection *gsc = NULL;
	ID2D1LinearGradientBrush *lgb = NULL;
	D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lgp = {
		{ rc.left, rc.top },
		{ rc.right, rc.bottom },
	};
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float rx = (rc.right - rc.left) * 0.5f;
	float ry = (rc.bottom - rc.top) * 0.5f;
	D2D1_ELLIPSE el = { { cx, cy }, rx, ry };
	D2D1_COLOR_F white = { 1.0f, 1.0f, 1.0f, 1.0f };

	if (SUCCEEDED(base_rt->lpVtbl->CreateGradientStopCollection(
			base_rt, stops, 6, D2D1_GAMMA_2_2,
			D2D1_EXTEND_MODE_CLAMP, &gsc)) && gsc) {
		if (SUCCEEDED(ID2D1HwndRenderTarget_CreateLinearGradientBrush(
				rt, &lgp, NULL, gsc, &lgb)) && lgb) {
			ID2D1HwndRenderTarget_FillEllipse(rt, &el,
							  (ID2D1Brush *)lgb);
			ID2D1LinearGradientBrush_Release(lgb);
		}
		ID2D1GradientStopCollection_Release(gsc);
	}
	if (active) {
		win_draw_icon_check(rt, g, br, rc, white);
	} else {
		/* 绘制简洁 "+" 自定义色盘标记 */
		D2D1_POINT_2F h0 = { cx - 4.0f, cy };
		D2D1_POINT_2F h1 = { cx + 4.0f, cy };
		D2D1_POINT_2F v0 = { cx, cy - 4.0f };
		D2D1_POINT_2F v1 = { cx, cy + 4.0f };

		ID2D1SolidColorBrush_SetColor(br, &white);
		ID2D1HwndRenderTarget_DrawLine(rt, h0, h1, (ID2D1Brush *)br,
					       1.8f, g->stroke_round);
		ID2D1HwndRenderTarget_DrawLine(rt, v0, v1, (ID2D1Brush *)br,
					       1.8f, g->stroke_round);
	}
}

void win_draw_pill_chip(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			const wchar_t *label, bool selected, bool hovered,
			const struct win_palette *pal)
{
	D2D1_COLOR_F bg = selected ? pal->secondary_container
				   : pal->surface_highest;
	D2D1_COLOR_F fg = selected ? pal->on_secondary_container
				   : pal->on_surface_variant;
	D2D1_COLOR_F bdr = selected ? pal->primary : pal->outline_variant;

	if (!selected)
		bdr.a = 0.55f;
	win_draw_pill_fill(rt, br, rc, bg);
	if (hovered)
		win_draw_pill_fill(rt, br, rc, pal->state_hover);
	win_draw_pill_stroke(rt, br, rc, selected ? 1.3f : 1.0f, bdr);
	win_draw_text(rt, br, selected ? g->fmt_label : g->fmt_small, label,
		      rc, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void win_draw_icon_more(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			D2D1_RECT_F rc, D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float dy;

	ID2D1SolidColorBrush_SetColor(br, &col);
	for (dy = -4.5f; dy <= 4.6f; dy += 4.5f) {
		D2D1_ELLIPSE dot = { { cx, cy + dy }, 1.5f, 1.5f };

		ID2D1HwndRenderTarget_FillEllipse(rt, &dot, (ID2D1Brush *)br);
	}
}

void win_draw_circular_bitmap(ID2D1HwndRenderTarget *rt,
			      const struct win_gfx *g,
			      ID2D1SolidColorBrush *br, ID2D1Bitmap *bmp,
			      uint32_t bw, uint32_t bh, D2D1_RECT_F rc,
			      float spin_deg, const struct win_palette *pal)
{
	float w = rc.right - rc.left;
	float h = rc.bottom - rc.top;
	float rad = (w < h ? w : h) * 0.5f;
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_ELLIPSE el = { { cx, cy }, rad, rad };
	D2D1_COLOR_F rim = pal->outline_variant;

	if (!bmp || bw == 0 || bh == 0) {
		/* 无封面时绘制柔和的 Monet 圆形占位底 + 居中音符 */
		D2D1_RECT_F ic = win_d2d_rect(cx - rad * 0.45f,
					      cy - rad * 0.45f,
					      rad * 0.90f, rad * 0.90f);

		win_draw_circle_fill(rt, br, rc, pal->primary_container);
		if (rad > 48.0f) {
			/* 大尺寸封面时绘制精致的中心装饰光圈与大号音符 */
			D2D1_ELLIPSE inner = { { cx, cy }, rad * 0.34f,
					       rad * 0.34f };
			D2D1_COLOR_F ring = pal->on_primary_container;
			float sc = rad / 32.0f;
			D2D1_ELLIPSE head = { { cx - 2.0f * sc, cy + 3.4f * sc },
					      2.8f * sc, 2.1f * sc };
			D2D1_POINT_2F s0 = { cx + 0.5f * sc, cy + 3.2f * sc };
			D2D1_POINT_2F s1 = { cx + 0.5f * sc, cy - 5.4f * sc };
			D2D1_POINT_2F fl = { cx + 5.0f * sc, cy - 3.6f * sc };

			ring.a = 0.14f;
			ID2D1SolidColorBrush_SetColor(br, &ring);
			ID2D1HwndRenderTarget_FillEllipse(rt, &inner,
							  (ID2D1Brush *)br);
			ID2D1SolidColorBrush_SetColor(
				br, &pal->on_primary_container);
			ID2D1HwndRenderTarget_FillEllipse(rt, &head,
							  (ID2D1Brush *)br);
			ID2D1HwndRenderTarget_DrawLine(
				rt, s0, s1, (ID2D1Brush *)br, 3.2f,
				g->stroke_round);
			ID2D1HwndRenderTarget_DrawLine(
				rt, s1, fl, (ID2D1Brush *)br, 3.6f,
				g->stroke_round);
		} else {
			win_draw_icon_note(rt, g, br, ic,
					   pal->on_primary_container);
		}
		rim.a = 0.55f;
		win_draw_circle_stroke(rt, br, rc, 1.2f, rim);
		return;
	}

	/* 使用零离屏层 ID2D1BitmapBrush 直接单次填充椭圆，消除大分辨率 Layer 切换卡顿 */
	{
		ID2D1BitmapBrush *bbr = NULL;
		D2D1_BITMAP_BRUSH_PROPERTIES bbp;
		D2D1_BRUSH_PROPERTIES bp;
		float side = (float)(bw < bh ? bw : bh);
		float sc = (rad * 2.0f) / (side > 1.0f ? side : 1.0f);
		float bcx = (float)bw * 0.5f;
		float bcy = (float)bh * 0.5f;
		float ang = spin_deg * (PI_F / 180.0f);
		float ca = fabsf(spin_deg) > 0.01f ? cosf(ang) : 1.0f;
		float sa = fabsf(spin_deg) > 0.01f ? sinf(ang) : 0.0f;
		float a = sc * ca;
		float b = sc * sa;

		bbp.extendModeX = D2D1_EXTEND_MODE_CLAMP;
		bbp.extendModeY = D2D1_EXTEND_MODE_CLAMP;
		bbp.interpolationMode = D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
		bp.opacity = 1.0f;
		bp.transform._11 = a;
		bp.transform._12 = b;
		bp.transform._21 = -b;
		bp.transform._22 = a;
		bp.transform._31 = cx - (bcx * a - bcy * b);
		bp.transform._32 = cy - (bcx * b + bcy * a);

		/* 直接调用 VTable 规避 MinGW d2d1.h 中 2 参数宏定义缺陷 */
		if (SUCCEEDED(rt->lpVtbl->Base.CreateBitmapBrush(
				(ID2D1RenderTarget *)rt, bmp, &bbp, &bp,
				&bbr)) && bbr) {
			ID2D1HwndRenderTarget_FillEllipse(
				rt, &el, (ID2D1Brush *)bbr);
			ID2D1BitmapBrush_Release(bbr);
		}
	}
	rim.a = 0.36f;
	win_draw_circle_stroke(rt, br, rc, 1.2f, rim);
}

static void draw_polar_arc_path(ID2D1HwndRenderTarget *rt,
				const struct win_gfx *g,
				ID2D1SolidColorBrush *br, float cx, float cy,
				float radius, float a0, float a1,
				float wave_cycles, float phase, float amp,
				float stroke_w, D2D1_COLOR_F col)
{
	ID2D1PathGeometry *geo = NULL;
	ID2D1GeometrySink *sink = NULL;
	float span = a1 - a0;
	int steps;
	int i;

	if (span <= 0.005f)
		return;
	if (FAILED(ID2D1Factory_CreatePathGeometry(g->d2d, &geo)) || !geo)
		return;
	steps = (int)(span * radius * 0.22f);
	if (steps < 16)
		steps = 16;
	if (steps > 144)
		steps = 144;
	if (SUCCEEDED(ID2D1PathGeometry_Open(geo, &sink)) && sink) {
		for (i = 0; i <= steps; ++i) {
			float t = (float)i / (float)steps;
			float ang = a0 + span * t;
			float r = radius;
			D2D1_POINT_2F pt;

			if (amp > 0.08f) {
				/* 起止两端柔和包络，避免与圆形端点突变 */
				float edge = sinf(t * PI_F);
				float env = edge < 0.25f ? edge / 0.25f : 1.0f;

				r += sinf((ang + PI_F * 0.5f) * wave_cycles -
					  phase) * amp * env;
			}
			pt.x = cx + cosf(ang) * r;
			pt.y = cy + sinf(ang) * r;
			if (i == 0)
				ID2D1GeometrySink_BeginFigure(
					sink, pt, D2D1_FIGURE_BEGIN_HOLLOW);
			else
				ID2D1GeometrySink_AddLine(sink, pt);
		}
		ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_OPEN);
		ID2D1GeometrySink_Close(sink);
		ID2D1GeometrySink_Release(sink);
		ID2D1SolidColorBrush_SetColor(br, &col);
		ID2D1HwndRenderTarget_DrawGeometry(rt, (ID2D1Geometry *)geo,
						   (ID2D1Brush *)br, stroke_w,
						   g->stroke_round);
	}
	ID2D1PathGeometry_Release(geo);
}

void win_draw_polar_wavy_ring(ID2D1HwndRenderTarget *rt,
			      const struct win_gfx *g,
			      ID2D1SolidColorBrush *br, float cx, float cy,
			      float radius, double frac, float phase,
			      float wave_amp, bool wavy, bool active,
			      const struct win_palette *pal)
{
	float start_ang = -PI_F * 0.5f;
	float two_pi = PI_F * 2.0f;
	float sweep;
	float gap_ang;
	float sw = active ? 5.2f : 4.2f;
	float eff_amp = wavy ? (wave_amp * 1.85f) : 0.0f;
	D2D1_COLOR_F track_col = pal->outline_variant;
	float head_ang;
	float hx;
	float hy;

	if (frac < 0.0)
		frac = 0.0;
	if (frac > 1.0)
		frac = 1.0;
	sweep = (float)frac * two_pi;
	gap_ang = radius > 10.0f ? (11.0f / radius) : 0.08f;
	track_col.a = 0.62f;

	/* 未播轨道弧段：留出 M3 标志性断点间隙 */
	if (frac <= 0.015) {
		D2D1_ELLIPSE full = { { cx, cy }, radius, radius };

		ID2D1SolidColorBrush_SetColor(br, &track_col);
		ID2D1HwndRenderTarget_DrawEllipse(rt, &full, (ID2D1Brush *)br,
						  4.0f, NULL);
	} else if (frac < 0.985) {
		float in_a0 = start_ang + sweep + gap_ang;
		float in_a1 = start_ang + two_pi - gap_ang;

		if (in_a1 > in_a0 + 0.02f) {
			draw_polar_arc_path(rt, g, br, cx, cy, radius,
					    in_a0, in_a1, 0.0f, 0.0f, 0.0f,
					    4.0f, track_col);
			/* M3 末端停止点 */
			if (in_a1 - in_a0 > 0.25f) {
				D2D1_ELLIPSE stop = {
					{ cx + cosf(in_a1) * radius,
					  cy + sinf(in_a1) * radius },
					2.4f, 2.4f,
				};

				ID2D1SolidColorBrush_SetColor(br,
							      &pal->primary);
				ID2D1HwndRenderTarget_FillEllipse(
					rt, &stop, (ID2D1Brush *)br);
			}
		}
	}

	/* 已播动态波浪弧段（14 周期极坐标正弦波，暂停时平滑拉直为圆弧） */
	if (sweep > 0.015f) {
		float a1 = start_ang + sweep;

		if (frac < 0.995 && sweep > gap_ang * 0.6f)
			a1 -= gap_ang * 0.35f;
		draw_polar_arc_path(rt, g, br, cx, cy, radius, start_ang, a1,
				    14.0f, phase, eff_amp, sw, pal->primary);
	}

	/* 当前进度球形拖拽手柄（12 点钟起始随进度顺时针游走） */
	head_ang = start_ang + sweep;
	hx = cx + cosf(head_ang) * radius;
	hy = cy + sinf(head_ang) * radius;
	{
		float kr = active ? 7.6f : 5.4f;
		D2D1_ELLIPSE halo = { { hx, hy }, kr + 2.2f, kr + 2.2f };
		D2D1_ELLIPSE knob = { { hx, hy }, kr, kr };

		ID2D1SolidColorBrush_SetColor(br, &pal->surface);
		ID2D1HwndRenderTarget_FillEllipse(rt, &halo, (ID2D1Brush *)br);
		ID2D1SolidColorBrush_SetColor(br, &pal->primary);
		ID2D1HwndRenderTarget_FillEllipse(rt, &knob, (ID2D1Brush *)br);
	}
}

void win_draw_icon_back(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_POINT_2F p0 = { cx + 5.5f, cy };
	D2D1_POINT_2F p1 = { cx - 5.0f, cy };
	D2D1_POINT_2F a1 = { cx - 0.5f, cy - 4.8f };
	D2D1_POINT_2F a2 = { cx - 0.5f, cy + 4.8f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawLine(rt, p0, p1, (ID2D1Brush *)br, 1.8f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, a1, p1, (ID2D1Brush *)br, 1.8f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, a2, p1, (ID2D1Brush *)br, 1.8f,
				       g->stroke_round);
}

void win_draw_icon_pin(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
		       ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
		       bool pinned, D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_POINT_2F h0 = { cx - 4.0f, cy - 5.0f };
	D2D1_POINT_2F h1 = { cx + 4.0f, cy - 5.0f };
	D2D1_POINT_2F b0 = { cx - 5.0f, cy + 0.8f };
	D2D1_POINT_2F b1 = { cx + 5.0f, cy + 0.8f };
	D2D1_POINT_2F s0 = { cx, cy + 0.8f };
	D2D1_POINT_2F s1 = { cx, cy + 6.2f };
	D2D1_RECT_F body = { cx - 3.0f, cy - 5.0f, cx + 3.0f, cy + 0.8f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	if (pinned)
		win_draw_round_fill(rt, br, body, 1.2f, col);
	else
		win_draw_round_stroke(rt, br, body, 1.2f, 1.4f, col);
	ID2D1HwndRenderTarget_DrawLine(rt, h0, h1, (ID2D1Brush *)br, 1.6f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, b0, b1, (ID2D1Brush *)br, 1.6f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, s0, s1, (ID2D1Brush *)br, 1.6f,
				       g->stroke_round);
}

void win_draw_icon_volume(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  float volume, bool muted, D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_RECT_F box = { cx - 6.5f, cy - 2.6f, cx - 3.2f, cy + 2.6f };
	D2D1_POINT_2F c0 = { cx - 3.2f, cy - 2.6f };
	D2D1_POINT_2F c1 = { cx + 0.6f, cy - 5.5f };
	D2D1_POINT_2F c2 = { cx + 0.6f, cy + 5.5f };
	D2D1_POINT_2F c3 = { cx - 3.2f, cy + 2.6f };

	win_draw_round_fill(rt, br, box, 0.8f, col);
	fill_triangle(rt, g->d2d, br, c0, c1, c2, col);
	fill_triangle(rt, g->d2d, br, c0, c2, c3, col);
	ID2D1SolidColorBrush_SetColor(br, &col);
	if (muted || volume <= 0.01f) {
		D2D1_POINT_2F x0 = { cx + 3.0f, cy - 2.8f };
		D2D1_POINT_2F x1 = { cx + 7.2f, cy + 2.8f };
		D2D1_POINT_2F x2 = { cx + 7.2f, cy - 2.8f };
		D2D1_POINT_2F x3 = { cx + 3.0f, cy + 2.8f };

		ID2D1HwndRenderTarget_DrawLine(rt, x0, x1, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		ID2D1HwndRenderTarget_DrawLine(rt, x2, x3, (ID2D1Brush *)br,
					       1.5f, g->stroke_round);
		return;
	}
	{
		D2D1_POINT_2F w1a = { cx + 3.4f, cy - 2.6f };
		D2D1_POINT_2F w1b = { cx + 3.4f, cy + 2.6f };

		ID2D1HwndRenderTarget_DrawLine(rt, w1a, w1b, (ID2D1Brush *)br,
					       1.6f, g->stroke_round);
		if (volume > 0.45f) {
			D2D1_POINT_2F w2a = { cx + 6.2f, cy - 4.4f };
			D2D1_POINT_2F w2b = { cx + 6.2f, cy + 4.4f };

			ID2D1HwndRenderTarget_DrawLine(rt, w2a, w2b,
						       (ID2D1Brush *)br, 1.6f,
						       g->stroke_round);
		}
	}
}

void win_draw_icon_search(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_ELLIPSE lens = { { cx - 1.5f, cy - 1.5f }, 4.6f, 4.6f };
	D2D1_POINT_2F h0 = { cx + 2.0f, cy + 2.0f };
	D2D1_POINT_2F h1 = { cx + 5.8f, cy + 5.8f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawEllipse(rt, &lens, (ID2D1Brush *)br, 1.6f,
					  g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, h0, h1, (ID2D1Brush *)br, 1.8f,
				       g->stroke_round);
}

void win_draw_icon_image(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			 ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			 D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_RECT_F frm = { cx - 6.0f, cy - 5.0f, cx + 6.0f, cy + 5.0f };
	D2D1_ELLIPSE sun = { { cx - 2.4f, cy - 1.8f }, 1.2f, 1.2f };
	D2D1_POINT_2F m0 = { cx - 4.6f, cy + 3.6f };
	D2D1_POINT_2F m1 = { cx + 0.5f, cy - 1.0f };
	D2D1_POINT_2F m2 = { cx + 4.8f, cy + 3.6f };

	win_draw_round_stroke(rt, br, frm, 2.0f, 1.4f, col);
	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_FillEllipse(rt, &sun, (ID2D1Brush *)br);
	ID2D1HwndRenderTarget_DrawLine(rt, m0, m1, (ID2D1Brush *)br, 1.4f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, m1, m2, (ID2D1Brush *)br, 1.4f,
				       g->stroke_round);
}

void win_draw_icon_lyrics(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	D2D1_POINT_2F a0 = { cx - 5.5f, cy - 4.0f };
	D2D1_POINT_2F a1 = { cx + 5.5f, cy - 4.0f };
	D2D1_POINT_2F b0 = { cx - 5.5f, cy };
	D2D1_POINT_2F b1 = { cx + 3.8f, cy };
	D2D1_POINT_2F c0 = { cx - 5.5f, cy + 4.0f };
	D2D1_POINT_2F c1 = { cx + 1.5f, cy + 4.0f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawLine(rt, a0, a1, (ID2D1Brush *)br, 1.6f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, b0, b1, (ID2D1Brush *)br, 1.6f,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, c0, c1, (ID2D1Brush *)br, 1.6f,
				       g->stroke_round);
}

void win_draw_rounded_bitmap(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			     ID2D1Bitmap *bmp, uint32_t bw, uint32_t bh,
			     D2D1_RECT_F rc, float radius, float opacity)
{
	ID2D1BitmapBrush *bbr = NULL;
	D2D1_ROUNDED_RECT rr = { rc, radius, radius };
	D2D1_BITMAP_BRUSH_PROPERTIES bbp;
	D2D1_BRUSH_PROPERTIES bp;
	float rw = rc.right - rc.left;
	float rh = rc.bottom - rc.top;
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float sx;
	float sy;
	float sc;

	(void)g;
	if (!bmp || bw == 0 || bh == 0 || rw <= 1.0f || rh <= 1.0f)
		return;
	sx = rw / (float)bw;
	sy = rh / (float)bh;
	sc = sx > sy ? sx : sy;

	bbp.extendModeX = D2D1_EXTEND_MODE_CLAMP;
	bbp.extendModeY = D2D1_EXTEND_MODE_CLAMP;
	bbp.interpolationMode = D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
	bp.opacity = opacity;
	bp.transform._11 = sc;
	bp.transform._12 = 0.0f;
	bp.transform._21 = 0.0f;
	bp.transform._22 = sc;
	bp.transform._31 = cx - (float)bw * 0.5f * sc;
	bp.transform._32 = cy - (float)bh * 0.5f * sc;

	if (SUCCEEDED(rt->lpVtbl->Base.CreateBitmapBrush(
			(ID2D1RenderTarget *)rt, bmp, &bbp, &bp, &bbr)) &&
	    bbr) {
		ID2D1HwndRenderTarget_FillRoundedRectangle(
			rt, &rr, (ID2D1Brush *)bbr);
		ID2D1BitmapBrush_Release(bbr);
	}
}

void win_draw_icon_heart(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			 ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			 bool filled, D2D1_COLOR_F col)
{
	ID2D1PathGeometry *path = NULL;
	ID2D1GeometrySink *sink = NULL;
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float sz = (rc.right - rc.left) < (rc.bottom - rc.top)
		   ? (rc.right - rc.left) : (rc.bottom - rc.top);
	float u = sz * 0.34f;
	D2D1_POINT_2F bot = { cx, cy + u * 0.92f };
	D2D1_BEZIER_SEGMENT b1 = {
		{ cx - u * 1.15f, cy + u * 0.20f },
		{ cx - u * 1.15f, cy - u * 0.85f },
		{ cx, cy - u * 0.32f },
	};
	D2D1_BEZIER_SEGMENT b2 = {
		{ cx + u * 1.15f, cy - u * 0.85f },
		{ cx + u * 1.15f, cy + u * 0.20f },
		bot,
	};

	if (FAILED(ID2D1Factory_CreatePathGeometry(g->d2d, &path)) || !path)
		return;
	if (SUCCEEDED(ID2D1PathGeometry_Open(path, &sink)) && sink) {
		ID2D1GeometrySink_BeginFigure(
			sink, bot,
			filled ? D2D1_FIGURE_BEGIN_FILLED
			       : D2D1_FIGURE_BEGIN_HOLLOW);
		ID2D1GeometrySink_AddBezier(sink, &b1);
		ID2D1GeometrySink_AddBezier(sink, &b2);
		ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
		ID2D1GeometrySink_Close(sink);
		ID2D1GeometrySink_Release(sink);
		ID2D1SolidColorBrush_SetColor(br, &col);
		if (filled)
			ID2D1HwndRenderTarget_FillGeometry(
				rt, (ID2D1Geometry *)path, (ID2D1Brush *)br,
				NULL);
		else
			ID2D1HwndRenderTarget_DrawGeometry(
				rt, (ID2D1Geometry *)path, (ID2D1Brush *)br,
				sz > 28.0f ? 2.4f : 1.7f, g->stroke_round);
	}
	ID2D1PathGeometry_Release(path);
}

void win_draw_icon_playlist_big(ID2D1HwndRenderTarget *rt,
				const struct win_gfx *g,
				ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
				D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float sz = (rc.right - rc.left) * 0.36f;
	float lw = sz > 18.0f ? 2.6f : 1.8f;
	D2D1_POINT_2F a0 = { cx - sz, cy - sz * 0.55f };
	D2D1_POINT_2F a1 = { cx + sz * 0.85f, cy - sz * 0.55f };
	D2D1_POINT_2F b0 = { cx - sz, cy };
	D2D1_POINT_2F b1 = { cx + sz * 0.85f, cy };
	D2D1_POINT_2F c0 = { cx - sz, cy + sz * 0.55f };
	D2D1_POINT_2F c1 = { cx + sz * 0.15f, cy + sz * 0.55f };
	D2D1_ELLIPSE note = { { cx + sz * 0.55f, cy + sz * 0.55f },
			      sz * 0.24f, sz * 0.19f };
	D2D1_POINT_2F stem0 = { cx + sz * 0.77f, cy + sz * 0.52f };
	D2D1_POINT_2F stem1 = { cx + sz * 0.77f, cy - sz * 0.12f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawLine(rt, a0, a1, (ID2D1Brush *)br, lw,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, b0, b1, (ID2D1Brush *)br, lw,
				       g->stroke_round);
	ID2D1HwndRenderTarget_DrawLine(rt, c0, c1, (ID2D1Brush *)br, lw,
				       g->stroke_round);
	ID2D1HwndRenderTarget_FillEllipse(rt, &note, (ID2D1Brush *)br);
	ID2D1HwndRenderTarget_DrawLine(rt, stem0, stem1, (ID2D1Brush *)br, lw,
				       g->stroke_round);
}

void win_draw_icon_library_big(ID2D1HwndRenderTarget *rt,
			       const struct win_gfx *g,
			       ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			       D2D1_COLOR_F col)
{
	float cx = (rc.left + rc.right) * 0.5f;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float r = (rc.right - rc.left) * 0.34f;
	D2D1_ELLIPSE outer = { { cx, cy }, r, r };
	D2D1_ELLIPSE inner = { { cx, cy }, r * 0.30f, r * 0.30f };
	D2D1_ELLIPSE dot = { { cx, cy }, r * 0.10f, r * 0.10f };

	ID2D1SolidColorBrush_SetColor(br, &col);
	ID2D1HwndRenderTarget_DrawEllipse(rt, &outer, (ID2D1Brush *)br,
					  2.6f, g->stroke_round);
	ID2D1HwndRenderTarget_DrawEllipse(rt, &inner, (ID2D1Brush *)br,
					  2.2f, g->stroke_round);
	ID2D1HwndRenderTarget_FillEllipse(rt, &dot, (ID2D1Brush *)br);
}

void win_draw_waveform_slider(ID2D1HwndRenderTarget *rt,
			      ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			      const float *bars, int bar_count, double frac,
			      double ab_a_frac, double ab_b_frac,
			      float phase, float live_amp,
			      bool active, const struct win_palette *pal)
{
	float w = rc.right - rc.left;
	float h = rc.bottom - rc.top;
	float cy = (rc.top + rc.bottom) * 0.5f;
	float step;
	float bw;
	int i;

	if (!bars || bar_count <= 0 || w <= 8.0f || h <= 4.0f)
		return;
	if (frac < 0.0)
		frac = 0.0;
	if (frac > 1.0)
		frac = 1.0;

	/* 若设置了 A-B 区间，先绘制柔和区间底带 */
	if (ab_a_frac >= 0.0 && ab_b_frac > ab_a_frac) {
		float x0 = rc.left + (float)(ab_a_frac * w);
		float x1 = rc.left + (float)(ab_b_frac * w);
		D2D1_COLOR_F bg = pal->primary_container;
		D2D1_ROUNDED_RECT abr = {
			{ x0, rc.top + 2.0f, x1, rc.bottom - 2.0f },
			6.0f, 6.0f,
		};

		bg.a = 0.42f;
		ID2D1SolidColorBrush_SetColor(br, &bg);
		ID2D1HwndRenderTarget_FillRoundedRectangle(
			rt, &abr, (ID2D1Brush *)br);
	}

	step = w / (float)bar_count;
	bw = step * 0.58f;
	if (bw < 2.0f)
		bw = 2.0f;
	if (bw > 5.0f)
		bw = 5.0f;

	for (i = 0; i < bar_count; ++i) {
		float amp = bars[i];
		float bh;
		float bx = rc.left + ((float)i + 0.5f) * step;
		double bfrac = ((double)i + 0.5) / (double)bar_count;
		bool played = bfrac <= frac;
		bool in_ab = ab_a_frac >= 0.0 && ab_b_frac > ab_a_frac &&
			     bfrac >= ab_a_frac && bfrac <= ab_b_frac;
		D2D1_COLOR_F col;
		D2D1_ROUNDED_RECT r;

		if (amp < 0.06f)
			amp = 0.06f;
		if (amp > 1.0f)
			amp = 1.0f;
		/* 播放时叠加以播放头为中心的能量脉冲与行波呼吸，让波形随旋律律动 */
		if (live_amp > 0.05f) {
			float dist = fabsf((float)(bfrac - frac));
			float prox = expf(-dist * 10.5f);
			float en_n = live_amp / 5.5f;
			float ripple;

			if (en_n > 1.0f)
				en_n = 1.0f;
			ripple = 0.5f + 0.5f *
				 sinf(phase * 1.6f - (float)i * 0.42f);
			amp = amp * (0.86f + 0.22f * en_n * ripple) +
			      prox * (0.14f + 0.30f * en_n *
				      (0.55f + 0.45f * sinf(phase * 2.4f +
							    (float)i * 0.7f)));
			if (amp > 1.08f)
				amp = 1.08f;
		}
		bh = (h - 4.0f) * (0.12f + 0.88f * amp);
		if (active && fabsf((float)(bfrac - frac)) < 0.03f)
			bh *= 1.12f;
		if (bh > h - 2.0f)
			bh = h - 2.0f;
		r.rect.left = bx - bw * 0.5f;
		r.rect.right = bx + bw * 0.5f;
		r.rect.top = cy - bh * 0.5f;
		r.rect.bottom = cy + bh * 0.5f;
		r.radiusX = bw * 0.5f;
		r.radiusY = bw * 0.5f;

		if (played) {
			col = pal->primary;
			col.a = 1.0f;
		} else if (in_ab) {
			col = pal->primary;
			col.a = 0.52f;
		} else {
			col = pal->on_surface_variant;
			col.a = 0.34f;
		}
		ID2D1SolidColorBrush_SetColor(br, &col);
		ID2D1HwndRenderTarget_FillRoundedRectangle(
			rt, &r, (ID2D1Brush *)br);
	}

	/* 绘制 A/B 端点细标线 */
	if (ab_a_frac >= 0.0) {
		float xa = rc.left + (float)(ab_a_frac * w);
		D2D1_POINT_2F p0 = { xa, rc.top + 1.0f };
		D2D1_POINT_2F p1 = { xa, rc.bottom - 1.0f };

		ID2D1SolidColorBrush_SetColor(br, &pal->primary);
		ID2D1HwndRenderTarget_DrawLine(rt, p0, p1, (ID2D1Brush *)br,
					       2.0f, NULL);
	}
	if (ab_b_frac >= 0.0) {
		float xb = rc.left + (float)(ab_b_frac * w);
		D2D1_POINT_2F p0 = { xb, rc.top + 1.0f };
		D2D1_POINT_2F p1 = { xb, rc.bottom - 1.0f };

		ID2D1SolidColorBrush_SetColor(br, &pal->primary);
		ID2D1HwndRenderTarget_DrawLine(rt, p0, p1, (ID2D1Brush *)br,
					       2.0f, NULL);
	}

	/* 播放进度垂直滑柄 */
	{
		float x = rc.left + (float)(frac * w);
		D2D1_ROUNDED_RECT pill = {
			{ x - (active ? 2.8f : 2.0f), rc.top + 2.0f,
			  x + (active ? 2.8f : 2.0f), rc.bottom - 2.0f },
			2.5f, 2.5f,
		};

		ID2D1SolidColorBrush_SetColor(br, &pal->primary);
		ID2D1HwndRenderTarget_FillRoundedRectangle(
			rt, &pill, (ID2D1Brush *)br);
	}
}
