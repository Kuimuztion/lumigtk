/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Windows 原生离屏 PNG 海报渲染引擎（Direct2D + DirectWrite + WIC）：
 * 零第三方图像库依赖，导出 1080x1440 高清 Material Design 3 莫奈配色
 * 「歌词分享卡片」与「本地听歌足迹海报」。
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_common.h"
#include "win_poster.h"
#include "win_settings.h"

#define POSTER_W	1080
#define POSTER_H	1440

static D2D1_COLOR_F mix_col(D2D1_COLOR_F a, D2D1_COLOR_F b, float t)
{
	D2D1_COLOR_F c;

	c.r = a.r + (b.r - a.r) * t;
	c.g = a.g + (b.g - a.g) * t;
	c.b = a.b + (b.b - a.b) * t;
	c.a = 1.0f;
	return c;
}

static IDWriteTextFormat *make_fmt(IDWriteFactory *dw, float size,
				   DWRITE_FONT_WEIGHT weight,
				   DWRITE_TEXT_ALIGNMENT align)
{
	IDWriteTextFormat *fmt = NULL;
	HRESULT hr;

	hr = IDWriteFactory_CreateTextFormat(dw, L"Segoe UI Variable", NULL,
					     weight, DWRITE_FONT_STYLE_NORMAL,
					     DWRITE_FONT_STRETCH_NORMAL,
					     size, L"zh-CN", &fmt);
	if (FAILED(hr) || !fmt)
		return NULL;
	IDWriteTextFormat_SetTextAlignment(fmt, align);
	IDWriteTextFormat_SetWordWrapping(fmt, DWRITE_WORD_WRAPPING_WRAP);
	return fmt;
}

static bool save_wic_bitmap_png(IWICImagingFactory *wic, IWICBitmap *bmp,
				const wchar_t *dst_png)
{
	IWICStream *stream = NULL;
	IWICBitmapEncoder *enc = NULL;
	IWICBitmapFrameEncode *frame = NULL;
	WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
	wchar_t tmp[WIN_PATH_CAP];
	bool ok = false;
	HRESULT hr;

	if (win_swprintf(tmp, WIN_PATH_CAP, L"%ls.png_tmp", dst_png) <= 0)
		return false;
	DeleteFileW(tmp);

	hr = IWICImagingFactory_CreateStream(wic, &stream);
	if (FAILED(hr) || !stream)
		goto out;
	hr = IWICStream_InitializeFromFilename(stream, tmp, GENERIC_WRITE);
	if (FAILED(hr))
		goto out;
	hr = IWICImagingFactory_CreateEncoder(wic, &GUID_ContainerFormatPng,
					      NULL, &enc);
	if (FAILED(hr) || !enc)
		goto out;
	hr = IWICBitmapEncoder_Initialize(enc, (IStream *)stream,
					  WICBitmapEncoderNoCache);
	if (FAILED(hr))
		goto out;
	hr = IWICBitmapEncoder_CreateNewFrame(enc, &frame, NULL);
	if (FAILED(hr) || !frame)
		goto out;
	hr = IWICBitmapFrameEncode_Initialize(frame, NULL);
	if (FAILED(hr))
		goto out;
	hr = IWICBitmapFrameEncode_SetSize(frame, POSTER_W, POSTER_H);
	if (FAILED(hr))
		goto out;
	hr = IWICBitmapFrameEncode_SetPixelFormat(frame, &fmt);
	if (FAILED(hr))
		goto out;
	hr = IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)bmp,
					       NULL);
	if (FAILED(hr))
		goto out;
	hr = IWICBitmapFrameEncode_Commit(frame);
	if (FAILED(hr))
		goto out;
	hr = IWICBitmapEncoder_Commit(enc);
	if (FAILED(hr))
		goto out;

	IWICBitmapFrameEncode_Release(frame);
	frame = NULL;
	IWICBitmapEncoder_Release(enc);
	enc = NULL;
	IWICStream_Release(stream);
	stream = NULL;

	ok = MoveFileExW(tmp, dst_png, MOVEFILE_REPLACE_EXISTING) != 0;

out:
	if (frame)
		IWICBitmapFrameEncode_Release(frame);
	if (enc)
		IWICBitmapEncoder_Release(enc);
	if (stream)
		IWICStream_Release(stream);
	if (!ok)
		DeleteFileW(tmp);
	return ok;
}

