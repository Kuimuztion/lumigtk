/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIDGETS_H
#define LUMIGTK_WIDGETS_H

#include <cairo.h>
#include <gtk/gtk.h>
#include <stdbool.h>

#include "monet.h"

/* ---------- 1. M3 Expressive 线性波浪进度条（自动跟随显示器原生刷新率） ---------- */

typedef void (*scrubber_drag_fn)(bool dragging, double frac, void *data);
typedef void (*scrubber_seek_fn)(double frac, void *data);

GtkWidget *lumi_wavy_scrubber_new(scrubber_drag_fn on_drag,
				  scrubber_seek_fn on_seek, void *data);
void lumi_wavy_scrubber_set_state(GtkWidget *w, double frac, bool playing,
				  bool enabled);
void lumi_wavy_scrubber_set_energy(GtkWidget *w, double energy, bool reactive);
void lumi_wavy_scrubber_set_palette(GtkWidget *w,
				    const struct monet_palette *pal);
void lumi_wavy_scrubber_set_waveform(GtkWidget *w, const float *bars,
				     int count);
void lumi_wavy_scrubber_set_ab(GtkWidget *w, double ab_a_frac,
			       double ab_b_frac);

/* ---------- 2. 全屏播放页大圆形封面 + 唱片旋转 + M3 极坐标波浪进度环 ---------- */

typedef void (*polar_click_fn)(void *data);

GtkWidget *lumi_polar_ring_new(polar_click_fn on_cover_click,
			       scrubber_drag_fn on_drag,
			       scrubber_seek_fn on_seek, void *data);
void lumi_polar_ring_set_state(GtkWidget *w, double frac, bool playing,
			       bool wavy_enabled, bool vinyl_spin);
void lumi_polar_ring_set_energy(GtkWidget *w, double energy, bool reactive);
void lumi_polar_ring_set_cover(GtkWidget *w, const char *cover_path);
void lumi_polar_ring_set_palette(GtkWidget *w, const struct monet_palette *pal);

/* ---------- 3. 圆形封面头像（带内存 LRU 缓存，列表滚动零磁盘重复解码） ---------- */

GtkWidget *lumi_circle_avatar_new(const char *cover_path, int size_px,
				  const struct monet_palette *pal);
void lumi_circle_avatar_update(GtkWidget *w, const char *cover_path,
			       const struct monet_palette *pal);
void lumi_avatar_cache_invalidate(const char *cover_path);
void lumi_avatar_cache_clear(void);

/* ---------- 4. 柔焦氛围背景与首页卡片底图绘制控件 ---------- */

enum lumi_icon_kind {
	LUMI_ICON_PLAY = 0,
	LUMI_ICON_PAUSE,
	LUMI_ICON_PREV,
	LUMI_ICON_NEXT,
	LUMI_ICON_VOL,
	LUMI_ICON_HEART,
	LUMI_ICON_PLAYLISTS,
	LUMI_ICON_LIBRARY,
};

GtkWidget *lumi_vector_icon_new(enum lumi_icon_kind kind, int size_px);
void lumi_vector_icon_set_kind(GtkWidget *w, enum lumi_icon_kind kind);

GtkWidget *lumi_backdrop_new(void);
void lumi_backdrop_set_surface(GtkWidget *w, cairo_surface_t *surf,
			       bool dark_mode, const struct monet_palette *pal);
void lumi_backdrop_set_image_path(GtkWidget *w, const char *path,
				  bool dark_mode,
				  const struct monet_palette *pal);
void lumi_backdrop_set_card_fallback(GtkWidget *w,
				     struct monet_rgba tint,
				     struct monet_rgba on_tint,
				     enum lumi_icon_kind watermark);

/* ---------- 5. 6 球自定义 HSV 取色盘弹窗 ---------- */

typedef void (*color_pick_done_fn)(const int rgb[3], void *data);

void lumi_color_picker_open(GtkWindow *parent, const int initial_rgb[3],
			    bool dark_mode, const struct monet_palette *pal,
			    color_pick_done_fn on_confirm, void *data);

#endif /* LUMIGTK_WIDGETS_H */
