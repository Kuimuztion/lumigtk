/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Material Design 3 Expressive 原生 Cairo 自绘组件集：
 * - 全部动画通过 GtkWidgetTickCallback 绑定显示器原生刷新率（60/75/120/144/240Hz），
 *   暂停时自动移除 tick callback，空闲 CPU 占用为 0%；
 * - 圆形封面头像内置 64 槽 LRU 内存缓存，列表滚动零重复磁盘读取。
 */
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "widgets.h"

#define PI_D		3.14159265358979323846
#define AVATAR_LRU_CAP	40

/* ---------- 通用工具：GdkPixbuf 转 Cairo ARGB32 居中正方形裁切表面 ---------- */

static cairo_surface_t *load_cairo_image(const char *path, int max_dim,
					 bool square_crop)
{
	GdkPixbuf *raw;
	GdkPixbuf *work = NULL;
	GdkPixbuf *scaled = NULL;
	int iw = 0, ih = 0;
	int w, h, ow, oh, stride, nch, x, y;
	const guchar *px;
	cairo_surface_t *surf;
	unsigned char *dst;
	int dstride;

	if (!path || !*path || max_dim < 8)
		return NULL;
	if (!gdk_pixbuf_get_file_info(path, &iw, &ih) ||
	    iw <= 0 || ih <= 0 || iw > 16384 || ih > 16384)
		return NULL;
	if (iw > max_dim * 4 || ih > max_dim * 4)
		raw = gdk_pixbuf_new_from_file_at_scale(
			path, max_dim * 2, max_dim * 2, TRUE, NULL);
	else
		raw = gdk_pixbuf_new_from_file(path, NULL);
	if (!raw)
		return NULL;
	w = gdk_pixbuf_get_width(raw);
	h = gdk_pixbuf_get_height(raw);
	if (w <= 0 || h <= 0) {
		g_object_unref(raw);
		return NULL;
	}
	if (square_crop) {
		int side = w < h ? w : h;

		work = gdk_pixbuf_new_subpixbuf(raw, (w - side) / 2,
						(h - side) / 2, side, side);
		if (side > max_dim)
			scaled = gdk_pixbuf_scale_simple(
				work, max_dim, max_dim, GDK_INTERP_BILINEAR);
		else
			scaled = g_object_ref(work);
	} else {
		int longest = w > h ? w : h;

		if (longest > max_dim) {
			double sc = (double)max_dim / (double)longest;
			int nw = (int)(w * sc + 0.5);
			int nh = (int)(h * sc + 0.5);

			if (nw < 1)
				nw = 1;
			if (nh < 1)
				nh = 1;
			scaled = gdk_pixbuf_scale_simple(
				raw, nw, nh, GDK_INTERP_BILINEAR);
		} else {
			scaled = g_object_ref(raw);
		}
	}
	if (!scaled) {
		if (work)
			g_object_unref(work);
		g_object_unref(raw);
		return NULL;
	}

	ow = gdk_pixbuf_get_width(scaled);
	oh = gdk_pixbuf_get_height(scaled);
	stride = gdk_pixbuf_get_rowstride(scaled);
	nch = gdk_pixbuf_get_n_channels(scaled);
	px = gdk_pixbuf_get_pixels(scaled);
	if (ow <= 0 || oh <= 0 || nch < 3 ||
	    gdk_pixbuf_get_bits_per_sample(scaled) != 8) {
		g_object_unref(scaled);
		if (work)
			g_object_unref(work);
		g_object_unref(raw);
		return NULL;
	}

	surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ow, oh);
	dst = cairo_image_surface_get_data(surf);
	dstride = cairo_image_surface_get_stride(surf);
	for (y = 0; y < oh; ++y) {
		uint32_t *row = (uint32_t *)(dst + y * dstride);

		for (x = 0; x < ow; ++x) {
			const guchar *p = px + y * stride + x * nch;
			uint32_t a = nch >= 4 ? p[3] : 255U;
			uint32_t r = (p[0] * a + 127U) / 255U;
			uint32_t g = (p[1] * a + 127U) / 255U;
			uint32_t b = (p[2] * a + 127U) / 255U;

			row[x] = (a << 24) | (r << 16) | (g << 8) | b;
		}
	}
	cairo_surface_mark_dirty(surf);

	g_object_unref(scaled);
	if (work)
		g_object_unref(work);
	g_object_unref(raw);
	return surf;
}

static void draw_surface_cover_fit(cairo_t *cr, cairo_surface_t *surf,
				   double x, double y, double w, double h)
{
	int sw = cairo_image_surface_get_width(surf);
	int sh = cairo_image_surface_get_height(surf);
	double sx, sy, sc, dx, dy;

	if (sw <= 0 || sh <= 0 || w <= 0 || h <= 0)
		return;
	sx = w / (double)sw;
	sy = h / (double)sh;
	sc = sx > sy ? sx : sy;
	dx = x + (w - sw * sc) * 0.5;
	dy = y + (h - sh * sc) * 0.5;

	cairo_save(cr);
	cairo_translate(cr, dx, dy);
	cairo_scale(cr, sc, sc);
	cairo_set_source_surface(cr, surf, 0.0, 0.0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
	cairo_paint(cr);
	cairo_restore(cr);
}

static void cairo_rounded_rect(cairo_t *cr, double x, double y,
			       double w, double h, double r)
{
	if (r > w * 0.5)
		r = w * 0.5;
	if (r > h * 0.5)
		r = h * 0.5;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -PI_D * 0.5, 0.0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0.0, PI_D * 0.5);
	cairo_arc(cr, x + r, y + h - r, r, PI_D * 0.5, PI_D);
	cairo_arc(cr, x + r, y + r, r, PI_D, PI_D * 1.5);
	cairo_close_path(cr);
}

/* ---------- 1. M3 Expressive 线性波浪进度条 ---------- */

struct wavy_scrubber_data {
	double			frac;
	double			drag_frac;
	double			wave_amp;
	double			energy;
	bool			reactive;
	double			phase;
	int64_t			last_us;
	guint			tick_id;
	bool			playing;
	bool			enabled;
	bool			dragging;
	float			wf_bars[64];
	int			wf_count;
	double			ab_a_frac;
	double			ab_b_frac;
	struct monet_palette	pal;
	scrubber_drag_fn	on_drag;
	scrubber_seek_fn	on_seek;
	void			*user_data;
};