static void draw_poster_backdrop(ID2D1RenderTarget *rt,
				 const struct win_palette *pal)
{
	D2D1_GRADIENT_STOP stops[3];
	ID2D1GradientStopCollection *col = NULL;
	ID2D1LinearGradientBrush *gbrush = NULL;
	D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lprops;
	D2D1_RECT_F full = { 0.0f, 0.0f, (float)POSTER_W, (float)POSTER_H };
	ID2D1SolidColorBrush *card_br = NULL;
	D2D1_COLOR_F card_col;
	D2D1_ROUNDED_RECT card_rr = {
		{ 56.0f, 56.0f, (float)POSTER_W - 56.0f,
		  (float)POSTER_H - 56.0f },
		44.0f, 44.0f,
	};

	stops[0].position = 0.0f;
	stops[0].color = mix_col(pal->surface, pal->primary_container, 0.55f);
	stops[1].position = 0.52f;
	stops[1].color = pal->surface;
	stops[2].position = 1.0f;
	stops[2].color = mix_col(pal->surface_high, pal->primary_container,
				 0.35f);

	if (SUCCEEDED(rt->lpVtbl->CreateGradientStopCollection(
		    rt, stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
		    &col)) && col) {
		lprops.startPoint.x = 0.0f;
		lprops.startPoint.y = 0.0f;
		lprops.endPoint.x = (float)POSTER_W;
		lprops.endPoint.y = (float)POSTER_H;
		if (SUCCEEDED(ID2D1RenderTarget_CreateLinearGradientBrush(
			    rt, &lprops, NULL, col, &gbrush)) && gbrush) {
			ID2D1RenderTarget_FillRectangle(rt, &full,
							(ID2D1Brush *)gbrush);
			ID2D1LinearGradientBrush_Release(gbrush);
		}
		ID2D1GradientStopCollection_Release(col);
	}

	card_col = pal->surface_container;
	card_col.a = 0.86f;
	if (SUCCEEDED(ID2D1RenderTarget_CreateSolidColorBrush(
		    rt, &card_col, NULL, &card_br)) && card_br) {
		ID2D1RenderTarget_FillRoundedRectangle(rt, &card_rr,
						       (ID2D1Brush *)card_br);
		ID2D1SolidColorBrush_Release(card_br);
	}
}

