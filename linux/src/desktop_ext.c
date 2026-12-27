/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux GTK4 原生无边框桌面悬浮歌词条：
 * - 完全透明无背景、无底框、无轮廓线、无窗口/文字阴影，仅悬浮清晰不透明纯歌词文字；
 * - 独立于主窗口（不绑定 transient_for），主窗口最小化后仍持续悬浮与实时刷新；
 * - 使用 GtkWindowHandle 非阻塞交由合成器拖动，拖动过程中 GLib 校时器不暂停；
 * - 仅在歌词文本或 Monet 配色实际变化时更新标签/CSS，静态零开销。
 */
#include <gtk/gtk.h>
#include <string.h>

#include "desktop_ext.h"

static GtkWidget *flrc_win;
static GtkWidget *flrc_main_lbl;
static GtkWidget *flrc_sub_lbl;
static GtkCssProvider *flrc_css;
static char *last_main;
static char *last_trans;
static bool css_loaded;
static int last_rgb[6];

static int clamp_u8(double v)
{
	int x = (int)(v * 255.0 + 0.5);

	if (x < 0)
		return 0;
	if (x > 255)
		return 255;
	return x;
}

static void apply_flrc_css(int mr, int mg, int mb, int sr, int sg, int sb)
{
	char css[1024];

	if (css_loaded && last_rgb[0] == mr && last_rgb[1] == mg &&
	    last_rgb[2] == mb && last_rgb[3] == sr && last_rgb[4] == sg &&
	    last_rgb[5] == sb)
		return;
	last_rgb[0] = mr;
	last_rgb[1] = mg;
	last_rgb[2] = mb;
	last_rgb[3] = sr;
	last_rgb[4] = sg;
	last_rgb[5] = sb;
	css_loaded = true;

	if (!flrc_css) {
		GdkDisplay *disp = gdk_display_get_default();

		if (!disp)
			return;
		flrc_css = gtk_css_provider_new();
		gtk_style_context_add_provider_for_display(
			disp, GTK_STYLE_PROVIDER(flrc_css),
			GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
	}
	g_snprintf(
		css, sizeof(css),
		"window.flrc-win, "
		"window.flrc-win.background, "
		"window.flrc-win.csd, "
		"window.flrc-win.solid-csd, "
		"window.flrc-win decoration, "
		"window.flrc-win contents, "
		"window.flrc-win windowhandle, "
		"window.flrc-win box { "
		"background: transparent; "
		"background-color: transparent; "
		"background-image: none; "
		"border: none; "
		"outline: none; "
		"box-shadow: none; "
		"margin: 0; "
		"padding: 0; "
		"}"
		".flrc-main { "
		"font-size: 24px; "
		"font-weight: 700; "
		"color: rgb(%d,%d,%d); "
		"opacity: 1; "
		"text-shadow: none; "
		"}"
		".flrc-sub { "
		"font-size: 15px; "
		"font-weight: 500; "
		"color: rgb(%d,%d,%d); "
		"opacity: 1; "
		"text-shadow: none; "
		"}",
		mr, mg, mb, sr, sg, sb);
	gtk_css_provider_load_from_string(flrc_css, css);
}

static gboolean on_flrc_close_req(GtkWindow *w, gpointer u)
{
	(void)u;
	gtk_widget_set_visible(GTK_WIDGET(w), FALSE);
	return TRUE;
}

void float_lyrics_show(GtkApplication *app, bool show)
{
	GtkWidget *box;
	GtkWidget *handle;

	if (!show) {
		if (flrc_win)
			gtk_widget_set_visible(flrc_win, FALSE);
		return;
	}
	if (!flrc_win && app) {
		flrc_win = gtk_window_new();
		gtk_window_set_title(GTK_WINDOW(flrc_win), "LumiGTK 桌面歌词");
		gtk_window_set_decorated(GTK_WINDOW(flrc_win), FALSE);
		gtk_window_set_resizable(GTK_WINDOW(flrc_win), FALSE);
		gtk_widget_set_focus_on_click(flrc_win, FALSE);
		gtk_window_set_default_size(GTK_WINDOW(flrc_win), 760, 88);
		gtk_widget_add_css_class(flrc_win, "flrc-win");
		g_signal_connect(flrc_win, "close-request",
				 G_CALLBACK(on_flrc_close_req), NULL);

		handle = gtk_window_handle_new();
		box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		gtk_widget_set_margin_top(box, 8);
		gtk_widget_set_margin_bottom(box, 8);
		gtk_widget_set_margin_start(box, 16);
		gtk_widget_set_margin_end(box, 16);
		gtk_widget_set_valign(box, GTK_ALIGN_CENTER);

		flrc_main_lbl = gtk_label_new("LumiGTK 桌面歌词");
		gtk_label_set_ellipsize(GTK_LABEL(flrc_main_lbl),
					PANGO_ELLIPSIZE_END);
		gtk_widget_add_css_class(flrc_main_lbl, "flrc-main");
		gtk_box_append(GTK_BOX(box), flrc_main_lbl);

		flrc_sub_lbl = gtk_label_new("");
		gtk_label_set_ellipsize(GTK_LABEL(flrc_sub_lbl),
					PANGO_ELLIPSIZE_END);
		gtk_widget_add_css_class(flrc_sub_lbl, "flrc-sub");
		gtk_widget_set_visible(flrc_sub_lbl, FALSE);
		gtk_box_append(GTK_BOX(box), flrc_sub_lbl);

		gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), box);
		gtk_window_set_child(GTK_WINDOW(flrc_win), handle);
		apply_flrc_css(240, 244, 255, 215, 224, 240);
	}
	if (flrc_win)
		gtk_window_present(GTK_WINDOW(flrc_win));
}