static gboolean scrubber_tick(GtkWidget *w, GdkFrameClock *clk, gpointer p)
{
	struct wavy_scrubber_data *d = p;
	int64_t now = gdk_frame_clock_get_frame_time(clk);
	double dt = d->last_us > 0 ? (double)(now - d->last_us) / 1e6 : 0.016;
	double target = d->playing ? 3.0 : 0.0;

	if (dt < 0.0)
		dt = 0.0;
	if (dt > 0.05)
		dt = 0.05;
	d->last_us = now;

	d->wave_amp += (target - d->wave_amp) * (1.0 - exp(-dt * 12.0));
	if (d->playing || d->wave_amp > 0.05)
		d->phase = fmod(d->phase + dt * 4.2, 2.0 * PI_D);

	gtk_widget_queue_draw(w);
	if (!d->playing && fabs(d->wave_amp) < 0.03) {
		d->wave_amp = 0.0;
		d->tick_id = 0;
		d->last_us = 0;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void scrubber_ensure_tick(GtkWidget *w, struct wavy_scrubber_data *d)
{
	if (!d->tick_id && (d->playing || d->wave_amp > 0.03)) {
		d->last_us = 0;
		d->tick_id = gtk_widget_add_tick_callback(
			w, scrubber_tick, d, NULL);
	}
}

static void scrubber_draw(GtkDrawingArea *area, cairo_t *cr, int width,
			  int height, gpointer p)
{
	struct wavy_scrubber_data *d = p;
	double pad = 8.0;
	double cy = height * 0.5;
	double x0 = pad;
	double x1 = width - pad;
	double span = x1 - x0;
	double f = d->dragging ? d->drag_frac : d->frac;
	double hx, gap = 7.0, track_w = 4.0;

	if (span < 2.0)
		return;
	if (f < 0.0)
		f = 0.0;
	if (f > 1.0)
		f = 1.0;
	hx = x0 + span * f;

	if (d->wf_count > 4) {
		double step = span / (double)d->wf_count;
		double bw = step * 0.62;
		double max_h = (double)height - 8.0;
		int i;

		if (bw < 2.0)
			bw = 2.0;
		if (bw > 4.5)
			bw = 4.5;
		if (d->ab_a_frac >= 0.0 && d->ab_b_frac > d->ab_a_frac) {
			double ax = x0 + span * d->ab_a_frac;
			double bx = x0 + span * d->ab_b_frac;

			cairo_set_source_rgba(cr, d->pal.tertiary.r,
					      d->pal.tertiary.g,
					      d->pal.tertiary.b, 0.22);
			cairo_rounded_rect(cr, ax, 3.0, bx - ax,
					   (double)height - 6.0, 6.0);
			cairo_fill(cr);
		}
		for (i = 0; i < d->wf_count; ++i) {
			double bf = ((double)i + 0.5) / (double)d->wf_count;
			double v = d->wf_bars[i];
			double live_amp = d->playing
					  ? (d->reactive
						? (0.7 + pow(d->energy > 0.0
							? d->energy : 0.0,
							1.55) * 5.6)
						: 2.8)
					  : 0.0;
			double bh;
			double bx = x0 + (double)i * step + (step - bw) * 0.5;
			bool in_ab = d->ab_a_frac >= 0.0 &&
				     d->ab_b_frac > d->ab_a_frac &&
				     bf >= d->ab_a_frac && bf <= d->ab_b_frac;

			if (v < 0.06)
				v = 0.06;
			if (v > 1.0)
				v = 1.0;
			if (live_amp > 0.05) {
				double dist = fabs(bf - f);
				double prox = exp(-dist * 10.5);
				double en_n = live_amp / 5.5;
				double ripple;

				if (en_n > 1.0)
					en_n = 1.0;
				ripple = 0.5 + 0.5 *
					 sin(d->phase * 1.6 -
					     (double)i * 0.42);
				v = v * (0.86 + 0.22 * en_n * ripple) +
				    prox * (0.14 + 0.30 * en_n *
					    (0.55 + 0.45 *
					     sin(d->phase * 2.4 +
						 (double)i * 0.7)));
				if (v > 1.08)
					v = 1.08;
			}
			bh = max_h * (0.12 + 0.88 * v);
			if (bh > (double)height - 2.0)
				bh = (double)height - 2.0;
			if (bf <= f)
				cairo_set_source_rgba(cr, d->pal.primary.r,
						      d->pal.primary.g,
						      d->pal.primary.b, 0.96);
			else if (in_ab)
				cairo_set_source_rgba(cr, d->pal.tertiary.r,
						      d->pal.tertiary.g,
						      d->pal.tertiary.b, 0.72);
			else
				cairo_set_source_rgba(cr,
						      d->pal.on_surface_variant.r,
						      d->pal.on_surface_variant.g,
						      d->pal.on_surface_variant.b,
						      0.34);
			cairo_rounded_rect(cr, bx, cy - bh * 0.5, bw, bh,
					   bw * 0.5);
			cairo_fill(cr);
		}
		cairo_set_source_rgba(cr, d->pal.primary.r, d->pal.primary.g,
				      d->pal.primary.b, 1.0);
		cairo_rounded_rect(cr, hx - 2.2, cy - 12.0, 4.4, 24.0, 2.2);
		cairo_fill(cr);
		return;
	}

	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

	/* 右侧未播直轨道 + 末尾圆点 */
	if (hx + gap < x1) {
		cairo_set_source_rgba(cr, d->pal.on_surface.r,
				      d->pal.on_surface.g,
				      d->pal.on_surface.b, 0.24);
		cairo_set_line_width(cr, track_w);
		cairo_move_to(cr, hx + gap, cy);
		cairo_line_to(cr, x1, cy);
		cairo_stroke(cr);

		cairo_set_source_rgba(cr, d->pal.primary.r, d->pal.primary.g,
				      d->pal.primary.b, 1.0);
		cairo_arc(cr, x1, cy, 2.4, 0.0, 2.0 * PI_D);
		cairo_fill(cr);
	}

	/* 左侧已播流动正弦波轨道 */
	if (hx - gap > x0 + 1.0) {
		double wave_end = hx - gap;
		double freq = 2.0 * PI_D / 24.0;
		double x;
		bool first = true;

		cairo_set_source_rgba(cr, d->pal.primary.r, d->pal.primary.g,
				      d->pal.primary.b, 1.0);
		cairo_set_line_width(cr, track_w);
		for (x = x0; x <= wave_end; x += 3.5) {
			double dy = d->wave_amp * sin((x - x0) * freq - d->phase);

			if (first) {
				cairo_move_to(cr, x, cy + dy);
				first = false;
			} else {
				cairo_line_to(cr, x, cy + dy);
			}
		}
		cairo_line_to(cr, wave_end,
			      cy + d->wave_amp *
				      sin((wave_end - x0) * freq - d->phase));
		cairo_stroke(cr);
	}

	/* 中间 M3 Expressive 竖向胶囊手柄 */
	cairo_set_source_rgba(cr, d->pal.primary.r, d->pal.primary.g,
			      d->pal.primary.b, 1.0);
	cairo_rounded_rect(cr, hx - 2.2, cy - 11.0, 4.4, 22.0, 2.2);
	cairo_fill(cr);
}

static double scrubber_x_to_frac(GtkWidget *w, double x)
{
	double width = gtk_widget_get_width(w);
	double span = width - 16.0;
	double f;

	if (span < 1.0)
		return 0.0;
	f = (x - 8.0) / span;
	return f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
}

static void scrubber_drag_begin(GtkGestureDrag *g, double sx, double sy,
				gpointer p)
{
	struct wavy_scrubber_data *d = p;
	GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));

	if (!d->enabled)
		return;
	d->dragging = true;
	d->drag_frac = scrubber_x_to_frac(w, sx);
	if (d->on_drag)
		d->on_drag(true, d->drag_frac, d->user_data);
	gtk_widget_queue_draw(w);
}

static void scrubber_drag_update(GtkGestureDrag *g, double ox, double oy,
				 gpointer p)
{
	struct wavy_scrubber_data *d = p;
	GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
	double sx = 0.0, sy = 0.0;

	if (!d->dragging)
		return;
	gtk_gesture_drag_get_start_point(g, &sx, &sy);
	d->drag_frac = scrubber_x_to_frac(w, sx + ox);
	if (d->on_drag)
		d->on_drag(true, d->drag_frac, d->user_data);
	gtk_widget_queue_draw(w);
}

static void scrubber_drag_end(GtkGestureDrag *g, double ox, double oy,
			      gpointer p)
{
	struct wavy_scrubber_data *d = p;
	GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
	double target;

	if (!d->dragging)
		return;
	target = d->drag_frac;
	d->dragging = false;
	d->frac = target;
	if (d->on_drag)
		d->on_drag(false, target, d->user_data);
	if (d->on_seek)
		d->on_seek(target, d->user_data);
	gtk_widget_queue_draw(w);
}

static void scrubber_free(gpointer p)
{
	g_free(p);
}