bool win_poster_export_lyrics(const wchar_t *dst_png, const wchar_t *title,
			      const wchar_t *cover_path,
			      const wchar_t *const *lines, int line_count,
			      const struct win_palette *pal)
{
	IWICImagingFactory *wic = NULL;
	IWICBitmap *wbmp = NULL;
	ID2D1Factory *d2d = NULL;
	IDWriteFactory *dw = NULL;
	ID2D1RenderTarget *rt = NULL;
	ID2D1SolidColorBrush *br = NULL;
	IDWriteTextFormat *fmt_title = NULL;
	IDWriteTextFormat *fmt_lrc = NULL;
	IDWriteTextFormat *fmt_sub = NULL;
	D2D1_RENDER_TARGET_PROPERTIES props;
	D2D1_COLOR_F white = { 1.0f, 1.0f, 1.0f, 1.0f };
	bool ok = false;
	int i;

	if (!dst_png || !*dst_png || !pal)
		return false;

	if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL,
				    CLSCTX_INPROC_SERVER,
				    &IID_IWICImagingFactory,
				    (void **)&wic)) || !wic)
		goto cleanup;
	if (FAILED(IWICImagingFactory_CreateBitmap(
		    wic, POSTER_W, POSTER_H, &GUID_WICPixelFormat32bppPBGRA,
		    WICBitmapCacheOnLoad, &wbmp)) || !wbmp)
		goto cleanup;
	if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
				     &IID_ID2D1Factory, NULL,
				     (void **)&d2d)) || !d2d)
		goto cleanup;
	if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
				       &IID_IDWriteFactory,
				       (IUnknown **)&dw)) || !dw)
		goto cleanup;

	memset(&props, 0, sizeof(props));
	props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
	props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	props.dpiX = 96.0f;
	props.dpiY = 96.0f;
	if (FAILED(ID2D1Factory_CreateWicBitmapRenderTarget(
		    d2d, wbmp, &props, &rt)) || !rt)
		goto cleanup;
	if (FAILED(ID2D1RenderTarget_CreateSolidColorBrush(
		    rt, &white, NULL, &br)) || !br)
		goto cleanup;

	fmt_title = make_fmt(dw, 44.0f, DWRITE_FONT_WEIGHT_BOLD,
			     DWRITE_TEXT_ALIGNMENT_CENTER);
	fmt_lrc = make_fmt(dw, 38.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
			   DWRITE_TEXT_ALIGNMENT_LEADING);
	fmt_sub = make_fmt(dw, 24.0f, DWRITE_FONT_WEIGHT_MEDIUM,
			   DWRITE_TEXT_ALIGNMENT_CENTER);
	if (!fmt_title || !fmt_lrc || !fmt_sub)
		goto cleanup;

	ID2D1RenderTarget_BeginDraw(rt);
	draw_poster_backdrop(rt, pal);

	/* 顶部封面圆形展示区 */
	{
		D2D1_ELLIPSE disc = { { 540.0f, 330.0f }, 196.0f, 196.0f };
		struct win_image_buf img;

		memset(&img, 0, sizeof(img));
		ID2D1SolidColorBrush_SetColor(br, &pal->primary_container);
		ID2D1RenderTarget_FillEllipse(rt, &disc, (ID2D1Brush *)br);

		if (cover_path && *cover_path &&
		    win_decode_wallpaper(cover_path, 512, &img)) {
			D2D1_BITMAP_PROPERTIES bp;
			D2D1_SIZE_U sz = { img.width, img.height };
			ID2D1Bitmap *cbmp = NULL;

			memset(&bp, 0, sizeof(bp));
			bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
			bp.pixelFormat.alphaMode =
				D2D1_ALPHA_MODE_PREMULTIPLIED;
			bp.dpiX = 96.0f;
			bp.dpiY = 96.0f;
			if (SUCCEEDED(ID2D1RenderTarget_CreateBitmap(
				    rt, sz, img.pixels, img.stride, &bp,
				    &cbmp)) && cbmp) {
				ID2D1BitmapBrush *bbr = NULL;
				D2D1_BITMAP_BRUSH_PROPERTIES bbp = {
					D2D1_EXTEND_MODE_CLAMP,
					D2D1_EXTEND_MODE_CLAMP,
					D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
				};

				if (SUCCEEDED(rt->lpVtbl->CreateBitmapBrush(
						    rt, cbmp, &bbp, NULL,
						    &bbr)) && bbr) {
					float d = 392.0f;
					float sx = d / (float)img.width;
					float sy = d / (float)img.height;
					float sc = sx > sy ? sx : sy;
					D2D1_MATRIX_3X2_F m = { 0 };

					m.m11 = sc;
					m.m22 = sc;
					m.dx = 540.0f -
					       (float)img.width * sc * 0.5f;
					m.dy = 330.0f -
					       (float)img.height * sc * 0.5f;
					ID2D1BitmapBrush_SetTransform(bbr, &m);
					ID2D1RenderTarget_FillEllipse(
						rt, &disc, (ID2D1Brush *)bbr);
					ID2D1BitmapBrush_Release(bbr);
				}
				ID2D1Bitmap_Release(cbmp);
			}
			win_image_free(&img);
		}
		ID2D1SolidColorBrush_SetColor(br, &pal->primary);
		ID2D1RenderTarget_DrawEllipse(rt, &disc, (ID2D1Brush *)br,
					      6.0f, NULL);
	}

	/* 曲目标题 */
	{
		const wchar_t *t = (title && *title) ? title : L"LumiGTK";
		D2D1_RECT_F trc = { 104.0f, 560.0f, 976.0f, 650.0f };

		ID2D1SolidColorBrush_SetColor(br, &pal->on_surface);
		ID2D1RenderTarget_DrawText(rt, t, (UINT32)wcslen(t), fmt_title,
					   &trc, (ID2D1Brush *)br,
					   D2D1_DRAW_TEXT_OPTIONS_CLIP,
					   DWRITE_MEASURING_MODE_NATURAL);
	}

	/* 精选歌词正文（最多 5 行） */
	{
		float y = 690.0f;
		int max_n = line_count > 5 ? 5 : line_count;

		for (i = 0; i < max_n; ++i) {
			const wchar_t *ln = lines && lines[i] ? lines[i] : L"";
			D2D1_RECT_F lrc = { 128.0f, y, 952.0f, y + 112.0f };

			if (!*ln)
				continue;
			ID2D1SolidColorBrush_SetColor(
				br, i == 0 ? &pal->primary
					   : &pal->on_surface_variant);
			ID2D1RenderTarget_DrawText(
				rt, ln, (UINT32)wcslen(ln), fmt_lrc, &lrc,
				(ID2D1Brush *)br, D2D1_DRAW_TEXT_OPTIONS_CLIP,
				DWRITE_MEASURING_MODE_NATURAL);
			y += 116.0f;
		}
	}

	/* 底部品牌水印 */
	{
		const wchar_t *foot = L"LumiGTK · Material Design 3 离线音乐卡片";
		D2D1_RECT_F frc = { 100.0f, 1300.0f, 980.0f, 1356.0f };

		ID2D1SolidColorBrush_SetColor(br, &pal->on_surface_variant);
		ID2D1RenderTarget_DrawText(rt, foot, (UINT32)wcslen(foot),
					   fmt_sub, &frc, (ID2D1Brush *)br,
					   D2D1_DRAW_TEXT_OPTIONS_CLIP,
					   DWRITE_MEASURING_MODE_NATURAL);
	}

	if (SUCCEEDED(ID2D1RenderTarget_EndDraw(rt, NULL, NULL)))
		ok = save_wic_bitmap_png(wic, wbmp, dst_png);

