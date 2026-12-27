/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 原生离屏 PNG 海报渲染引擎（Cairo + Pango + GdkPixbuf，零新增外部依赖）：
 * 导出 1080x1440 高清 Material Design 3 莫奈配色歌词分享卡片与本地听歌足迹海报。
 */
#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <string.h>

#include "poster.h"

#define POSTER_W	1080
#define POSTER_H	1440
#define PI_D		3.14159265358979323846

static void draw_rounded_card(cairo_t *cr, double x, double y,
			      double w, double h, double r)
{
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -PI_D * 0.5, 0.0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0.0, PI_D * 0.5);
	cairo_arc(cr, x + r, y + h - r, r, PI_D * 0.5, PI_D);
	cairo_arc(cr, x + r, y + r, r, PI_D, PI_D * 1.5);
	cairo_close_path(cr);
}

static void draw_backdrop(cairo_t *cr, const struct monet_palette *pal)
{
	cairo_pattern_t *pat = cairo_pattern_create_linear(
		0.0, 0.0, (double)POSTER_W, (double)POSTER_H);

	cairo_pattern_add_color_stop_rgba(
		pat, 0.0,
		pal->surface.r * 0.45 + pal->primary_container.r * 0.55,
		pal->surface.g * 0.45 + pal->primary_container.g * 0.55,
		pal->surface.b * 0.45 + pal->primary_container.b * 0.55, 1.0);
	cairo_pattern_add_color_stop_rgba(pat, 0.55, pal->surface.r,
					  pal->surface.g, pal->surface.b, 1.0);
	cairo_pattern_add_color_stop_rgba(
		pat, 1.0,
		pal->surface_high.r * 0.65 + pal->primary_container.r * 0.35,
		pal->surface_high.g * 0.65 + pal->primary_container.g * 0.35,
		pal->surface_high.b * 0.65 + pal->primary_container.b * 0.35,
		1.0);
	cairo_set_source(cr, pat);
	cairo_paint(cr);
	cairo_pattern_destroy(pat);

	draw_rounded_card(cr, 56.0, 56.0, POSTER_W - 112.0, POSTER_H - 112.0,
			  44.0);
	cairo_set_source_rgba(cr, pal->surface_container.r,
			      pal->surface_container.g,
			      pal->surface_container.b, 0.88);
	cairo_fill(cr);
}

static void draw_pango_block(cairo_t *cr, const char *text, const char *font,
			     double x, double y, double w,
			     PangoAlignment align, struct monet_rgba col)
{
	PangoLayout *ly;
	PangoFontDescription *fd;

	if (!text || !*text)
		return;
	ly = pango_cairo_create_layout(cr);
	fd = pango_font_description_from_string(font);
	pango_layout_set_font_description(ly, fd);
	pango_layout_set_width(ly, (int)(w * PANGO_SCALE));
	pango_layout_set_wrap(ly, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_alignment(ly, align);
	pango_layout_set_text(ly, text, -1);

	cairo_save(cr);
	cairo_set_source_rgba(cr, col.r, col.g, col.b, col.a);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, ly);
	cairo_restore(cr);

	pango_font_description_free(fd);
	g_object_unref(ly);
}

static bool save_surface_atomic(cairo_surface_t *surf, const char *dst_png)
{
	char *tmp = g_strdup_printf("%s.png_tmp", dst_png);
	cairo_status_t st = cairo_surface_write_to_png(surf, tmp);
	bool ok = false;

	if (st == CAIRO_STATUS_SUCCESS && g_rename(tmp, dst_png) == 0)
		ok = true;
	else
		g_unlink(tmp);
	g_free(tmp);
	return ok;
}