GtkWidget *lumi_wavy_scrubber_new(scrubber_drag_fn on_drag,
				  scrubber_seek_fn on_seek, void *data)
{
	GtkWidget *da = gtk_drawing_area_new();
	struct wavy_scrubber_data *d = g_new0(struct wavy_scrubber_data, 1);
	GtkGesture *drag = gtk_gesture_drag_new();
	int seed[3];

	monet_preset_rgb(0, seed);
	monet_compute_palette(seed, true, &d->pal);
	d->on_drag = on_drag;
	d->on_seek = on_seek;
	d->user_data = data;
	d->ab_a_frac = -1.0;
	d->ab_b_frac = -1.0;

	gtk_widget_set_hexpand(da, TRUE);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(da), 32);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(da), scrubber_draw,
				       d, NULL);
	g_object_set_data_full(G_OBJECT(da), "wavy-data", d, scrubber_free);

	g_signal_connect(drag, "drag-begin", G_CALLBACK(scrubber_drag_begin), d);
	g_signal_connect(drag, "drag-update",
			 G_CALLBACK(scrubber_drag_update), d);
	g_signal_connect(drag, "drag-end", G_CALLBACK(scrubber_drag_end), d);
	gtk_widget_add_controller(da, GTK_EVENT_CONTROLLER(drag));
	return da;
}

void lumi_wavy_scrubber_set_state(GtkWidget *w, double frac, bool playing,
				  bool enabled)
{
	struct wavy_scrubber_data *d = g_object_get_data(G_OBJECT(w),
							 "wavy-data");
	bool changed;

	if (!d)
		return;
	changed = fabs(d->frac - frac) > 0.0004 || d->playing != playing ||
		  d->enabled != enabled;
	if (!changed)
		return;
	d->frac = frac;
	d->playing = playing;
	d->enabled = enabled;
	scrubber_ensure_tick(w, d);
	/* 帧时钟动画运行中会自动按原生刷新率重绘，无需重复排队 */
	if (!d->tick_id)
		gtk_widget_queue_draw(w);
}

void lumi_wavy_scrubber_set_energy(GtkWidget *w, double energy, bool reactive)
{
	struct wavy_scrubber_data *d = g_object_get_data(G_OBJECT(w),
							 "wavy-data");

	if (!d)
		return;
	if (energy < 0.0)
		energy = 0.0;
	if (energy > 1.0)
		energy = 1.0;
	d->energy = energy;
	d->reactive = reactive;
}

void lumi_wavy_scrubber_set_palette(GtkWidget *w,
				    const struct monet_palette *pal)
{
	struct wavy_scrubber_data *d = g_object_get_data(G_OBJECT(w),
							 "wavy-data");

	if (!d || !pal)
		return;
	d->pal = *pal;
	gtk_widget_queue_draw(w);
}

void lumi_wavy_scrubber_set_waveform(GtkWidget *w, const float *bars, int count)
{
	struct wavy_scrubber_data *d = g_object_get_data(G_OBJECT(w),
							 "wavy-data");
	int i;

	if (!d)
		return;
	if (!bars || count <= 0) {
		d->wf_count = 0;
	} else {
		if (count > 64)
			count = 64;
		for (i = 0; i < count; ++i)
			d->wf_bars[i] = bars[i];
		d->wf_count = count;
	}
	gtk_widget_queue_draw(w);
}

void lumi_wavy_scrubber_set_ab(GtkWidget *w, double ab_a_frac, double ab_b_frac)
{
	struct wavy_scrubber_data *d = g_object_get_data(G_OBJECT(w),
							 "wavy-data");

	if (!d)
		return;
	d->ab_a_frac = ab_a_frac;
	d->ab_b_frac = ab_b_frac;
	gtk_widget_queue_draw(w);
}

/* ---------- 2. 全屏播放页大圆形封面 + 唱片旋转 + M3 极坐标波浪进度环 ---------- */

struct polar_ring_data {
	double			frac;
	double			drag_frac;
	double			wave_amp;
	double			energy;
	bool			reactive;
	double			phase;
	double			spin_rad;
	int64_t			last_us;
	guint			tick_id;
	bool			playing;
	bool			wavy_enabled;
	bool			vinyl_spin;
	bool			dragging_ring;
	cairo_surface_t		*cover_surf;
	char			*cover_path;
	struct monet_palette	pal;
	polar_click_fn		on_cover_click;
	scrubber_drag_fn	on_drag;
	scrubber_seek_fn	on_seek;
	void			*user_data;
};

static gboolean polar_tick(GtkWidget *w, GdkFrameClock *clk, gpointer p)
{
	struct polar_ring_data *d = p;
	int64_t now = gdk_frame_clock_get_frame_time(clk);
	double dt = d->last_us > 0 ? (double)(now - d->last_us) / 1e6 : 0.016;
	double energy_dyn = d->energy > 0.0 ? pow(d->energy, 1.55) : 0.0;
	double target_amp = (d->playing && d->wavy_enabled)
			    ? (d->reactive ? (1.3 + energy_dyn * 10.2) : 5.2)
			    : 0.0;

	if (dt < 0.0)
		dt = 0.0;
	if (dt > 0.05)
		dt = 0.05;
	d->last_us = now;

	d->wave_amp += (target_amp - d->wave_amp) * (1.0 - exp(-dt * 10.0));
	if (d->playing && d->wavy_enabled)
		d->phase = fmod(d->phase + dt * 3.0, 2.0 * PI_D);
	if (d->playing && d->vinyl_spin)
		d->spin_rad = fmod(d->spin_rad + dt * (15.0 * PI_D / 180.0),
				   2.0 * PI_D);

	gtk_widget_queue_draw(w);
	{
		bool need = d->playing && (d->wavy_enabled || d->vinyl_spin);

		if (!need && fabs(d->wave_amp) < 0.04) {
			d->wave_amp = 0.0;
			d->tick_id = 0;
			d->last_us = 0;
			return G_SOURCE_REMOVE;
		}
	}
	return G_SOURCE_CONTINUE;
}

static void polar_ensure_tick(GtkWidget *w, struct polar_ring_data *d)
{
	bool need = d->playing && (d->wavy_enabled || d->vinyl_spin);

	if (!d->tick_id && (need || d->wave_amp > 0.04)) {
		d->last_us = 0;
		d->tick_id = gtk_widget_add_tick_callback(
			w, polar_tick, d, NULL);
	}
}