cleanup:
	if (fmt_sub)
		IDWriteTextFormat_Release(fmt_sub);
	if (fmt_lrc)
		IDWriteTextFormat_Release(fmt_lrc);
	if (fmt_title)
		IDWriteTextFormat_Release(fmt_title);
	if (br)
		ID2D1SolidColorBrush_Release(br);
	if (rt)
		ID2D1RenderTarget_Release(rt);
	if (dw)
		IDWriteFactory_Release(dw);
	if (d2d)
		ID2D1Factory_Release(d2d);
	if (wbmp)
		IWICBitmap_Release(wbmp);
	if (wic)
		IWICImagingFactory_Release(wic);
	return ok;
}

bool win_poster_export_stats(const wchar_t *dst_png,
			     const struct win_stats_summary *summary,
			     const struct win_palette *pal)
{
	IWICImagingFactory *wic = NULL;
	IWICBitmap *wbmp = NULL;
	ID2D1Factory *d2d = NULL;
	IDWriteFactory *dw = NULL;
	ID2D1RenderTarget *rt = NULL;
	ID2D1SolidColorBrush *br = NULL;
	IDWriteTextFormat *fmt_h1 = NULL;
	IDWriteTextFormat *fmt_big = NULL;
	IDWriteTextFormat *fmt_row = NULL;
	IDWriteTextFormat *fmt_foot = NULL;
	D2D1_RENDER_TARGET_PROPERTIES props;
	D2D1_COLOR_F white = { 1.0f, 1.0f, 1.0f, 1.0f };
	wchar_t buf[256];
	bool ok = false;
	int i;

	if (!dst_png || !*dst_png || !summary || !pal)
		return false;

	if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL,
				    CLSCTX_INPROC_SERVER,
				    &IID_IWICImagingFactory,
				    (void **)&wic)) || !wic)
		goto cleanup;
	if (FAILED(IWICImagingFactory_CreateBitmap(
		    wic, POSTER_W, POSTER_H, &GUID_WICPixelFormat32bppPBGRA,
		    WICBitmapCacheOnLoad, &wbmp)) || !wbmp)
		goto cleanup;
	if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
				     &IID_ID2D1Factory, NULL,
				     (void **)&d2d)) || !d2d)
		goto cleanup;
	if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
				       &IID_IDWriteFactory,
				       (IUnknown **)&dw)) || !dw)
		goto cleanup;

	memset(&props, 0, sizeof(props));
	props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
	props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	props.dpiX = 96.0f;
	props.dpiY = 96.0f;
	if (FAILED(ID2D1Factory_CreateWicBitmapRenderTarget(
		    d2d, wbmp, &props, &rt)) || !rt)
		goto cleanup;
	if (FAILED(ID2D1RenderTarget_CreateSolidColorBrush(
		    rt, &white, NULL, &br)) || !br)
		goto cleanup;

	fmt_h1 = make_fmt(dw, 52.0f, DWRITE_FONT_WEIGHT_BOLD,
			  DWRITE_TEXT_ALIGNMENT_LEADING);
	fmt_big = make_fmt(dw, 40.0f, DWRITE_FONT_WEIGHT_BOLD,
			   DWRITE_TEXT_ALIGNMENT_LEADING);
	fmt_row = make_fmt(dw, 30.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
			   DWRITE_TEXT_ALIGNMENT_LEADING);
	fmt_foot = make_fmt(dw, 24.0f, DWRITE_FONT_WEIGHT_MEDIUM,
			    DWRITE_TEXT_ALIGNMENT_CENTER);
	if (!fmt_h1 || !fmt_big || !fmt_row || !fmt_foot)
		goto cleanup;

	ID2D1RenderTarget_BeginDraw(rt);
	draw_poster_backdrop(rt, pal);

	{
		const wchar_t *h1 = L"LumiGTK 听歌足迹海报";
		D2D1_RECT_F rc = { 120.0f, 130.0f, 960.0f, 220.0f };

		ID2D1SolidColorBrush_SetColor(br, &pal->primary);
		ID2D1RenderTarget_DrawText(rt, h1, (UINT32)wcslen(h1), fmt_h1,
					   &rc, (ID2D1Brush *)br,
					   D2D1_DRAW_TEXT_OPTIONS_CLIP,
					   DWRITE_MEASURING_MODE_NATURAL);
	}
	{
		uint64_t mins = summary->total_listen_sec / 60ULL;
		D2D1_RECT_F rc = { 120.0f, 250.0f, 960.0f, 430.0f };

		win_swprintf(buf, 256,
			     L"累计播放  %llu 次\n累计聆听  %llu 分钟\n常听曲目  %d 首",
			     (unsigned long long)summary->total_plays,
			     (unsigned long long)mins, summary->tracked_songs);
		ID2D1SolidColorBrush_SetColor(br, &pal->on_surface);
		ID2D1RenderTarget_DrawText(rt, buf, (UINT32)wcslen(buf),
					   fmt_big, &rc, (ID2D1Brush *)br,
					   D2D1_DRAW_TEXT_OPTIONS_CLIP,
					   DWRITE_MEASURING_MODE_NATURAL);
	}
	{
		float y = 510.0f;
		int max_n = summary->top_count > 6 ? 6 : summary->top_count;

		for (i = 0; i < max_n; ++i) {
			wchar_t name[256];
			wchar_t *dot;
			D2D1_RECT_F rc = { 120.0f, y, 960.0f, y + 96.0f };

			win_swprintf(name, 256, L"%ls", summary->top[i].fname);
			dot = wcsrchr(name, L'.');
			if (dot && dot > name)
				*dot = L'\0';
			win_swprintf(buf, 256, L"#%d  %ls  ·  %u 次 (%llu 分钟)",
				     i + 1, name, summary->top[i].play_count,
				     (unsigned long long)(summary->top[i]
								  .listen_sec /
							  60ULL));
			ID2D1SolidColorBrush_SetColor(
				br, i == 0 ? &pal->primary : &pal->on_surface);
			ID2D1RenderTarget_DrawText(
				rt, buf, (UINT32)wcslen(buf), fmt_row, &rc,
				(ID2D1Brush *)br, D2D1_DRAW_TEXT_OPTIONS_CLIP,
				DWRITE_MEASURING_MODE_NATURAL);
			y += 110.0f;
		}
	}
	{
		const wchar_t *foot = L"纯本地零云端统计 · Generated by LumiGTK";
		D2D1_RECT_F frc = { 100.0f, 1300.0f, 980.0f, 1356.0f };

		ID2D1SolidColorBrush_SetColor(br, &pal->on_surface_variant);
		ID2D1RenderTarget_DrawText(rt, foot, (UINT32)wcslen(foot),
					   fmt_foot, &frc, (ID2D1Brush *)br,
					   D2D1_DRAW_TEXT_OPTIONS_CLIP,
					   DWRITE_MEASURING_MODE_NATURAL);
	}

	if (SUCCEEDED(ID2D1RenderTarget_EndDraw(rt, NULL, NULL)))
		ok = save_wic_bitmap_png(wic, wbmp, dst_png);

cleanup:
	if (fmt_foot)
		IDWriteTextFormat_Release(fmt_foot);
	if (fmt_row)
		IDWriteTextFormat_Release(fmt_row);
	if (fmt_big)
		IDWriteTextFormat_Release(fmt_big);
	if (fmt_h1)
		IDWriteTextFormat_Release(fmt_h1);
	if (br)
		ID2D1SolidColorBrush_Release(br);
	if (rt)
		ID2D1RenderTarget_Release(rt);
	if (dw)
		IDWriteFactory_Release(dw);
	if (d2d)
		ID2D1Factory_Release(d2d);
	if (wbmp)
		IWICBitmap_Release(wbmp);
	if (wic)
		IWICImagingFactory_Release(wic);
	return ok;
}