void float_lyrics_update(const char *primary, const char *trans,
			 const struct monet_palette *pal)
{
	const char *pm = primary && *primary ? primary : "LumiGTK 桌面歌词";
	const char *tr = trans ? trans : "";

	if (!flrc_win || !gtk_widget_get_visible(flrc_win))
		return;
	if (!last_main || strcmp(last_main, pm) != 0) {
		g_free(last_main);
		last_main = g_strdup(pm);
		gtk_label_set_text(GTK_LABEL(flrc_main_lbl), pm);
		gtk_widget_queue_draw(flrc_win);
	}
	if (!last_trans || strcmp(last_trans, tr) != 0) {
		g_free(last_trans);
		last_trans = g_strdup(tr);
		gtk_label_set_text(GTK_LABEL(flrc_sub_lbl), tr);
		gtk_widget_set_visible(flrc_sub_lbl, tr[0] != '\0');
		gtk_widget_queue_draw(flrc_win);
	}
	if (pal) {
		apply_flrc_css(clamp_u8(pal->primary.r),
			       clamp_u8(pal->primary.g),
			       clamp_u8(pal->primary.b),
			       clamp_u8(pal->on_surface.r),
			       clamp_u8(pal->on_surface.g),
			       clamp_u8(pal->on_surface.b));
	}
}

bool float_lyrics_is_visible(void)
{
	return flrc_win != NULL && gtk_widget_get_visible(flrc_win);
}

void float_lyrics_shutdown(void)
{
	g_clear_pointer(&last_main, g_free);
	g_clear_pointer(&last_trans, g_free);
	css_loaded = false;
	if (flrc_win) {
		gtk_window_destroy(GTK_WINDOW(flrc_win));
		flrc_win = NULL;
	}
	if (flrc_css) {
		GdkDisplay *disp = gdk_display_get_default();

		if (disp)
			gtk_style_context_remove_provider_for_display(
				disp, GTK_STYLE_PROVIDER(flrc_css));
		g_clear_object(&flrc_css);
	}
}