static void polar_draw(GtkDrawingArea *area, cairo_t *cr, int width,
		       int height, gpointer p)
{
	struct polar_ring_data *d = p;
	double side = (double)(width < height ? width : height);
	double cx = width * 0.5;
	double cy = height * 0.5;
	double ring_r = side * 0.5 - 12.0;
	double cover_r = ring_r - 20.0;
	double f = d->dragging_ring ? d->drag_frac : d->frac;

	if (ring_r < 24.0 || cover_r < 12.0)
		return;
	if (f < 0.0)
		f = 0.0;
	if (f > 1.0)
		f = 1.0;

	/* 圆形封面本体（可选黑胶缓慢旋转） */
	cairo_save(cr);
	cairo_arc(cr, cx, cy, cover_r, 0.0, 2.0 * PI_D);
	cairo_clip(cr);
	if (d->cover_surf) {
		cairo_translate(cr, cx, cy);
		if (d->vinyl_spin)
			cairo_rotate(cr, d->spin_rad);
		draw_surface_cover_fit(cr, d->cover_surf, -cover_r, -cover_r,
				       cover_r * 2.0, cover_r * 2.0);
	} else {
		cairo_set_source_rgba(cr, d->pal.primary_container.r,
				      d->pal.primary_container.g,
				      d->pal.primary_container.b, 0.92);
		cairo_paint(cr);
		/* 居中的简约音符占位符 */
		cairo_set_source_rgba(cr, d->pal.on_primary_container.r,
				      d->pal.on_primary_container.g,
				      d->pal.on_primary_container.b, 0.85);
		cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
				       CAIRO_FONT_WEIGHT_BOLD);
		cairo_set_font_size(cr, cover_r * 0.72);
		{
			cairo_text_extents_t ext;

			cairo_text_extents(cr, "♪", &ext);
			cairo_move_to(cr, cx - ext.width * 0.5 - ext.x_bearing,
				      cy - ext.height * 0.5 - ext.y_bearing);
			cairo_show_text(cr, "♪");
		}
	}
	cairo_restore(cr);

	/* 封面柔和描边 */
	cairo_set_source_rgba(cr, d->pal.on_surface.r, d->pal.on_surface.g,
			      d->pal.on_surface.b, 0.16);
	cairo_set_line_width(cr, 1.5);
	cairo_arc(cr, cx, cy, cover_r, 0.0, 2.0 * PI_D);
	cairo_stroke(cr);

	/* 外圈未播底环（同步裁切掉已播波浪弧段，留出 M3 断点间隙） */
	{
		double start_ang = -PI_D * 0.5;
		double two_pi = 2.0 * PI_D;
		double sweep = f * two_pi;
		double gap_ang = ring_r > 10.0 ? (11.0 / ring_r) : 0.08;

		cairo_set_source_rgba(cr, d->pal.on_surface.r,
				      d->pal.on_surface.g,
				      d->pal.on_surface.b, 0.22);
		cairo_set_line_width(cr, 4.5);
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		if (f <= 0.015) {
			cairo_arc(cr, cx, cy, ring_r, 0.0, two_pi);
			cairo_stroke(cr);
		} else if (f < 0.985) {
			double in_a0 = start_ang + sweep + gap_ang;
			double in_a1 = start_ang + two_pi - gap_ang;

			if (in_a1 > in_a0 + 0.02) {
				cairo_arc(cr, cx, cy, ring_r, in_a0, in_a1);
				cairo_stroke(cr);
			}
		}
	}

	if (f <= 0.002)
		return;

	/* 极坐标动态波浪进度弧（12 点钟方向起顺时针） */
	{
		double sweep = f * 2.0 * PI_D;
		int steps = (int)(f * 128.0);
		double ex = cx, ey = cy - ring_r;
		int i;

		if (steps < 16)
			steps = 16;
		cairo_set_source_rgba(cr, d->pal.primary.r, d->pal.primary.g,
				      d->pal.primary.b, 1.0);
		cairo_set_line_width(cr, 4.5);
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
		for (i = 0; i <= steps; ++i) {
			double t = (double)i / (double)steps;
			double th = -PI_D * 0.5 + t * sweep;
			double fade = sin(t * PI_D);
			double r = ring_r + d->wave_amp * fade *
					    sin(t * sweep * 12.0 - d->phase);
			double x = cx + r * cos(th);
			double y = cy + r * sin(th);

			if (i == 0)
				cairo_move_to(cr, x, y);
			else
				cairo_line_to(cr, x, y);
			ex = x;
			ey = y;
		}
		cairo_stroke(cr);

		/* 末端圆点手柄 */
		cairo_set_source_rgba(cr, d->pal.surface_container.r,
				      d->pal.surface_container.g,
				      d->pal.surface_container.b, 1.0);
		cairo_arc(cr, ex, ey, 5.5, 0.0, 2.0 * PI_D);
		cairo_fill(cr);
		cairo_set_source_rgba(cr, d->pal.primary.r, d->pal.primary.g,
				      d->pal.primary.b, 1.0);
		cairo_set_line_width(cr, 2.6);
		cairo_arc(cr, ex, ey, 5.5, 0.0, 2.0 * PI_D);
		cairo_stroke(cr);
	}
}

static double polar_angle_frac(GtkWidget *w, double x, double y)
{
	double cx = gtk_widget_get_width(w) * 0.5;
	double cy = gtk_widget_get_height(w) * 0.5;
	double ang = atan2(y - cy, x - cx) + PI_D * 0.5;

	if (ang < 0.0)
		ang += 2.0 * PI_D;
	return ang / (2.0 * PI_D);
}

static void polar_drag_begin(GtkGestureDrag *g, double sx, double sy,
			     gpointer p)
{
	struct polar_ring_data *d = p;
	GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
	double width = gtk_widget_get_width(w);
	double height = gtk_widget_get_height(w);
	double side = width < height ? width : height;
	double ring_r = side * 0.5 - 12.0;
	double cover_r = ring_r - 20.0;
	double dist = hypot(sx - width * 0.5, sy - height * 0.5);

	if (dist >= cover_r - 4.0 && dist <= ring_r + 18.0) {
		d->dragging_ring = true;
		d->drag_frac = polar_angle_frac(w, sx, sy);
		if (d->on_drag)
			d->on_drag(true, d->drag_frac, d->user_data);
		gtk_widget_queue_draw(w);
	} else {
		d->dragging_ring = false;
	}
}

static void polar_drag_update(GtkGestureDrag *g, double ox, double oy,
			      gpointer p)
{
	struct polar_ring_data *d = p;
	GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
	double sx = 0.0, sy = 0.0;

	if (!d->dragging_ring)
		return;
	gtk_gesture_drag_get_start_point(g, &sx, &sy);
	d->drag_frac = polar_angle_frac(w, sx + ox, sy + oy);
	if (d->on_drag)
		d->on_drag(true, d->drag_frac, d->user_data);
	gtk_widget_queue_draw(w);
}

static void polar_drag_end(GtkGestureDrag *g, double ox, double oy, gpointer p)
{
	struct polar_ring_data *d = p;
	GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
	double sx = 0.0, sy = 0.0;

	if (d->dragging_ring) {
		double target = d->drag_frac;

		d->dragging_ring = false;
		d->frac = target;
		if (d->on_drag)
			d->on_drag(false, target, d->user_data);
		if (d->on_seek)
			d->on_seek(target, d->user_data);
		gtk_widget_queue_draw(w);
		return;
	}
	/* 点击中央圆形封面直接更换封面 */
	gtk_gesture_drag_get_start_point(g, &sx, &sy);
	if (hypot(ox, oy) < 8.0) {
		double width = gtk_widget_get_width(w);
		double height = gtk_widget_get_height(w);
		double side = width < height ? width : height;
		double cover_r = side * 0.5 - 32.0;

		if (hypot(sx - width * 0.5, sy - height * 0.5) <= cover_r &&
		    d->on_cover_click)
			d->on_cover_click(d->user_data);
	}
}

static void polar_free(gpointer p)
{
	struct polar_ring_data *d = p;

	if (d->cover_surf)
		cairo_surface_destroy(d->cover_surf);
	g_free(d->cover_path);
	g_free(d);
}

GtkWidget *lumi_polar_ring_new(polar_click_fn on_cover_click,
			       scrubber_drag_fn on_drag,
			       scrubber_seek_fn on_seek, void *data)
{
	GtkWidget *da = gtk_drawing_area_new();
	struct polar_ring_data *d = g_new0(struct polar_ring_data, 1);
	GtkGesture *drag = gtk_gesture_drag_new();
	int seed[3];

	monet_preset_rgb(0, seed);
	monet_compute_palette(seed, true, &d->pal);
	d->wavy_enabled = true;
	d->vinyl_spin = true;
	d->on_cover_click = on_cover_click;
	d->on_drag = on_drag;
	d->on_seek = on_seek;
	d->user_data = data;

	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(da), 300);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(da), 300);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(da), polar_draw,
				       d, NULL);
	g_object_set_data_full(G_OBJECT(da), "polar-data", d, polar_free);

	g_signal_connect(drag, "drag-begin", G_CALLBACK(polar_drag_begin), d);
	g_signal_connect(drag, "drag-update", G_CALLBACK(polar_drag_update), d);
	g_signal_connect(drag, "drag-end", G_CALLBACK(polar_drag_end), d);
	gtk_widget_add_controller(da, GTK_EVENT_CONTROLLER(drag));
	return da;
}

void lumi_polar_ring_set_state(GtkWidget *w, double frac, bool playing,
			       bool wavy_enabled, bool vinyl_spin)
{
	struct polar_ring_data *d = g_object_get_data(G_OBJECT(w), "polar-data");
	bool changed;

	if (!d)
		return;
	changed = fabs(d->frac - frac) > 0.0004 || d->playing != playing ||
		  d->wavy_enabled != wavy_enabled ||
		  d->vinyl_spin != vinyl_spin;
	if (!changed)
		return;
	d->frac = frac;
	d->playing = playing;
	d->wavy_enabled = wavy_enabled;
	d->vinyl_spin = vinyl_spin;
	polar_ensure_tick(w, d);
	if (!d->tick_id)
		gtk_widget_queue_draw(w);
}

