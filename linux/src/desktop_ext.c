/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux GTK4 原生无边框桌面悬浮歌词条：
 * - 无装饰浮动窗口，支持原文 + 双语译文居中显示，动态跟随当前曲目 Monet 主题色；
 * - 支持拖曳定位与关闭隐藏，在 X11/Wayland 下均安全兼容无崩溃。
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
		gtk_window_set_default_size(GTK_WINDOW(flrc_win), 680, 86);
		gtk_widget_add_css_class(flrc_win, "flrc-win");
		g_signal_connect(flrc_win, "close-request",
				 G_CALLBACK(on_flrc_close_req), NULL);

		handle = gtk_window_handle_new();
		box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		gtk_widget_set_margin_top(box, 12);
		gtk_widget_set_margin_bottom(box, 12);
		gtk_widget_set_margin_start(box, 20);
		gtk_widget_set_margin_end(box, 20);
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
	}
	if (!last_trans || strcmp(last_trans, tr) != 0) {
		g_free(last_trans);
		last_trans = g_strdup(tr);
		gtk_label_set_text(GTK_LABEL(flrc_sub_lbl), tr);
		gtk_widget_set_visible(flrc_sub_lbl, tr[0] != '\0');
	}
	if (pal) {
		char css[512];

		if (!flrc_css) {
			flrc_css = gtk_css_provider_new();
			gtk_style_context_add_provider_for_display(
				gdk_display_get_default(),
				GTK_STYLE_PROVIDER(flrc_css),
				GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
		}
		g_snprintf(
			css, sizeof(css),
			".flrc-win { background: rgba(%d,%d,%d,0.78); "
			"border-radius: 22px; border: 1px solid rgba(%d,%d,%d,0.35); }"
			".flrc-main { font-size: 20px; font-weight: 700; "
			"color: rgb(%d,%d,%d); }"
			".flrc-sub { font-size: 13px; color: rgba(%d,%d,%d,0.85); }",
			(int)(pal->surface_container.r * 255),
			(int)(pal->surface_container.g * 255),
			(int)(pal->surface_container.b * 255),
			(int)(pal->primary.r * 255),
			(int)(pal->primary.g * 255),
			(int)(pal->primary.b * 255),
			(int)(pal->primary.r * 255),
			(int)(pal->primary.g * 255),
			(int)(pal->primary.b * 255),
			(int)(pal->on_surface.r * 255),
			(int)(pal->on_surface.g * 255),
			(int)(pal->on_surface.b * 255));
		gtk_css_provider_load_from_string(flrc_css, css);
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
	if (flrc_win) {
		gtk_window_destroy(GTK_WINDOW(flrc_win));
		flrc_win = NULL;
	}
	g_clear_object(&flrc_css);
}