bool poster_export_lyrics(const char *dst_png, const char *title,
			  const char *cover_path, const char *const *lines,
			  int line_count, const struct monet_palette *pal)
{
	cairo_surface_t *surf;
	cairo_t *cr;
	bool ok;
	int i;

	if (!dst_png || !*dst_png || !pal)
		return false;
	surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
					  POSTER_W, POSTER_H);
	cr = cairo_create(surf);
	draw_backdrop(cr, pal);

	/* 顶部圆形封面区 */
	cairo_save(cr);
	cairo_arc(cr, 540.0, 330.0, 196.0, 0.0, 2.0 * PI_D);
	cairo_set_source_rgba(cr, pal->primary_container.r,
			      pal->primary_container.g,
			      pal->primary_container.b, 1.0);
	cairo_fill_preserve(cr);
	cairo_clip(cr);

	if (cover_path && *cover_path) {
		GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(
			cover_path, 512, 512, TRUE, NULL);

		if (pb) {
			int w = gdk_pixbuf_get_width(pb);
			int h = gdk_pixbuf_get_height(pb);
			int stride = gdk_pixbuf_get_rowstride(pb);
			int nch = gdk_pixbuf_get_n_channels(pb);
			const guchar *px = gdk_pixbuf_get_pixels(pb);

			if (w > 0 && h > 0 && nch >= 3) {
				cairo_surface_t *cs =
					cairo_image_surface_create(
						CAIRO_FORMAT_ARGB32, w, h);
				unsigned char *dst =
					cairo_image_surface_get_data(cs);
				int ds = cairo_image_surface_get_stride(cs);
				int x, y;
				double sc;

				for (y = 0; y < h; ++y) {
					uint32_t *row = (uint32_t *)(dst +
								     y * ds);
					for (x = 0; x < w; ++x) {
						const guchar *p =
							px + y * stride +
							x * nch;
						uint32_t a = nch >= 4 ? p[3]
								      : 255U;
						uint32_t r = (p[0] * a + 127U) /
							     255U;
						uint32_t g = (p[1] * a + 127U) /
							     255U;
						uint32_t b = (p[2] * a + 127U) /
							     255U;
						row[x] = (a << 24) | (r << 16) |
							 (g << 8) | b;
					}
				}
				cairo_surface_mark_dirty(cs);
				sc = 392.0 / (double)(w < h ? w : h);
				cairo_translate(cr, 540.0 - w * sc * 0.5,
						330.0 - h * sc * 0.5);
				cairo_scale(cr, sc, sc);
				cairo_set_source_surface(cr, cs, 0.0, 0.0);
				cairo_paint(cr);
				cairo_surface_destroy(cs);
			}
			g_object_unref(pb);
		}
	}
	cairo_restore(cr);

	cairo_arc(cr, 540.0, 330.0, 196.0, 0.0, 2.0 * PI_D);
	cairo_set_source_rgba(cr, pal->primary.r, pal->primary.g,
			      pal->primary.b, 1.0);
	cairo_set_line_width(cr, 6.0);
	cairo_stroke(cr);

	draw_pango_block(cr, (title && *title) ? title : "LumiGTK",
			 "Sans Bold 32", 104.0, 560.0, 872.0,
			 PANGO_ALIGN_CENTER, pal->on_surface);

	{
		double y = 690.0;
		int max_n = line_count > 5 ? 5 : line_count;

		for (i = 0; i < max_n; ++i) {
			if (!lines || !lines[i] || !*lines[i])
				continue;
			draw_pango_block(cr, lines[i], "Sans SemiBold 26",
					 128.0, y, 824.0, PANGO_ALIGN_LEFT,
					 i == 0 ? pal->primary
						: pal->on_surface_variant);
			y += 112.0;
		}
	}

	draw_pango_block(cr, "LumiGTK · Material Design 3 离线歌词卡片",
			 "Sans Medium 17", 100.0, 1306.0, 880.0,
			 PANGO_ALIGN_CENTER, pal->on_surface_variant);

	ok = save_surface_atomic(surf, dst_png);
	cairo_destroy(cr);
	cairo_surface_destroy(surf);
	return ok;
}

bool poster_export_stats(const char *dst_png,
			 const struct stats_summary *summary,
			 const struct monet_palette *pal)
{
	cairo_surface_t *surf;
	cairo_t *cr;
	char buf[512];
	bool ok;
	int i;

	if (!dst_png || !*dst_png || !summary || !pal)
		return false;
	surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
					  POSTER_W, POSTER_H);
	cr = cairo_create(surf);
	draw_backdrop(cr, pal);

	draw_pango_block(cr, "LumiGTK 听歌足迹海报", "Sans Bold 38",
			 120.0, 130.0, 840.0, PANGO_ALIGN_LEFT, pal->primary);

	g_snprintf(buf, sizeof(buf),
		   "累计播放  %llu 次\n累计聆听  %llu 分钟\n常听曲目  %d 首",
		   (unsigned long long)summary->total_plays,
		   (unsigned long long)(summary->total_listen_sec / 60ULL),
		   summary->tracked_songs);
	draw_pango_block(cr, buf, "Sans Bold 28", 120.0, 250.0, 840.0,
			 PANGO_ALIGN_LEFT, pal->on_surface);

	{
		double y = 510.0;
		int max_n = summary->top_count > 6 ? 6 : summary->top_count;

		for (i = 0; i < max_n; ++i) {
			char *stem = g_strdup(summary->top[i].fname);
			char *dot = strrchr(stem, '.');

			if (dot && dot > stem)
				*dot = '\0';
			g_snprintf(buf, sizeof(buf),
				   "#%d  %s  ·  %u 次 (%llu 分钟)",
				   i + 1, stem, summary->top[i].play_count,
				   (unsigned long long)(
					   summary->top[i].listen_sec / 60ULL));
			g_free(stem);
			draw_pango_block(cr, buf, "Sans SemiBold 22",
					 120.0, y, 840.0, PANGO_ALIGN_LEFT,
					 i == 0 ? pal->primary
						: pal->on_surface);
			y += 108.0;
		}
	}

	draw_pango_block(cr, "纯本地零云端统计 · Generated by LumiGTK",
			 "Sans Medium 17", 100.0, 1306.0, 880.0,
			 PANGO_ALIGN_CENTER, pal->on_surface_variant);

	ok = save_surface_atomic(surf, dst_png);
	cairo_destroy(cr);
	cairo_surface_destroy(surf);
	return ok;
}