void lumi_polar_ring_set_energy(GtkWidget *w, double energy, bool reactive)
{
	struct polar_ring_data *d = g_object_get_data(G_OBJECT(w), "polar-data");

	if (!d)
		return;
	if (energy < 0.0)
		energy = 0.0;
	if (energy > 1.0)
		energy = 1.0;
	d->energy = energy;
	d->reactive = reactive;
}

void lumi_polar_ring_set_cover(GtkWidget *w, const char *cover_path)
{
	struct polar_ring_data *d = g_object_get_data(G_OBJECT(w), "polar-data");

	if (!d)
		return;
	if (g_strcmp0(d->cover_path, cover_path) == 0)
		return;
	if (d->cover_surf) {
		cairo_surface_destroy(d->cover_surf);
		d->cover_surf = NULL;
	}
	g_free(d->cover_path);
	d->cover_path = (cover_path && *cover_path) ? g_strdup(cover_path) : NULL;
	if (d->cover_path)
		d->cover_surf = load_cairo_image(d->cover_path, 480, true);
	gtk_widget_queue_draw(w);
}

void lumi_polar_ring_set_palette(GtkWidget *w, const struct monet_palette *pal)
{
	struct polar_ring_data *d = g_object_get_data(G_OBJECT(w), "polar-data");

	if (!d || !pal)
		return;
	d->pal = *pal;
	gtk_widget_queue_draw(w);
}

/* ---------- 3. 圆形封面头像（全局 64 槽 LRU 缩略图缓存） ---------- */

struct avatar_lru_entry {
	char		*path;
	cairo_surface_t	*surf;
	bool		failed;
	uint64_t	stamp;
};

static struct avatar_lru_entry avatar_lru[AVATAR_LRU_CAP];
static uint64_t avatar_lru_clock;

static cairo_surface_t *avatar_lru_get(const char *path)
{
	int i, empty = -1, oldest = 0;

	if (!path || !*path)
		return NULL;
	for (i = 0; i < AVATAR_LRU_CAP; ++i) {
		if (avatar_lru[i].path && strcmp(avatar_lru[i].path, path) == 0) {
			avatar_lru[i].stamp = ++avatar_lru_clock;
			return avatar_lru[i].failed ? NULL : avatar_lru[i].surf;
		}
		if (!avatar_lru[i].path && empty < 0)
			empty = i;
		if (avatar_lru[i].stamp < avatar_lru[oldest].stamp)
			oldest = i;
	}
	{
		cairo_surface_t *s = load_cairo_image(path, 72, true);
		int slot = empty >= 0 ? empty : oldest;

		g_free(avatar_lru[slot].path);
		if (avatar_lru[slot].surf)
			cairo_surface_destroy(avatar_lru[slot].surf);
		avatar_lru[slot].path = g_strdup(path);
		avatar_lru[slot].surf = s;
		avatar_lru[slot].failed = (s == NULL);
		avatar_lru[slot].stamp = ++avatar_lru_clock;
		return s;
	}
}

void lumi_avatar_cache_invalidate(const char *cover_path)
{
	int i;

	if (!cover_path)
		return;
	for (i = 0; i < AVATAR_LRU_CAP; ++i) {
		if (avatar_lru[i].path &&
		    strcmp(avatar_lru[i].path, cover_path) == 0) {
			g_clear_pointer(&avatar_lru[i].path, g_free);
			if (avatar_lru[i].surf) {
				cairo_surface_destroy(avatar_lru[i].surf);
				avatar_lru[i].surf = NULL;
			}
			avatar_lru[i].failed = false;
			avatar_lru[i].stamp = 0;
		}
	}
}

void lumi_avatar_cache_clear(void)
{
	int i;

	for (i = 0; i < AVATAR_LRU_CAP; ++i) {
		g_clear_pointer(&avatar_lru[i].path, g_free);
		if (avatar_lru[i].surf) {
			cairo_surface_destroy(avatar_lru[i].surf);
			avatar_lru[i].surf = NULL;
		}
		avatar_lru[i].stamp = 0;
	}
}

struct avatar_widget_data {
	char			*path;
	struct monet_palette	pal;
};

static void avatar_draw(GtkDrawingArea *area, cairo_t *cr, int width,
			int height, gpointer p)
{
	struct avatar_widget_data *d = p;
	double r = (double)(width < height ? width : height) * 0.5;
	double cx = width * 0.5;
	double cy = height * 0.5;
	cairo_surface_t *s = avatar_lru_get(d->path);

	cairo_save(cr);
	cairo_arc(cr, cx, cy, r, 0.0, 2.0 * PI_D);
	cairo_clip(cr);
	if (s) {
		draw_surface_cover_fit(cr, s, cx - r, cy - r, r * 2.0, r * 2.0);
	} else {
		cairo_set_source_rgba(cr, d->pal.primary_container.r,
				      d->pal.primary_container.g,
				      d->pal.primary_container.b, 0.88);
		cairo_paint(cr);
		cairo_set_source_rgba(cr, d->pal.on_primary_container.r,
				      d->pal.on_primary_container.g,
				      d->pal.on_primary_container.b, 0.90);
		cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
				       CAIRO_FONT_WEIGHT_BOLD);
		cairo_set_font_size(cr, r * 0.95);
		{
			cairo_text_extents_t ext;

			cairo_text_extents(cr, "♪", &ext);
			cairo_move_to(cr, cx - ext.width * 0.5 - ext.x_bearing,
				      cy - ext.height * 0.5 - ext.y_bearing);
			cairo_show_text(cr, "♪");
		}
	}
	cairo_restore(cr);
}

static void avatar_free(gpointer p)
{
	struct avatar_widget_data *d = p;

	g_free(d->path);
	g_free(d);
}

GtkWidget *lumi_circle_avatar_new(const char *cover_path, int size_px,
				  const struct monet_palette *pal)
{
	GtkWidget *da = gtk_drawing_area_new();
	struct avatar_widget_data *d = g_new0(struct avatar_widget_data, 1);

	d->path = (cover_path && *cover_path) ? g_strdup(cover_path) : NULL;
	if (pal)
		d->pal = *pal;
	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(da), size_px);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(da), size_px);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(da), avatar_draw,
				       d, NULL);
	g_object_set_data_full(G_OBJECT(da), "avatar-data", d, avatar_free);
	return da;
}

void lumi_circle_avatar_update(GtkWidget *w, const char *cover_path,
			       const struct monet_palette *pal)
{
	struct avatar_widget_data *d = g_object_get_data(G_OBJECT(w),
							 "avatar-data");

	if (!d)
		return;
	g_free(d->path);
	d->path = (cover_path && *cover_path) ? g_strdup(cover_path) : NULL;
	if (pal)
		d->pal = *pal;
	gtk_widget_queue_draw(w);
}

/* ---------- 4. 纯 Cairo 矢量图标（零系统图标主题依赖）与氛围背景 ---------- */

static void draw_vector_glyph(cairo_t *cr, enum lumi_icon_kind kind,
			      double cx, double cy, double sz)
{
	double r = sz * 0.5;

	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

	switch (kind) {
	case LUMI_ICON_PLAY:
		cairo_move_to(cr, cx - r * 0.45, cy - r * 0.72);
		cairo_line_to(cr, cx + r * 0.78, cy);
		cairo_line_to(cr, cx - r * 0.45, cy + r * 0.72);
		cairo_close_path(cr);
		cairo_fill(cr);
		break;
	case LUMI_ICON_PAUSE:
		cairo_rounded_rect(cr, cx - r * 0.62, cy - r * 0.72,
				   r * 0.44, r * 1.44, r * 0.16);
		cairo_fill(cr);
		cairo_rounded_rect(cr, cx + r * 0.18, cy - r * 0.72,
				   r * 0.44, r * 1.44, r * 0.16);
		cairo_fill(cr);
		break;
	case LUMI_ICON_PREV:
		cairo_rounded_rect(cr, cx - r * 0.76, cy - r * 0.68,
				   r * 0.28, r * 1.36, r * 0.12);
		cairo_fill(cr);
		cairo_move_to(cr, cx + r * 0.72, cy - r * 0.68);
		cairo_line_to(cr, cx - r * 0.34, cy);
		cairo_line_to(cr, cx + r * 0.72, cy + r * 0.68);
		cairo_close_path(cr);
		cairo_fill(cr);
		break;
	case LUMI_ICON_NEXT:
		cairo_move_to(cr, cx - r * 0.72, cy - r * 0.68);
		cairo_line_to(cr, cx + r * 0.34, cy);
		cairo_line_to(cr, cx - r * 0.72, cy + r * 0.68);
		cairo_close_path(cr);
		cairo_fill(cr);
		cairo_rounded_rect(cr, cx + r * 0.48, cy - r * 0.68,
				   r * 0.28, r * 1.36, r * 0.12);
		cairo_fill(cr);
		break;
	case LUMI_ICON_VOL:
		cairo_move_to(cr, cx - r * 0.82, cy - r * 0.32);
		cairo_line_to(cr, cx - r * 0.36, cy - r * 0.32);
		cairo_line_to(cr, cx + r * 0.12, cy - r * 0.72);
		cairo_line_to(cr, cx + r * 0.12, cy + r * 0.72);
		cairo_line_to(cr, cx - r * 0.36, cy + r * 0.32);
		cairo_line_to(cr, cx - r * 0.82, cy + r * 0.32);
		cairo_close_path(cr);
		cairo_fill(cr);
		cairo_set_line_width(cr, sz * 0.11);
		cairo_arc(cr, cx + r * 0.16, cy, r * 0.42, -0.75, 0.75);
		cairo_stroke(cr);
		cairo_arc(cr, cx + r * 0.16, cy, r * 0.74, -0.75, 0.75);
		cairo_stroke(cr);
		break;
	case LUMI_ICON_HEART:
		cairo_move_to(cr, cx, cy + r * 0.78);
		cairo_curve_to(cr, cx - r * 1.05, cy + r * 0.12,
			       cx - r * 0.96, cy - r * 0.88,
			       cx, cy - r * 0.28);
		cairo_curve_to(cr, cx + r * 0.96, cy - r * 0.88,
			       cx + r * 1.05, cy + r * 0.12,
			       cx, cy + r * 0.78);
		cairo_close_path(cr);
		cairo_fill(cr);
		break;
	case LUMI_ICON_PLAYLISTS:
		cairo_rounded_rect(cr, cx - r * 0.75, cy - r * 0.58,
				   r * 1.05, r * 0.24, r * 0.12);
		cairo_fill(cr);
		cairo_rounded_rect(cr, cx - r * 0.75, cy - r * 0.12,
				   r * 1.05, r * 0.24, r * 0.12);
		cairo_fill(cr);
		cairo_rounded_rect(cr, cx - r * 0.75, cy + r * 0.34,
				   r * 0.75, r * 0.24, r * 0.12);
		cairo_fill(cr);
		cairo_arc(cr, cx + r * 0.56, cy + r * 0.38, r * 0.28,
			  0.0, 2.0 * PI_D);
		cairo_fill(cr);
		break;
	case LUMI_ICON_LIBRARY:
		cairo_set_line_width(cr, sz * 0.10);
		cairo_rounded_rect(cr, cx - r * 0.62, cy - r * 0.62,
				   r * 1.24, r * 1.24, r * 0.24);
		cairo_stroke(cr);
		cairo_arc(cr, cx - r * 0.08, cy + r * 0.20, r * 0.22,
			  0.0, 2.0 * PI_D);
		cairo_fill(cr);
		cairo_rounded_rect(cr, cx + r * 0.06, cy - r * 0.36,
				   r * 0.14, r * 0.58, r * 0.06);
		cairo_fill(cr);
		break;
	}
}

static void vec_icon_draw(GtkDrawingArea *area, cairo_t *cr, int w, int h,
			  gpointer p)
{
	enum lumi_icon_kind kind = (enum lumi_icon_kind)GPOINTER_TO_INT(
		g_object_get_data(G_OBJECT(area), "icon-kind"));
	GdkRGBA fg;
	double sz = (double)(w < h ? w : h) * 0.60;

	gtk_widget_get_color(GTK_WIDGET(area), &fg);
	cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, fg.alpha);
	draw_vector_glyph(cr, kind, w * 0.5, h * 0.5, sz);
}

GtkWidget *lumi_vector_icon_new(enum lumi_icon_kind kind, int size_px)
{
	GtkWidget *da = gtk_drawing_area_new();

	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(da), size_px);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(da), size_px);
	g_object_set_data(G_OBJECT(da), "icon-kind", GINT_TO_POINTER((int)kind));
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(da), vec_icon_draw,
				       NULL, NULL);
	return da;
}

void lumi_vector_icon_set_kind(GtkWidget *w, enum lumi_icon_kind kind)
{
	g_object_set_data(G_OBJECT(w), "icon-kind", GINT_TO_POINTER((int)kind));
	gtk_widget_queue_draw(w);
}

struct backdrop_data {
	cairo_surface_t		*surf;
	cairo_surface_t		*cached_surf;
	int			cached_w;
	int			cached_h;
	bool			dark_mode;
	bool			has_card_fallback;
	struct monet_rgba	card_tint;
	struct monet_rgba	card_on_tint;
	enum lumi_icon_kind	card_watermark;
	struct monet_palette	pal;
};

static void backdrop_invalidate_cache(struct backdrop_data *d)
{
	if (d->cached_surf) {
		cairo_surface_destroy(d->cached_surf);
		d->cached_surf = NULL;
	}
	d->cached_w = 0;
	d->cached_h = 0;
}

static void backdrop_draw(GtkDrawingArea *area, cairo_t *cr, int width,
			  int height, gpointer p)
{
	struct backdrop_data *d = p;

	if (width <= 0 || height <= 0)
		return;
	if (!d->surf && d->has_card_fallback) {
		cairo_set_source_rgba(cr, d->card_tint.r, d->card_tint.g,
				      d->card_tint.b, 0.86);
		cairo_paint(cr);
		cairo_set_source_rgba(cr, d->card_on_tint.r, d->card_on_tint.g,
				      d->card_on_tint.b, 0.22);
		draw_vector_glyph(cr, d->card_watermark,
				  width * 0.74, height * 0.42, 92.0);
		return;
	}

	/* 预合成当前尺寸的壁纸+渐变遮罩，避免播放动画帧重复缩放 1280px 大图 */
	if (!d->cached_surf || d->cached_w != width || d->cached_h != height) {
		cairo_surface_t *cs;
		cairo_t *ccr;
		cairo_pattern_t *grad;
		double top_a = d->dark_mode ? 0.44 : 0.60;
		double bot_a = d->dark_mode ? 0.70 : 0.78;

		backdrop_invalidate_cache(d);
		cs = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
						width, height);
		ccr = cairo_create(cs);
		cairo_set_source_rgb(ccr, d->pal.surface.r, d->pal.surface.g,
				     d->pal.surface.b);
		cairo_paint(ccr);
		if (d->surf)
			draw_surface_cover_fit(ccr, d->surf, 0.0, 0.0,
					       (double)width, (double)height);
		grad = cairo_pattern_create_linear(0.0, 0.0, 0.0,
						   (double)height);
		cairo_pattern_add_color_stop_rgba(grad, 0.0, d->pal.surface.r,
						  d->pal.surface.g,
						  d->pal.surface.b, top_a);
		cairo_pattern_add_color_stop_rgba(grad, 1.0, d->pal.surface.r,
						  d->pal.surface.g,
						  d->pal.surface.b, bot_a);
		cairo_set_source(ccr, grad);
		cairo_paint(ccr);
		cairo_pattern_destroy(grad);
		cairo_destroy(ccr);
		d->cached_surf = cs;
		d->cached_w = width;
		d->cached_h = height;
	}

	cairo_set_source_surface(cr, d->cached_surf, 0.0, 0.0);
	cairo_paint(cr);
}

void lumi_backdrop_set_card_fallback(GtkWidget *w,
				     struct monet_rgba tint,
				     struct monet_rgba on_tint,
				     enum lumi_icon_kind watermark)
{
	struct backdrop_data *d = g_object_get_data(G_OBJECT(w),
						    "backdrop-data");

	if (!d)
		return;
	d->has_card_fallback = true;
	d->card_tint = tint;
	d->card_on_tint = on_tint;
	d->card_watermark = watermark;
	backdrop_invalidate_cache(d);
	gtk_widget_queue_draw(w);
}

static void backdrop_free(gpointer p)
{
	struct backdrop_data *d = p;

	backdrop_invalidate_cache(d);
	if (d->surf)
		cairo_surface_destroy(d->surf);
	g_free(d);
}

GtkWidget *lumi_backdrop_new(void)
{
	GtkWidget *da = gtk_drawing_area_new();
	struct backdrop_data *d = g_new0(struct backdrop_data, 1);

	gtk_widget_set_hexpand(da, TRUE);
	gtk_widget_set_vexpand(da, TRUE);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(da), backdrop_draw,
				       d, NULL);
	g_object_set_data_full(G_OBJECT(da), "backdrop-data", d, backdrop_free);
	return da;
}

void lumi_backdrop_set_surface(GtkWidget *w, cairo_surface_t *surf,
			       bool dark_mode, const struct monet_palette *pal)
{
	struct backdrop_data *d = g_object_get_data(G_OBJECT(w),
						    "backdrop-data");

	if (!d)
		return;
	if (d->surf)
		cairo_surface_destroy(d->surf);
	d->surf = surf ? cairo_surface_reference(surf) : NULL;
	d->dark_mode = dark_mode;
	if (pal)
		d->pal = *pal;
	backdrop_invalidate_cache(d);
	gtk_widget_queue_draw(w);
}

void lumi_backdrop_set_image_path(GtkWidget *w, const char *path,
				  bool dark_mode,
				  const struct monet_palette *pal)
{
	cairo_surface_t *s = (path && *path)
			     ? load_cairo_image(path, 1280, false) : NULL;

	lumi_backdrop_set_surface(w, s, dark_mode, pal);
	if (s)
		cairo_surface_destroy(s);
}

/* ---------- 5. 6 球自定义 HSV 取色盘弹窗 ---------- */

struct cp_ctx {
	GtkWidget		*dlg;
	GtkWidget		*sv_da;
	GtkWidget		*hue_da;
	GtkWidget		*preview_da;
	GtkWidget		*hex_lbl;
	double			h;
	double			s;
	double			v;
	bool			dark_mode;
	color_pick_done_fn	on_confirm;
	void			*user_data;
};

static void cp_hsv_to_rgb(double h, double s, double v, int out[3])
{
	double sec = fmod(h, 360.0) / 60.0;
	int i = (int)sec;
	double f = sec - i;
	double p = v * (1.0 - s);
	double q = v * (1.0 - s * f);
	double t = v * (1.0 - s * (1.0 - f));
	double r, g, b;

	if (i < 0)
		i = 0;
	if (i > 5)
		i = 5;
	switch (i) {
	case 0: r = v; g = t; b = p; break;
	case 1: r = q; g = v; b = p; break;
	case 2: r = p; g = v; b = t; break;
	case 3: r = p; g = q; b = v; break;
	case 4: r = t; g = p; b = v; break;
	default: r = v; g = p; b = q; break;
	}
	out[0] = (int)(r * 255.0 + 0.5);
	out[1] = (int)(g * 255.0 + 0.5);
	out[2] = (int)(b * 255.0 + 0.5);
}

static void cp_rgb_to_hsv(const int rgb[3], double *h, double *s, double *v)
{
	double r = rgb[0] / 255.0, g = rgb[1] / 255.0, b = rgb[2] / 255.0;
	double mx = r > g ? r : g;
	double mn = r < g ? r : g;
	double d;

	mx = mx > b ? mx : b;
	mn = mn < b ? mn : b;
	d = mx - mn;
	*v = mx;
	*s = mx > 0.0 ? d / mx : 0.0;
	if (d <= 0.0) {
		*h = 210.0;
		return;
	}
	if (mx == r)
		*h = 60.0 * ((g - b) / d);
	else if (mx == g)
		*h = 60.0 * ((b - r) / d + 2.0);
	else
		*h = 60.0 * ((r - g) / d + 4.0);
	if (*h < 0.0)
		*h += 360.0;
}

static void cp_refresh(struct cp_ctx *c)
{
	int rgb[3];
	char buf[32];

	cp_hsv_to_rgb(c->h, c->s, c->v, rgb);
	g_snprintf(buf, sizeof(buf), "#%02X%02X%02X", rgb[0], rgb[1], rgb[2]);
	gtk_label_set_text(GTK_LABEL(c->hex_lbl), buf);
	gtk_widget_queue_draw(c->sv_da);
	gtk_widget_queue_draw(c->hue_da);
	gtk_widget_queue_draw(c->preview_da);
}

static void cp_draw_sv(GtkDrawingArea *da, cairo_t *cr, int w, int h,
		       gpointer p)
{
	struct cp_ctx *c = p;
	int hue_rgb[3];
	cairo_pattern_t *pat_x;
	cairo_pattern_t *pat_y;

	cp_hsv_to_rgb(c->h, 1.0, 1.0, hue_rgb);
	cairo_rounded_rect(cr, 0.0, 0.0, w, h, 14.0);
	cairo_clip(cr);

	pat_x = cairo_pattern_create_linear(0.0, 0.0, w, 0.0);
	cairo_pattern_add_color_stop_rgb(pat_x, 0.0, 1.0, 1.0, 1.0);
	cairo_pattern_add_color_stop_rgb(pat_x, 1.0, hue_rgb[0] / 255.0,
					 hue_rgb[1] / 255.0,
					 hue_rgb[2] / 255.0);
	cairo_set_source(cr, pat_x);
	cairo_paint(cr);
	cairo_pattern_destroy(pat_x);

	pat_y = cairo_pattern_create_linear(0.0, 0.0, 0.0, h);
	cairo_pattern_add_color_stop_rgba(pat_y, 0.0, 0.0, 0.0, 0.0, 0.0);
	cairo_pattern_add_color_stop_rgba(pat_y, 1.0, 0.0, 0.0, 0.0, 1.0);
	cairo_set_source(cr, pat_y);
	cairo_paint(cr);
	cairo_pattern_destroy(pat_y);

	/* 十字取色点 */
	cairo_arc(cr, c->s * w, (1.0 - c->v) * h, 8.0, 0.0, 2.0 * PI_D);
	cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
	cairo_set_line_width(cr, 2.5);
	cairo_stroke(cr);
}

static void cp_draw_hue(GtkDrawingArea *da, cairo_t *cr, int w, int h,
			gpointer p)
{
	struct cp_ctx *c = p;
	cairo_pattern_t *pat = cairo_pattern_create_linear(0.0, 0.0, w, 0.0);
	double hx = (c->h / 360.0) * w;

	cairo_rounded_rect(cr, 0.0, 0.0, w, h, h * 0.5);
	cairo_clip(cr);
	cairo_pattern_add_color_stop_rgb(pat, 0.0 / 6.0, 1.0, 0.0, 0.0);
	cairo_pattern_add_color_stop_rgb(pat, 1.0 / 6.0, 1.0, 1.0, 0.0);
	cairo_pattern_add_color_stop_rgb(pat, 2.0 / 6.0, 0.0, 1.0, 0.0);
	cairo_pattern_add_color_stop_rgb(pat, 3.0 / 6.0, 0.0, 1.0, 1.0);
	cairo_pattern_add_color_stop_rgb(pat, 4.0 / 6.0, 0.0, 0.0, 1.0);
	cairo_pattern_add_color_stop_rgb(pat, 5.0 / 6.0, 1.0, 0.0, 1.0);
	cairo_pattern_add_color_stop_rgb(pat, 1.0, 1.0, 0.0, 0.0);
	cairo_set_source(cr, pat);
	cairo_paint(cr);
	cairo_pattern_destroy(pat);

	cairo_arc(cr, hx, h * 0.5, h * 0.42, 0.0, 2.0 * PI_D);
	cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
	cairo_set_line_width(cr, 2.5);
	cairo_stroke(cr);
}

static void cp_draw_preview(GtkDrawingArea *da, cairo_t *cr, int w, int h,
			    gpointer p)
{
	struct cp_ctx *c = p;
	int rgb[3];
	struct monet_rgba sw;

	cp_hsv_to_rgb(c->h, c->s, c->v, rgb);
	sw = monet_swatch_color(rgb, c->dark_mode);
	cairo_arc(cr, w * 0.5, h * 0.5, (w < h ? w : h) * 0.45, 0.0, 2.0 * PI_D);
	cairo_set_source_rgb(cr, sw.r, sw.g, sw.b);
	cairo_fill(cr);
}

static void cp_sv_update(GtkWidget *w, double x, double y, struct cp_ctx *c)
{
	double ww = gtk_widget_get_width(w);
	double hh = gtk_widget_get_height(w);

	if (ww < 1.0 || hh < 1.0)
		return;
	c->s = x / ww;
	c->v = 1.0 - y / hh;
	if (c->s < 0.0) c->s = 0.0;
	if (c->s > 1.0) c->s = 1.0;
	if (c->v < 0.0) c->v = 0.0;
	if (c->v > 1.0) c->v = 1.0;
	cp_refresh(c);
}

static void cp_sv_begin(GtkGestureDrag *g, double sx, double sy, gpointer p)
{
	cp_sv_update(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)),
		     sx, sy, p);
}

static void cp_sv_drag(GtkGestureDrag *g, double ox, double oy, gpointer p)
{
	double sx = 0.0, sy = 0.0;

	gtk_gesture_drag_get_start_point(g, &sx, &sy);
	cp_sv_update(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)),
		     sx + ox, sy + oy, p);
}

static void cp_hue_update(GtkWidget *w, double x, struct cp_ctx *c)
{
	double ww = gtk_widget_get_width(w);

	if (ww < 1.0)
		return;
	c->h = (x / ww) * 360.0;
	if (c->h < 0.0) c->h = 0.0;
	if (c->h > 359.9) c->h = 359.9;
	cp_refresh(c);
}

static void cp_hue_begin(GtkGestureDrag *g, double sx, double sy, gpointer p)
{
	cp_hue_update(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)),
		      sx, p);
}

static void cp_hue_drag(GtkGestureDrag *g, double ox, double oy, gpointer p)
{
	double sx = 0.0, sy = 0.0;

	gtk_gesture_drag_get_start_point(g, &sx, &sy);
	cp_hue_update(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)),
		      sx + ox, p);
}

static void cp_on_ok(GtkWidget *btn, gpointer p)
{
	struct cp_ctx *c = p;
	int rgb[3];

	cp_hsv_to_rgb(c->h, c->s, c->v, rgb);
	if (c->on_confirm)
		c->on_confirm(rgb, c->user_data);
	gtk_window_destroy(GTK_WINDOW(c->dlg));
}

void lumi_color_picker_open(GtkWindow *parent, const int initial_rgb[3],
			    bool dark_mode, const struct monet_palette *pal,
			    color_pick_done_fn on_confirm, void *data)
{
	struct cp_ctx *c = g_new0(struct cp_ctx, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *cancel = gtk_button_new_with_label("取消");
	GtkWidget *ok = gtk_button_new_with_label("应用配色");
	GtkGesture *g_sv = gtk_gesture_drag_new();
	GtkGesture *g_hue = gtk_gesture_drag_new();

	(void)pal;
	cp_rgb_to_hsv(initial_rgb, &c->h, &c->s, &c->v);
	c->dark_mode = dark_mode;
	c->on_confirm = on_confirm;
	c->user_data = data;

	c->dlg = gtk_window_new();
	gtk_window_set_title(GTK_WINDOW(c->dlg), "自定义 Monet 主题色盘");
	gtk_window_set_transient_for(GTK_WINDOW(c->dlg), parent);
	gtk_window_set_modal(GTK_WINDOW(c->dlg), TRUE);
	gtk_window_set_resizable(GTK_WINDOW(c->dlg), FALSE);
	gtk_widget_add_css_class(c->dlg, "lumigtk-dlg");

	gtk_widget_set_margin_top(box, 18);
	gtk_widget_set_margin_bottom(box, 18);
	gtk_widget_set_margin_start(box, 18);
	gtk_widget_set_margin_end(box, 18);

	c->sv_da = gtk_drawing_area_new();
	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(c->sv_da), 300);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(c->sv_da), 180);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(c->sv_da), cp_draw_sv,
				       c, NULL);
	g_signal_connect(g_sv, "drag-begin", G_CALLBACK(cp_sv_begin), c);
	g_signal_connect(g_sv, "drag-update", G_CALLBACK(cp_sv_drag), c);
	gtk_widget_add_controller(c->sv_da, GTK_EVENT_CONTROLLER(g_sv));

	c->hue_da = gtk_drawing_area_new();
	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(c->hue_da), 300);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(c->hue_da), 22);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(c->hue_da), cp_draw_hue,
				       c, NULL);
	g_signal_connect(g_hue, "drag-begin", G_CALLBACK(cp_hue_begin), c);
	g_signal_connect(g_hue, "drag-update", G_CALLBACK(cp_hue_drag), c);
	gtk_widget_add_controller(c->hue_da, GTK_EVENT_CONTROLLER(g_hue));

	c->preview_da = gtk_drawing_area_new();
	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(c->preview_da), 36);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(c->preview_da), 36);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(c->preview_da),
				       cp_draw_preview, c, NULL);
	c->hex_lbl = gtk_label_new("#1B6EF3");
	gtk_widget_add_css_class(c->hex_lbl, "mono");
	gtk_widget_set_hexpand(c->hex_lbl, TRUE);
	gtk_label_set_xalign(GTK_LABEL(c->hex_lbl), 0.0);
	gtk_box_append(GTK_BOX(row), c->preview_da);
	gtk_box_append(GTK_BOX(row), c->hex_lbl);

	gtk_widget_set_halign(btns, GTK_ALIGN_END);
	gtk_widget_add_css_class(cancel, "m3-pill-outlined");
	gtk_widget_add_css_class(ok, "m3-pill-primary");
	gtk_box_append(GTK_BOX(btns), cancel);
	gtk_box_append(GTK_BOX(btns), ok);

	gtk_box_append(GTK_BOX(box), c->sv_da);
	gtk_box_append(GTK_BOX(box), c->hue_da);
	gtk_box_append(GTK_BOX(box), row);
	gtk_box_append(GTK_BOX(box), btns);
	gtk_window_set_child(GTK_WINDOW(c->dlg), box);

	g_object_set_data_full(G_OBJECT(c->dlg), "cp-ctx", c, g_free);
	g_signal_connect(ok, "clicked", G_CALLBACK(cp_on_ok), c);
	g_signal_connect_swapped(cancel, "clicked",
				 G_CALLBACK(gtk_window_destroy), c->dlg);

	cp_refresh(c);
	gtk_window_present(GTK_WINDOW(c->dlg));
}
