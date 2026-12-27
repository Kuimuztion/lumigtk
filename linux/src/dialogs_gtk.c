/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Material Design 3 GTK4 原生对话框与 5 卡片可滚动设置窗口：
 * - 外观与 Monet 动态配色（浅/深切换、6 球自定义色盘、壁纸、不透明度、随封面取色）
 * - 全屏播放页与动效（氛围模糊背景、圆形封面唱片旋转、动态波浪/极简圆环）
 * - 播放体验（导入后自动播放、记住上次播放位置、睡眠定时关闭；倍速整合在播放页）
 * - 本地曲库与存储（实时统计、自动优化开关、128k/192k/256k 音质、导入/打开目录/清缓存）
 * - 解析组件与 Cookies（导入/清除 cookies.txt、在线更新 yt-dlp）
 * - 底部固定授权声明：GPL-3.0-only授权许可证 / 版权归 linus trevian 所有
 */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "common.h"
#include "covers.h"
#include "dialogs_gtk.h"
#include "widgets.h"

/* ---------- 1. 通用名称输入对话框 ---------- */

struct name_dlg_ctx {
	GtkWidget	*dlg;
	GtkWidget	*entry;
	name_dialog_cb	cb;
	void		*data;
	GDestroyNotify	destroy_data;
};

static void name_dlg_ctx_free(gpointer p)
{
	struct name_dlg_ctx *c = p;

	if (c->destroy_data && c->data)
		c->destroy_data(c->data);
	g_free(c);
}

static void on_name_ok(GtkWidget *w, gpointer p)
{
	struct name_dlg_ctx *c = p;
	const char *txt = gtk_editable_get_text(GTK_EDITABLE(c->entry));

	if (c->cb)
		c->cb(txt, c->data);
	gtk_window_destroy(GTK_WINDOW(c->dlg));
}

void lumi_open_name_dialog(GtkWindow *parent, const char *title,
			   const char *initial, const char *placeholder,
			   const char *confirm_label, name_dialog_cb on_ok,
			   void *data, GDestroyNotify destroy_data)
{
	struct name_dlg_ctx *c = g_new0(struct name_dlg_ctx, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
	GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *cancel = gtk_button_new_with_label("取消");
	GtkWidget *ok = gtk_button_new_with_label(confirm_label ? confirm_label
								: "确定");

	c->dlg = gtk_window_new();
	c->entry = gtk_entry_new();
	c->cb = on_ok;
	c->data = data;
	c->destroy_data = destroy_data;

	gtk_window_set_title(GTK_WINDOW(c->dlg), title ? title : "输入名称");
	gtk_window_set_transient_for(GTK_WINDOW(c->dlg), parent);
	gtk_window_set_modal(GTK_WINDOW(c->dlg), TRUE);
	gtk_window_set_resizable(GTK_WINDOW(c->dlg), FALSE);
	gtk_widget_add_css_class(c->dlg, "lumigtk-dlg");

	gtk_widget_set_margin_top(box, 18);
	gtk_widget_set_margin_bottom(box, 18);
	gtk_widget_set_margin_start(box, 18);
	gtk_widget_set_margin_end(box, 18);
	gtk_widget_set_size_request(c->entry, 340, -1);
	gtk_widget_add_css_class(c->entry, "m3-search");
	if (initial && *initial)
		gtk_editable_set_text(GTK_EDITABLE(c->entry), initial);
	if (placeholder && *placeholder)
		gtk_entry_set_placeholder_text(GTK_ENTRY(c->entry),
					       placeholder);

	gtk_widget_set_halign(btns, GTK_ALIGN_END);
	gtk_widget_add_css_class(cancel, "m3-pill-outlined");
	gtk_widget_add_css_class(ok, "m3-pill-primary");
	gtk_box_append(GTK_BOX(btns), cancel);
	gtk_box_append(GTK_BOX(btns), ok);
	gtk_box_append(GTK_BOX(box), c->entry);
	gtk_box_append(GTK_BOX(box), btns);
	gtk_window_set_child(GTK_WINDOW(c->dlg), box);

	g_object_set_data_full(G_OBJECT(c->dlg), "name-ctx", c,
			       name_dlg_ctx_free);
	g_signal_connect(c->entry, "activate", G_CALLBACK(on_name_ok), c);
	g_signal_connect(ok, "clicked", G_CALLBACK(on_name_ok), c);
	g_signal_connect_swapped(cancel, "clicked",
				 G_CALLBACK(gtk_window_destroy), c->dlg);
	gtk_window_present(GTK_WINDOW(c->dlg));
	gtk_widget_grab_focus(c->entry);
}

/* ---------- 2. 通用删除确认对话框 ---------- */

struct del_dlg_ctx {
	GtkWidget		*dlg;
	confirm_dialog_cb	cb;
	void			*data;
	GDestroyNotify		destroy_data;
};

static void del_dlg_ctx_free(gpointer p)
{
	struct del_dlg_ctx *c = p;

	if (c->destroy_data && c->data)
		c->destroy_data(c->data);
	g_free(c);
}

static void on_del_ok(GtkWidget *w, gpointer p)
{
	struct del_dlg_ctx *c = p;

	if (c->cb)
		c->cb(c->data);
	gtk_window_destroy(GTK_WINDOW(c->dlg));
}

void lumi_open_confirm_delete(GtkWindow *parent, const char *title,
			      const char *message, confirm_dialog_cb on_ok,
			      void *data, GDestroyNotify destroy_data)
{
	struct del_dlg_ctx *c = g_new0(struct del_dlg_ctx, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
	GtkWidget *lbl = gtk_label_new(message ? message : "确定要删除吗？");
	GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *cancel = gtk_button_new_with_label("取消");
	GtkWidget *ok = gtk_button_new_with_label("删除");

	c->dlg = gtk_window_new();
	c->cb = on_ok;
	c->data = data;
	c->destroy_data = destroy_data;

	gtk_window_set_title(GTK_WINDOW(c->dlg), title ? title : "确认删除");
	gtk_window_set_transient_for(GTK_WINDOW(c->dlg), parent);
	gtk_window_set_modal(GTK_WINDOW(c->dlg), TRUE);
	gtk_window_set_resizable(GTK_WINDOW(c->dlg), FALSE);
	gtk_widget_add_css_class(c->dlg, "lumigtk-dlg");

	gtk_widget_set_margin_top(box, 18);
	gtk_widget_set_margin_bottom(box, 18);
	gtk_widget_set_margin_start(box, 18);
	gtk_widget_set_margin_end(box, 18);
	gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(lbl), 42);
	gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);

	gtk_widget_set_halign(btns, GTK_ALIGN_END);
	gtk_widget_add_css_class(cancel, "m3-pill-outlined");
	gtk_widget_add_css_class(ok, "m3-pill-danger");
	gtk_box_append(GTK_BOX(btns), cancel);
	gtk_box_append(GTK_BOX(btns), ok);
	gtk_box_append(GTK_BOX(box), lbl);
	gtk_box_append(GTK_BOX(box), btns);
	gtk_window_set_child(GTK_WINDOW(c->dlg), box);

	g_object_set_data_full(G_OBJECT(c->dlg), "del-ctx", c,
			       del_dlg_ctx_free);
	g_signal_connect(ok, "clicked", G_CALLBACK(on_del_ok), c);
	g_signal_connect_swapped(cancel, "clicked",
				 G_CALLBACK(gtk_window_destroy), c->dlg);
	gtk_window_present(GTK_WINDOW(c->dlg));
}

/* ---------- 3. 导入音乐对话框（链接 + 起止裁剪 + 粘贴 + 本地音频） ---------- */

struct imp_dlg_ctx {
	GtkWidget		*dlg;
	GtkWidget		*url_entry;
	GtkWidget		*start_entry;
	GtkWidget		*end_entry;
	GCancellable		*clip_cancel;
	import_dialog_cb	on_url;
	confirm_dialog_cb	on_local;
	void			*data;
};

static void imp_dlg_ctx_free(gpointer p)
{
	struct imp_dlg_ctx *c = p;

	if (c->clip_cancel) {
		g_cancellable_cancel(c->clip_cancel);
		g_object_unref(c->clip_cancel);
	}
	g_free(c);
}

static void on_imp_clip_ready(GObject *src, GAsyncResult *res, gpointer p)
{
	GError *err = NULL;
	char *txt = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(src), res,
						   &err);

	if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
		g_clear_error(&err);
		g_free(txt);
		return;
	}
	g_clear_error(&err);
	if (txt && *txt) {
		struct imp_dlg_ctx *c = p;

		if (GTK_IS_EDITABLE(c->url_entry))
			gtk_editable_set_text(GTK_EDITABLE(c->url_entry), txt);
	}
	g_free(txt);
}

static void on_imp_paste(GtkWidget *btn, gpointer p)
{
	struct imp_dlg_ctx *c = p;
	GdkClipboard *clip = gdk_display_get_clipboard(
		gtk_widget_get_display(c->dlg));

	gdk_clipboard_read_text_async(clip, c->clip_cancel,
				      on_imp_clip_ready, c);
}

static void on_imp_local(GtkWidget *btn, gpointer p)
{
	struct imp_dlg_ctx *c = p;
	confirm_dialog_cb fn = c->on_local;
	void *ud = c->data;

	gtk_window_destroy(GTK_WINDOW(c->dlg));
	if (fn)
		fn(ud);
}

static void on_imp_confirm(GtkWidget *btn, gpointer p)
{
	struct imp_dlg_ctx *c = p;
	const char *url = gtk_editable_get_text(GTK_EDITABLE(c->url_entry));
	double s = parse_trim_seconds(
		gtk_editable_get_text(GTK_EDITABLE(c->start_entry)));
	double e = parse_trim_seconds(
		gtk_editable_get_text(GTK_EDITABLE(c->end_entry)));

	if (c->on_url)
		c->on_url(url, s, e, c->data);
	gtk_window_destroy(GTK_WINDOW(c->dlg));
}

void lumi_open_import_dialog(GtkWindow *parent, import_dialog_cb on_url,
			     confirm_dialog_cb on_pick_local, void *data)
{
	struct imp_dlg_ctx *c = g_new0(struct imp_dlg_ctx, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	GtkWidget *desc = gtk_label_new(
		"支持 B 站、抖音、快手、YouTube、TikTok 视频链接（自动抓取封面与可选字幕）");
	GtkWidget *trim_lbl = gtk_label_new(
		"裁剪区间（选填，留空导入完整音频，如 00:00 至 02:00）");
	GtkWidget *trim_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget *act_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget *paste_btn = gtk_button_new_with_label("粘贴剪贴板");
	GtkWidget *local_btn = gtk_button_new_with_label("选择本地音频");
	GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *cancel = gtk_button_new_with_label("取消");
	GtkWidget *ok = gtk_button_new_with_label("开始导入");

	c->dlg = gtk_window_new();
	c->url_entry = gtk_entry_new();
	c->start_entry = gtk_entry_new();
	c->end_entry = gtk_entry_new();
	c->clip_cancel = g_cancellable_new();
	c->on_url = on_url;
	c->on_local = on_pick_local;
	c->data = data;

	gtk_window_set_title(GTK_WINDOW(c->dlg), "导入音乐");
	gtk_window_set_transient_for(GTK_WINDOW(c->dlg), parent);
	gtk_window_set_modal(GTK_WINDOW(c->dlg), TRUE);
	gtk_window_set_resizable(GTK_WINDOW(c->dlg), FALSE);
	gtk_widget_add_css_class(c->dlg, "lumigtk-dlg");

	gtk_widget_set_margin_top(box, 18);
	gtk_widget_set_margin_bottom(box, 18);
	gtk_widget_set_margin_start(box, 18);
	gtk_widget_set_margin_end(box, 18);
	gtk_widget_set_size_request(box, 440, -1);

	gtk_label_set_xalign(GTK_LABEL(desc), 0.0);
	gtk_widget_add_css_class(desc, "muted");
	gtk_entry_set_placeholder_text(GTK_ENTRY(c->url_entry),
				       "粘贴视频链接或分享口令…");
	gtk_widget_add_css_class(c->url_entry, "m3-search");

	gtk_label_set_xalign(GTK_LABEL(trim_lbl), 0.0);
	gtk_widget_add_css_class(trim_lbl, "muted");
	gtk_entry_set_placeholder_text(GTK_ENTRY(c->start_entry), "开始 00:00");
	gtk_entry_set_placeholder_text(GTK_ENTRY(c->end_entry), "结束 02:00");
	gtk_widget_add_css_class(c->start_entry, "m3-search");
	gtk_widget_add_css_class(c->end_entry, "m3-search");
	gtk_widget_set_hexpand(c->start_entry, TRUE);
	gtk_widget_set_hexpand(c->end_entry, TRUE);
	gtk_box_append(GTK_BOX(trim_row), c->start_entry);
	gtk_box_append(GTK_BOX(trim_row), c->end_entry);

	gtk_widget_add_css_class(paste_btn, "m3-pill-tonal");
	gtk_widget_add_css_class(local_btn, "m3-pill-outlined");
	gtk_widget_set_hexpand(paste_btn, TRUE);
	gtk_widget_set_hexpand(local_btn, TRUE);
	gtk_box_append(GTK_BOX(act_row), paste_btn);
	gtk_box_append(GTK_BOX(act_row), local_btn);

	gtk_widget_set_halign(btns, GTK_ALIGN_END);
	gtk_widget_add_css_class(cancel, "m3-pill-outlined");
	gtk_widget_add_css_class(ok, "m3-pill-primary");
	gtk_box_append(GTK_BOX(btns), cancel);
	gtk_box_append(GTK_BOX(btns), ok);

	gtk_box_append(GTK_BOX(box), desc);
	gtk_box_append(GTK_BOX(box), c->url_entry);
	gtk_box_append(GTK_BOX(box), trim_lbl);
	gtk_box_append(GTK_BOX(box), trim_row);
	gtk_box_append(GTK_BOX(box), act_row);
	gtk_box_append(GTK_BOX(box), btns);
	gtk_window_set_child(GTK_WINDOW(c->dlg), box);

	g_object_set_data_full(G_OBJECT(c->dlg), "imp-ctx", c,
			       imp_dlg_ctx_free);
	g_signal_connect(paste_btn, "clicked", G_CALLBACK(on_imp_paste), c);
	g_signal_connect(local_btn, "clicked", G_CALLBACK(on_imp_local), c);
	g_signal_connect(ok, "clicked", G_CALLBACK(on_imp_confirm), c);
	g_signal_connect(c->url_entry, "activate",
			 G_CALLBACK(on_imp_confirm), c);
	g_signal_connect_swapped(cancel, "clicked",
				 G_CALLBACK(gtk_window_destroy), c->dlg);
	gtk_window_present(GTK_WINDOW(c->dlg));
	gtk_widget_grab_focus(c->url_entry);
}

/* ---------- 4. 歌单内“+ 添加歌曲”带搜索多选弹窗 ---------- */

struct add_trk_ctx {
	GtkWidget		*dlg;
	GtkWidget		*search_entry;
	GtkWidget		*list_box;
	GtkWidget		*ok_btn;
	GPtrArray		*candidates;	/* char * fname */
	GHashTable		*selected;	/* char * fname */
	struct monet_palette	pal;
	add_tracks_cb		cb;
	void			*data;
	GDestroyNotify		destroy_data;
};

static void add_trk_ctx_free(gpointer p)
{
	struct add_trk_ctx *c = p;

	g_ptr_array_unref(c->candidates);
	g_hash_table_unref(c->selected);
	if (c->destroy_data && c->data)
		c->destroy_data(c->data);
	g_free(c);
}

static void add_trk_update_btn(struct add_trk_ctx *c)
{
	char buf[64];

	g_snprintf(buf, sizeof(buf), "添加 (%u)",
		   g_hash_table_size(c->selected));
	gtk_button_set_label(GTK_BUTTON(c->ok_btn), buf);
}

static void on_cand_toggled(GtkCheckButton *cb, gpointer p)
{
	struct add_trk_ctx *c = p;
	const char *fn = g_object_get_data(G_OBJECT(cb), "fname");

	if (!fn)
		return;
	if (gtk_check_button_get_active(cb))
		g_hash_table_add(c->selected, g_strdup(fn));
	else
		g_hash_table_remove(c->selected, fn);
	add_trk_update_btn(c);
}

static void add_trk_rebuild(struct add_trk_ctx *c)
{
	GtkWidget *child;
	const char *raw_q = gtk_editable_get_text(GTK_EDITABLE(c->search_entry));
	char *q = g_utf8_strdown(raw_q ? raw_q : "", -1);
	guint i;

	g_strstrip(q);
	while ((child = gtk_widget_get_first_child(c->list_box)))
		gtk_box_remove(GTK_BOX(c->list_box), child);

	for (i = 0; i < c->candidates->len; ++i) {
		const char *fn = g_ptr_array_index(c->candidates, i);
		char *title = g_strdup(fn);
		char *dot = strrchr(title, '.');
		char *low;

		if (dot)
			*dot = '\0';
		low = g_utf8_strdown(title, -1);
		if (*q && !strstr(low, q)) {
			g_free(low);
			g_free(title);
			continue;
		}
		g_free(low);

		{
			GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
			GtkWidget *chk = gtk_check_button_new();
			char *cov = covers_get_path(fn, NULL);
			GtkWidget *av = lumi_circle_avatar_new(cov, 32, &c->pal);
			GtkWidget *lbl = gtk_label_new(title);

			gtk_check_button_set_active(
				GTK_CHECK_BUTTON(chk),
				g_hash_table_contains(c->selected, fn));
			g_object_set_data_full(G_OBJECT(chk), "fname",
					       g_strdup(fn), g_free);
			g_signal_connect(chk, "toggled",
					 G_CALLBACK(on_cand_toggled), c);
			gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
			gtk_label_set_ellipsize(GTK_LABEL(lbl),
						PANGO_ELLIPSIZE_END);
			gtk_widget_set_hexpand(lbl, TRUE);
			gtk_box_append(GTK_BOX(row), chk);
			gtk_box_append(GTK_BOX(row), av);
			gtk_box_append(GTK_BOX(row), lbl);
			gtk_box_append(GTK_BOX(c->list_box), row);
			g_free(cov);
		}
		g_free(title);
	}
	g_free(q);
}

static void on_add_trk_confirm(GtkWidget *btn, gpointer p)
{
	struct add_trk_ctx *c = p;
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	GHashTableIter it;
	gpointer k;

	g_hash_table_iter_init(&it, c->selected);
	while (g_hash_table_iter_next(&it, &k, NULL))
		g_ptr_array_add(out, g_strdup(k));
	if (c->cb && out->len > 0)
		c->cb(out, c->data);
	g_ptr_array_unref(out);
	gtk_window_destroy(GTK_WINDOW(c->dlg));
}

void lumi_open_add_tracks_dialog(GtkWindow *parent,
				 const struct playlist_item *pl,
				 GPtrArray *all_track_paths,
				 const struct monet_palette *pal,
				 add_tracks_cb on_add, void *data,
				 GDestroyNotify destroy_data)
{
	struct add_trk_ctx *c = g_new0(struct add_trk_ctx, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	GtkWidget *scr = gtk_scrolled_window_new();
	GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *cancel = gtk_button_new_with_label("取消");
	char title[192];
	guint i;

	c->dlg = gtk_window_new();
	c->search_entry = gtk_entry_new();
	c->list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	c->ok_btn = gtk_button_new_with_label("添加 (0)");
	c->candidates = g_ptr_array_new_with_free_func(g_free);
	c->selected = g_hash_table_new_full(g_str_hash, g_str_equal,
					    g_free, NULL);
	c->pal = *pal;
	c->cb = on_add;
	c->data = data;
	c->destroy_data = destroy_data;

	for (i = 0; all_track_paths && i < all_track_paths->len; ++i) {
		char *fn = g_path_get_basename(
			g_ptr_array_index(all_track_paths, i));

		if (!playlists_contains(pl, fn))
			g_ptr_array_add(c->candidates, fn);
		else
			g_free(fn);
	}

	g_snprintf(title, sizeof(title), "添加歌曲到“%s”", pl->name);
	gtk_window_set_title(GTK_WINDOW(c->dlg), title);
	gtk_window_set_transient_for(GTK_WINDOW(c->dlg), parent);
	gtk_window_set_modal(GTK_WINDOW(c->dlg), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(c->dlg), 440, 480);
	gtk_widget_add_css_class(c->dlg, "lumigtk-dlg");

	gtk_widget_set_margin_top(box, 16);
	gtk_widget_set_margin_bottom(box, 16);
	gtk_widget_set_margin_start(box, 16);
	gtk_widget_set_margin_end(box, 16);

	gtk_entry_set_placeholder_text(GTK_ENTRY(c->search_entry),
				       "搜索曲库歌曲…");
	gtk_widget_add_css_class(c->search_entry, "m3-search");
	g_signal_connect_swapped(c->search_entry, "changed",
				 G_CALLBACK(add_trk_rebuild), c);

	gtk_widget_set_vexpand(scr, TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scr), c->list_box);

	gtk_widget_set_halign(btns, GTK_ALIGN_END);
	gtk_widget_add_css_class(cancel, "m3-pill-outlined");
	gtk_widget_add_css_class(c->ok_btn, "m3-pill-primary");
	gtk_box_append(GTK_BOX(btns), cancel);
	gtk_box_append(GTK_BOX(btns), c->ok_btn);

	gtk_box_append(GTK_BOX(box), c->search_entry);
	gtk_box_append(GTK_BOX(box), scr);
	gtk_box_append(GTK_BOX(box), btns);
	gtk_window_set_child(GTK_WINDOW(c->dlg), box);

	g_object_set_data_full(G_OBJECT(c->dlg), "add-trk-ctx", c,
			       add_trk_ctx_free);
	g_signal_connect(c->ok_btn, "clicked",
			 G_CALLBACK(on_add_trk_confirm), c);
	g_signal_connect_swapped(cancel, "clicked",
				 G_CALLBACK(gtk_window_destroy), c->dlg);

	add_trk_rebuild(c);
	gtk_window_present(GTK_WINDOW(c->dlg));
}

/* ---------- 5. 五卡片可滚动 M3 设置窗口 ---------- */

struct settings_win_state {
	GtkWidget			*win;
	struct app_settings		*cfg;
	struct monet_palette		pal;
	struct settings_callbacks	cbs;
	void				*user_data;
	bool				refreshing;
	guint				timer_id;
	guint				alpha_debounce_id;

	GtkWidget *btn_light;
	GtkWidget *btn_dark;
	GtkWidget *swatch_da[MONET_PRESET_COUNT + 1];
	GtkWidget *wp_lbl;
	GtkWidget *btn_crop_wp;
	GtkWidget *btn_clear_wp;
	GtkWidget *alpha_lbl;
	GtkWidget *alpha_scale;
	GtkWidget *sw_cover_monet;

	GtkWidget *sw_blur_bg;
	GtkWidget *sw_vinyl;
	GtkWidget *btn_ring_wavy;
	GtkWidget *btn_ring_plain;

	GtkWidget *sw_autoplay;
	GtkWidget *sw_remember;
	GtkWidget *sleep_lbl;
	GtkWidget *sleep_btns[5];

	GtkWidget *stats_lbl;
	GtkWidget *sw_opt_audio;
	GtkWidget *br_btns[3];
	GtkWidget *opt_box;
	GtkWidget *opt_lbl;
	GtkWidget *opt_bar;
	GtkWidget *btn_clear_cache;

	GtkWidget *btn_cookies;
	GtkWidget *btn_clear_cookies;
	GtkWidget *btn_update_ytdl;
	GtkWidget *sw_audio_reactive;
	GtkWidget *sw_desktop_lyrics;
	GtkWidget *sw_replay_gain;
	GtkWidget *sw_eq;
	GtkWidget *eq_btns[6];
	GtkWidget *cf_btns[4];
};

static struct settings_win_state *g_swin;

static GtkWidget *make_card(const char *title, GtkWidget **out_body)
{
	GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	GtkWidget *hdr = gtk_label_new(title);

	gtk_widget_add_css_class(card, "settings-card");
	gtk_widget_add_css_class(hdr, "settings-card-title");
	gtk_label_set_xalign(GTK_LABEL(hdr), 0.0);
	gtk_box_append(GTK_BOX(card), hdr);
	*out_body = card;
	return card;
}

static GtkWidget *make_switch_row(const char *title, const char *sub,
				  GtkWidget **out_sw)
{
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	GtkWidget *t = gtk_label_new(title);
	GtkWidget *s = gtk_label_new(sub);
	GtkWidget *sw = gtk_switch_new();

	gtk_label_set_xalign(GTK_LABEL(t), 0.0);
	gtk_label_set_xalign(GTK_LABEL(s), 0.0);
	gtk_label_set_wrap(GTK_LABEL(s), TRUE);
	gtk_widget_add_css_class(s, "settings-sub");
	gtk_widget_set_hexpand(col, TRUE);
	gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(col), t);
	gtk_box_append(GTK_BOX(col), s);
	gtk_box_append(GTK_BOX(row), col);
	gtk_box_append(GTK_BOX(row), sw);
	*out_sw = sw;
	return row;
}

static void set_active_class(GtkWidget *w, bool active)
{
	if (active)
		gtk_widget_add_css_class(w, "active");
	else
		gtk_widget_remove_css_class(w, "active");
}

static void swin_draw_swatch(GtkDrawingArea *da, cairo_t *cr, int w, int h,
			     gpointer p)
{
	int idx = GPOINTER_TO_INT(p);
	double cx = w * 0.5, cy = h * 0.5;
	double r = (w < h ? w : h) * 0.5 - 3.0;
	bool active = false;

	if (!g_swin)
		return;
	if (idx < MONET_PRESET_COUNT) {
		int rgb[3];
		struct monet_rgba c;

		monet_preset_rgb(idx, rgb);
		c = monet_swatch_color(rgb, g_swin->cfg->mode == THEME_DARK);
		active = g_swin->cfg->colors[0][0] == rgb[0] &&
			 g_swin->cfg->colors[0][1] == rgb[1] &&
			 g_swin->cfg->colors[0][2] == rgb[2];
		cairo_arc(cr, cx, cy, r - 3.0, 0.0, 6.28318530718);
		cairo_set_source_rgb(cr, c.r, c.g, c.b);
		cairo_fill(cr);
	} else {
		/* 第 6 颗彩虹渐变自定义色盘球 */
		int i;
		bool matched = false;
		cairo_pattern_t *pat;

		for (i = 0; i < MONET_PRESET_COUNT; ++i) {
			int rgb[3];

			monet_preset_rgb(i, rgb);
			if (g_swin->cfg->colors[0][0] == rgb[0] &&
			    g_swin->cfg->colors[0][1] == rgb[1] &&
			    g_swin->cfg->colors[0][2] == rgb[2])
				matched = true;
		}
		active = !matched;
		pat = cairo_pattern_create_linear(0.0, 0.0, w, h);
		cairo_pattern_add_color_stop_rgb(pat, 0.0, 1.0, 0.29, 0.29);
		cairo_pattern_add_color_stop_rgb(pat, 0.25, 1.0, 0.76, 0.03);
		cairo_pattern_add_color_stop_rgb(pat, 0.5, 0.30, 0.69, 0.31);
		cairo_pattern_add_color_stop_rgb(pat, 0.75, 0.0, 0.74, 0.83);
		cairo_pattern_add_color_stop_rgb(pat, 1.0, 0.88, 0.25, 0.98);
		cairo_arc(cr, cx, cy, r - 3.0, 0.0, 6.28318530718);
		cairo_set_source(cr, pat);
		cairo_fill(cr);
		cairo_pattern_destroy(pat);
	}

	if (active) {
		cairo_arc(cr, cx, cy, r, 0.0, 6.28318530718);
		cairo_set_source_rgb(cr, g_swin->pal.primary.r,
				     g_swin->pal.primary.g,
				     g_swin->pal.primary.b);
		cairo_set_line_width(cr, 2.5);
		cairo_stroke(cr);
	}
}

static void on_custom_color_chosen(const int rgb[3], void *unused)
{
	if (!g_swin)
		return;
	memcpy(g_swin->cfg->colors[0], rgb, sizeof(int) * 3);
	if (g_swin->cbs.on_settings_changed)
		g_swin->cbs.on_settings_changed(g_swin->user_data);
}

static void on_swatch_click(GtkGestureClick *g, int n, double x, double y,
			    gpointer p)
{
	int idx = GPOINTER_TO_INT(p);

	if (!g_swin)
		return;
	if (idx < MONET_PRESET_COUNT) {
		monet_preset_rgb(idx, g_swin->cfg->colors[0]);
		if (g_swin->cbs.on_settings_changed)
			g_swin->cbs.on_settings_changed(g_swin->user_data);
	} else {
		lumi_color_picker_open(
			GTK_WINDOW(g_swin->win), g_swin->cfg->colors[0],
			g_swin->cfg->mode == THEME_DARK, &g_swin->pal,
			on_custom_color_chosen, NULL);
	}
}

static void swin_refresh_dynamic_info(void)
{
	struct settings_view_info info = { 0 };
	char buf[192];
	char csz[48];
	static const int mins[5] = { 0, -1, 15, 30, 60 };
	static const int brs[3] = { 128, 192, 256 };
	int i;

	if (!g_swin || !g_swin->cbs.on_query_info)
		return;
	g_swin->cbs.on_query_info(&info, g_swin->user_data);

	g_snprintf(buf, sizeof(buf), "%d 首 · %.1f MB", info.track_count,
		   (double)info.library_bytes / (1024.0 * 1024.0));
	gtk_label_set_text(GTK_LABEL(g_swin->stats_lbl), buf);

	format_size_bytes(info.cache_bytes, csz, sizeof(csz));
	g_snprintf(buf, sizeof(buf), "清缓存 (%s)", csz);
	gtk_button_set_label(GTK_BUTTON(g_swin->btn_clear_cache), buf);

	if (info.sleep_selected_min == -1) {
		gtk_label_set_text(GTK_LABEL(g_swin->sleep_lbl), "播完本首");
	} else if (info.sleep_remaining_sec > 0) {
		g_snprintf(buf, sizeof(buf), "剩余 %02d:%02d",
			   info.sleep_remaining_sec / 60,
			   info.sleep_remaining_sec % 60);
		gtk_label_set_text(GTK_LABEL(g_swin->sleep_lbl), buf);
	} else {
		gtk_label_set_text(GTK_LABEL(g_swin->sleep_lbl), "");
	}
	for (i = 0; i < 5; ++i) {
		bool act = (mins[i] == 0)
			   ? (info.sleep_remaining_sec == 0 &&
			      info.sleep_selected_min == 0)
			   : (mins[i] == -1
				? (info.sleep_selected_min == -1)
				: (info.sleep_remaining_sec > 0 &&
				   info.sleep_selected_min == mins[i]));

		set_active_class(g_swin->sleep_btns[i], act);
	}
	for (i = 0; i < 3; ++i)
		set_active_class(g_swin->br_btns[i],
				 g_swin->cfg->audio_bitrate_kbps == brs[i]);

	gtk_widget_set_visible(g_swin->opt_box,
			       info.opt_running && info.opt_total > 0);
	if (info.opt_running && info.opt_total > 0) {
		double frac = (double)info.opt_done / (double)info.opt_total;

		g_snprintf(buf, sizeof(buf),
			   "正在优化体积 (%d/%d) · 已省 %.1f MB",
			   info.opt_done, info.opt_total,
			   (double)info.opt_bytes_saved / (1024.0 * 1024.0));
		gtk_label_set_text(GTK_LABEL(g_swin->opt_lbl), buf);
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(g_swin->opt_bar),
					      frac);
	}

	gtk_button_set_label(GTK_BUTTON(g_swin->btn_cookies),
			     info.has_cookies ? "更换 cookies.txt"
					      : "导入 cookies.txt");
	gtk_widget_set_visible(g_swin->btn_clear_cookies, info.has_cookies);
	gtk_widget_set_sensitive(g_swin->btn_update_ytdl, !info.updating_ytdl);
	gtk_button_set_label(GTK_BUTTON(g_swin->btn_update_ytdl),
			     info.updating_ytdl ? "正在更新 yt-dlp 组件…"
						: "在线更新 yt-dlp 解析组件");
}

static gboolean swin_timer_cb(gpointer unused)
{
	if (!g_swin)
		return G_SOURCE_REMOVE;
	swin_refresh_dynamic_info();
	return G_SOURCE_CONTINUE;
}

void lumi_settings_window_refresh(const struct app_settings *cfg,
				  const struct monet_palette *pal)
{
	char buf[64];
	int i;

	if (!g_swin)
		return;
	g_swin->pal = *pal;
	g_swin->refreshing = true;

	set_active_class(g_swin->btn_light, cfg->mode == THEME_LIGHT);
	set_active_class(g_swin->btn_dark, cfg->mode == THEME_DARK);
	for (i = 0; i <= MONET_PRESET_COUNT; ++i)
		gtk_widget_queue_draw(g_swin->swatch_da[i]);

	if (cfg->wallpaper && *cfg->wallpaper) {
		char *base = g_path_get_basename(cfg->wallpaper);

		gtk_label_set_text(GTK_LABEL(g_swin->wp_lbl), base);
		g_free(base);
		gtk_widget_set_sensitive(g_swin->btn_crop_wp, TRUE);
		gtk_widget_set_sensitive(g_swin->btn_clear_wp, TRUE);
	} else {
		gtk_label_set_text(GTK_LABEL(g_swin->wp_lbl), "未设置壁纸");
		gtk_widget_set_sensitive(g_swin->btn_crop_wp, FALSE);
		gtk_widget_set_sensitive(g_swin->btn_clear_wp, FALSE);
	}
	g_snprintf(buf, sizeof(buf), "面板不透明度 (%d%%)",
		   (int)(cfg->panel_alpha * 100.0 + 0.5));
	gtk_label_set_text(GTK_LABEL(g_swin->alpha_lbl), buf);
	gtk_range_set_value(GTK_RANGE(g_swin->alpha_scale), cfg->panel_alpha);

	gtk_switch_set_active(GTK_SWITCH(g_swin->sw_cover_monet),
			      cfg->cover_dynamic_color);
	gtk_switch_set_active(GTK_SWITCH(g_swin->sw_blur_bg),
			      cfg->now_playing_blur_bg);
	gtk_switch_set_active(GTK_SWITCH(g_swin->sw_vinyl),
			      cfg->cover_vinyl_spin);
	set_active_class(g_swin->btn_ring_wavy, cfg->wavy_ring_enabled);
	set_active_class(g_swin->btn_ring_plain, !cfg->wavy_ring_enabled);

	gtk_switch_set_active(GTK_SWITCH(g_swin->sw_autoplay),
			      cfg->autoplay_import);
	gtk_switch_set_active(GTK_SWITCH(g_swin->sw_remember),
			      cfg->remember_playback);
	gtk_switch_set_active(GTK_SWITCH(g_swin->sw_opt_audio),
			      cfg->optimize_audio);
	if (g_swin->sw_audio_reactive)
		gtk_switch_set_active(GTK_SWITCH(g_swin->sw_audio_reactive),
				      cfg->audio_reactive);
	if (g_swin->sw_desktop_lyrics)
		gtk_switch_set_active(GTK_SWITCH(g_swin->sw_desktop_lyrics),
				      cfg->desktop_lyrics);
	if (g_swin->sw_replay_gain)
		gtk_switch_set_active(GTK_SWITCH(g_swin->sw_replay_gain),
				      cfg->replay_gain);
	if (g_swin->sw_eq)
		gtk_switch_set_active(GTK_SWITCH(g_swin->sw_eq),
				      cfg->eq_enabled);
	for (i = 0; i < 6; ++i) {
		if (g_swin->eq_btns[i])
			set_active_class(g_swin->eq_btns[i],
					 cfg->eq_enabled &&
					 cfg->eq_preset == i);
	}
	{
		static const int cfs[4] = { 0, 600, 1500, 3000 };

		for (i = 0; i < 4; ++i) {
			if (g_swin->cf_btns[i])
				set_active_class(g_swin->cf_btns[i],
						 cfg->crossfade_ms == cfs[i]);
		}
	}

	g_swin->refreshing = false;
	swin_refresh_dynamic_info();
}

static void swin_notify(void)
{
	if (g_swin && !g_swin->refreshing && g_swin->cbs.on_settings_changed)
		g_swin->cbs.on_settings_changed(g_swin->user_data);
}

static gboolean on_sw_audio_reactive(GtkSwitch *sw, gboolean state, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->audio_reactive = state != FALSE;
		if (g_swin->cbs.on_audio_reactive_toggle)
			g_swin->cbs.on_audio_reactive_toggle(
				state != FALSE, g_swin->user_data);
	}
	return FALSE;
}

static gboolean on_sw_desktop_lyrics(GtkSwitch *sw, gboolean state, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->desktop_lyrics = state != FALSE;
		if (g_swin->cbs.on_desktop_lyrics_toggle)
			g_swin->cbs.on_desktop_lyrics_toggle(
				state != FALSE, g_swin->user_data);
	}
	return FALSE;
}

static gboolean on_sw_replay_gain(GtkSwitch *sw, gboolean state, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->replay_gain = state != FALSE;
		if (g_swin->cbs.on_replay_gain_toggle)
			g_swin->cbs.on_replay_gain_toggle(
				state != FALSE, g_swin->user_data);
	}
	return FALSE;
}

static gboolean on_sw_eq(GtkSwitch *sw, gboolean state, gpointer u)
{
	int i;

	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->eq_enabled = state != FALSE;
		for (i = 0; i < 6; ++i)
			if (g_swin->eq_btns[i])
				set_active_class(g_swin->eq_btns[i],
						 g_swin->cfg->eq_enabled &&
						 g_swin->cfg->eq_preset == i);
		if (g_swin->cbs.on_eq_changed)
			g_swin->cbs.on_eq_changed(g_swin->cfg->eq_enabled,
						  g_swin->cfg->eq_preset,
						  g_swin->cfg->eq_bands,
						  g_swin->user_data);
	}
	return FALSE;
}

static void on_eq_preset_btn(GtkWidget *b, gpointer p)
{
	int pr = GPOINTER_TO_INT(p);
	int i;

	if (!g_swin)
		return;
	g_swin->cfg->eq_enabled = true;
	g_swin->cfg->eq_preset = pr;
	settings_eq_preset_gains(pr, g_swin->cfg->eq_bands);
	g_swin->refreshing = true;
	if (g_swin->sw_eq)
		gtk_switch_set_active(GTK_SWITCH(g_swin->sw_eq), TRUE);
	g_swin->refreshing = false;
	for (i = 0; i < 6; ++i)
		if (g_swin->eq_btns[i])
			set_active_class(g_swin->eq_btns[i], i == pr);
	if (g_swin->cbs.on_eq_changed)
		g_swin->cbs.on_eq_changed(true, pr, g_swin->cfg->eq_bands,
					  g_swin->user_data);
}

static void on_eco_poster_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_export_stats_poster)
		g_swin->cbs.on_export_stats_poster(GTK_WINDOW(g_swin->win),
						   g_swin->user_data);
}

static void on_imp_folder_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_import_folder)
		g_swin->cbs.on_import_folder(GTK_WINDOW(g_swin->win),
					     g_swin->user_data);
}

static void on_cf_btn(GtkWidget *b, gpointer p)
{
	int ms = GPOINTER_TO_INT(p);
	static const int cfs[4] = { 0, 600, 1500, 3000 };
	int i;

	if (!g_swin)
		return;
	g_swin->cfg->crossfade_ms = ms;
	for (i = 0; i < 4; ++i)
		if (g_swin->cf_btns[i])
			set_active_class(g_swin->cf_btns[i], cfs[i] == ms);
	if (g_swin->cbs.on_crossfade_changed)
		g_swin->cbs.on_crossfade_changed(ms, g_swin->user_data);
}

static void on_eco_stats_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_open_stats)
		g_swin->cbs.on_open_stats(GTK_WINDOW(g_swin->win),
					  g_swin->user_data);
}

static void on_eco_mini_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_toggle_mini_mode)
		g_swin->cbs.on_toggle_mini_mode(g_swin->user_data);
}

static void on_eco_sync_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_open_lan_sync)
		g_swin->cbs.on_open_lan_sync(GTK_WINDOW(g_swin->win),
					     g_swin->user_data);
}

static void on_eco_exp_bak_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_export_backup)
		g_swin->cbs.on_export_backup(GTK_WINDOW(g_swin->win),
					     g_swin->user_data);
}

static void on_eco_imp_bak_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_import_backup)
		g_swin->cbs.on_import_backup(GTK_WINDOW(g_swin->win),
					     g_swin->user_data);
}

static void on_eco_upd_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_check_update)
		g_swin->cbs.on_check_update(g_swin->user_data);
}

static void on_set_light(GtkWidget *b, gpointer u)
{
	if (g_swin) { g_swin->cfg->mode = THEME_LIGHT; swin_notify(); }
}

static void on_set_dark(GtkWidget *b, gpointer u)
{
	if (g_swin) { g_swin->cfg->mode = THEME_DARK; swin_notify(); }
}

static gboolean on_alpha_debounce_fire(gpointer unused)
{
	if (!g_swin)
		return G_SOURCE_REMOVE;
	g_swin->alpha_debounce_id = 0;
	swin_notify();
	return G_SOURCE_REMOVE;
}

static void on_alpha_val(GtkRange *r, gpointer u)
{
	char buf[32];

	if (!g_swin || g_swin->refreshing)
		return;
	g_swin->cfg->panel_alpha = gtk_range_get_value(r);
	g_snprintf(buf, sizeof(buf), "%d%%",
		   (int)llround(g_swin->cfg->panel_alpha * 100.0));
	gtk_label_set_text(GTK_LABEL(g_swin->alpha_lbl), buf);
	if (g_swin->alpha_debounce_id)
		g_source_remove(g_swin->alpha_debounce_id);
	g_swin->alpha_debounce_id = g_timeout_add(
		150, on_alpha_debounce_fire, NULL);
}

static gboolean on_sw_cover_monet(GtkSwitch *s, gboolean v, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->cover_dynamic_color = v;
		swin_notify();
	}
	return FALSE;
}

static gboolean on_sw_blur(GtkSwitch *s, gboolean v, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->now_playing_blur_bg = v;
		swin_notify();
	}
	return FALSE;
}

static gboolean on_sw_vinyl(GtkSwitch *s, gboolean v, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->cover_vinyl_spin = v;
		swin_notify();
	}
	return FALSE;
}

static void on_ring_wavy(GtkWidget *b, gpointer u)
{
	if (g_swin) { g_swin->cfg->wavy_ring_enabled = true; swin_notify(); }
}

static void on_ring_plain(GtkWidget *b, gpointer u)
{
	if (g_swin) { g_swin->cfg->wavy_ring_enabled = false; swin_notify(); }
}

static gboolean on_sw_autoplay(GtkSwitch *s, gboolean v, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->autoplay_import = v;
		swin_notify();
	}
	return FALSE;
}

static gboolean on_sw_remember(GtkSwitch *s, gboolean v, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->remember_playback = v;
		swin_notify();
	}
	return FALSE;
}

static gboolean on_sw_opt(GtkSwitch *s, gboolean v, gpointer u)
{
	if (g_swin && !g_swin->refreshing) {
		g_swin->cfg->optimize_audio = v;
		if (g_swin->cbs.on_optimize_toggle)
			g_swin->cbs.on_optimize_toggle(v, g_swin->user_data);
		swin_notify();
	}
	return FALSE;
}

static void on_sleep_btn(GtkWidget *b, gpointer p)
{
	if (g_swin && g_swin->cbs.on_sleep_timer)
		g_swin->cbs.on_sleep_timer(GPOINTER_TO_INT(p),
					   g_swin->user_data);
	swin_refresh_dynamic_info();
}

static void on_br_btn(GtkWidget *b, gpointer p)
{
	int kbps = GPOINTER_TO_INT(p);

	if (!g_swin)
		return;
	g_swin->cfg->audio_bitrate_kbps = kbps;
	if (g_swin->cbs.on_bitrate_changed)
		g_swin->cbs.on_bitrate_changed(kbps, g_swin->user_data);
	swin_notify();
}

static void on_pick_wp_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_pick_wallpaper)
		g_swin->cbs.on_pick_wallpaper(GTK_WINDOW(g_swin->win),
					      g_swin->user_data);
}

static void on_crop_wp_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_crop_wallpaper)
		g_swin->cbs.on_crop_wallpaper(GTK_WINDOW(g_swin->win),
					      g_swin->user_data);
}

static void on_clear_wp_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_clear_wallpaper)
		g_swin->cbs.on_clear_wallpaper(g_swin->user_data);
}

static void on_imp_local_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_import_local)
		g_swin->cbs.on_import_local(GTK_WINDOW(g_swin->win),
					    g_swin->user_data);
}

static void on_open_dir_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_open_audio_dir)
		g_swin->cbs.on_open_audio_dir(g_swin->user_data);
}

static void on_clear_cache_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_clear_cache)
		g_swin->cbs.on_clear_cache(g_swin->user_data);
	swin_refresh_dynamic_info();
}

static void on_imp_cookies_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_import_cookies)
		g_swin->cbs.on_import_cookies(GTK_WINDOW(g_swin->win),
					      g_swin->user_data);
}

static void on_clear_cookies_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_clear_cookies)
		g_swin->cbs.on_clear_cookies(g_swin->user_data);
	swin_refresh_dynamic_info();
}

static void on_upd_ytdl_btn(GtkWidget *b, gpointer u)
{
	if (g_swin && g_swin->cbs.on_update_ytdl)
		g_swin->cbs.on_update_ytdl(g_swin->user_data);
	swin_refresh_dynamic_info();
}

static void on_swin_destroy(GtkWidget *w, gpointer u)
{
	if (!g_swin)
		return;
	if (g_swin->alpha_debounce_id) {
		g_source_remove(g_swin->alpha_debounce_id);
		g_swin->alpha_debounce_id = 0;
		swin_notify();
	}
	if (g_swin->timer_id)
		g_source_remove(g_swin->timer_id);
	g_free(g_swin);
	g_swin = NULL;
}

void lumi_settings_window_close(void)
{
	if (g_swin && g_swin->win)
		gtk_window_destroy(GTK_WINDOW(g_swin->win));
}

void lumi_settings_window_open(GtkWindow *parent, struct app_settings *cfg,
			       const struct monet_palette *pal,
			       const struct settings_callbacks *cbs,
			       void *data)
{
	static const int sleep_mins[5] = { 0, -1, 15, 30, 60 };
	static const char *const sleep_lbls[5] = {
		"关闭", "播完本首", "15分", "30分", "60分"
	};
	static const int br_vals[3] = { 128, 192, 256 };
	static const char *const br_lbls[3] = {
		"128k 省空间", "192k 均衡", "256k 高音质",
	};
	GtkWidget *scr, *root, *card, *row, *pick_wp, *imp_loc, *open_dir;
	GtkWidget *dir_lbl, *lic1, *lic2;
	char *adir;
	int i;

	if (g_swin && g_swin->win) {
		gtk_window_present(GTK_WINDOW(g_swin->win));
		return;
	}
	g_swin = g_new0(struct settings_win_state, 1);
	g_swin->cfg = cfg;
	g_swin->pal = *pal;
	g_swin->cbs = *cbs;
	g_swin->user_data = data;

	g_swin->win = gtk_window_new();
	gtk_window_set_title(GTK_WINDOW(g_swin->win), "外观与播放设置");
	gtk_window_set_transient_for(GTK_WINDOW(g_swin->win), parent);
	gtk_window_set_default_size(GTK_WINDOW(g_swin->win), 500, 660);
	gtk_widget_add_css_class(g_swin->win, "lumigtk-dlg");
	g_signal_connect(g_swin->win, "destroy",
			 G_CALLBACK(on_swin_destroy), NULL);

	scr = gtk_scrolled_window_new();
	root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
	gtk_widget_set_margin_top(root, 16);
	gtk_widget_set_margin_bottom(root, 20);
	gtk_widget_set_margin_start(root, 16);
	gtk_widget_set_margin_end(root, 16);

	/* 卡片 1：外观与 Monet 动态配色 */
	gtk_box_append(GTK_BOX(root), make_card("外观与 Monet 动态配色", &card));
	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	g_swin->btn_light = gtk_button_new_with_label("浅色");
	g_swin->btn_dark = gtk_button_new_with_label("深色");
	gtk_widget_add_css_class(g_swin->btn_light, "m3-pill-outlined");
	gtk_widget_add_css_class(g_swin->btn_dark, "m3-pill-outlined");
	gtk_widget_set_hexpand(g_swin->btn_light, TRUE);
	gtk_widget_set_hexpand(g_swin->btn_dark, TRUE);
	g_signal_connect(g_swin->btn_light, "clicked",
			 G_CALLBACK(on_set_light), NULL);
	g_signal_connect(g_swin->btn_dark, "clicked",
			 G_CALLBACK(on_set_dark), NULL);
	gtk_box_append(GTK_BOX(row), g_swin->btn_light);
	gtk_box_append(GTK_BOX(row), g_swin->btn_dark);
	gtk_box_append(GTK_BOX(card), row);

	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
	for (i = 0; i <= MONET_PRESET_COUNT; ++i) {
		GtkWidget *da = gtk_drawing_area_new();
		GtkGesture *clk = gtk_gesture_click_new();

		gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(da), 38);
		gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(da), 38);
		gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(da),
					       swin_draw_swatch,
					       GINT_TO_POINTER(i), NULL);
		g_signal_connect(clk, "pressed", G_CALLBACK(on_swatch_click),
				 GINT_TO_POINTER(i));
		gtk_widget_add_controller(da, GTK_EVENT_CONTROLLER(clk));
		g_swin->swatch_da[i] = da;
		gtk_box_append(GTK_BOX(row), da);
	}
	gtk_box_append(GTK_BOX(card), row);

	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	g_swin->wp_lbl = gtk_label_new("未设置壁纸");
	gtk_label_set_xalign(GTK_LABEL(g_swin->wp_lbl), 0.0);
	gtk_label_set_ellipsize(GTK_LABEL(g_swin->wp_lbl), PANGO_ELLIPSIZE_MIDDLE);
	gtk_widget_set_hexpand(g_swin->wp_lbl, TRUE);
	gtk_widget_add_css_class(g_swin->wp_lbl, "muted");
	pick_wp = gtk_button_new_with_label("选择壁纸");
	g_swin->btn_crop_wp = gtk_button_new_with_label("裁剪");
	g_swin->btn_clear_wp = gtk_button_new_with_label("清除");
	gtk_widget_add_css_class(pick_wp, "m3-pill-primary");
	gtk_widget_add_css_class(g_swin->btn_crop_wp, "m3-pill-outlined");
	gtk_widget_add_css_class(g_swin->btn_clear_wp, "m3-pill-outlined");
	g_signal_connect(pick_wp, "clicked", G_CALLBACK(on_pick_wp_btn), NULL);
	g_signal_connect(g_swin->btn_crop_wp, "clicked",
			 G_CALLBACK(on_crop_wp_btn), NULL);
	g_signal_connect(g_swin->btn_clear_wp, "clicked",
			 G_CALLBACK(on_clear_wp_btn), NULL);
	gtk_box_append(GTK_BOX(row), g_swin->wp_lbl);
	gtk_box_append(GTK_BOX(row), pick_wp);
	gtk_box_append(GTK_BOX(row), g_swin->btn_crop_wp);
	gtk_box_append(GTK_BOX(row), g_swin->btn_clear_wp);
	gtk_box_append(GTK_BOX(card), row);

	g_swin->alpha_lbl = gtk_label_new("面板不透明度 (88%)");
	gtk_label_set_xalign(GTK_LABEL(g_swin->alpha_lbl), 0.0);
	g_swin->alpha_scale = gtk_scale_new_with_range(
		GTK_ORIENTATION_HORIZONTAL, 0.30, 1.00, 0.01);
	gtk_scale_set_draw_value(GTK_SCALE(g_swin->alpha_scale), FALSE);
	g_signal_connect(g_swin->alpha_scale, "value-changed",
			 G_CALLBACK(on_alpha_val), NULL);
	gtk_box_append(GTK_BOX(card), g_swin->alpha_lbl);
	gtk_box_append(GTK_BOX(card), g_swin->alpha_scale);

	gtk_box_append(GTK_BOX(card),
		       make_switch_row("随封面自动 Monet 取色",
				       "仅在歌曲播放页随封面动态变色，不影响曲库主页配色",
				       &g_swin->sw_cover_monet));
	g_signal_connect(g_swin->sw_cover_monet, "state-set",
			 G_CALLBACK(on_sw_cover_monet), NULL);

	/* 卡片 2：全屏播放页与动效 */
	gtk_box_append(GTK_BOX(root), make_card("全屏播放页与动效", &card));
	gtk_box_append(GTK_BOX(card),
		       make_switch_row("封面氛围模糊背景",
				       "在全屏播放页将当前歌曲封面柔化为沉浸光晕底图",
				       &g_swin->sw_blur_bg));
	gtk_box_append(GTK_BOX(card),
		       make_switch_row("圆形封面唱片旋转",
				       "播放时大圆形封面缓慢旋转，暂停时平滑停住",
				       &g_swin->sw_vinyl));
	g_signal_connect(g_swin->sw_blur_bg, "state-set",
			 G_CALLBACK(on_sw_blur), NULL);
	g_signal_connect(g_swin->sw_vinyl, "state-set",
			 G_CALLBACK(on_sw_vinyl), NULL);
	gtk_box_append(GTK_BOX(card),
		       make_switch_row("实时音频能量律动",
				       "按实时音轨能量包络驱动极坐标波浪振幅，零录音权限",
				       &g_swin->sw_audio_reactive));
	gtk_box_append(GTK_BOX(card),
		       make_switch_row("桌面悬浮歌词条",
				       "独立无框双语歌词条，动态跟随当前曲目配色",
				       &g_swin->sw_desktop_lyrics));
	g_signal_connect(g_swin->sw_audio_reactive, "state-set",
			 G_CALLBACK(on_sw_audio_reactive), NULL);
	g_signal_connect(g_swin->sw_desktop_lyrics, "state-set",
			 G_CALLBACK(on_sw_desktop_lyrics), NULL);

	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	g_swin->btn_ring_wavy = gtk_button_new_with_label("动态波浪进度环");
	g_swin->btn_ring_plain = gtk_button_new_with_label("极简圆环");
	gtk_widget_add_css_class(g_swin->btn_ring_wavy, "m3-pill-outlined");
	gtk_widget_add_css_class(g_swin->btn_ring_plain, "m3-pill-outlined");
	gtk_widget_set_hexpand(g_swin->btn_ring_wavy, TRUE);
	gtk_widget_set_hexpand(g_swin->btn_ring_plain, TRUE);
	g_signal_connect(g_swin->btn_ring_wavy, "clicked",
			 G_CALLBACK(on_ring_wavy), NULL);
	g_signal_connect(g_swin->btn_ring_plain, "clicked",
			 G_CALLBACK(on_ring_plain), NULL);
	gtk_box_append(GTK_BOX(row), g_swin->btn_ring_wavy);
	gtk_box_append(GTK_BOX(row), g_swin->btn_ring_plain);
	gtk_box_append(GTK_BOX(card), row);

	/* 卡片 3：播放体验 */
	gtk_box_append(GTK_BOX(root), make_card("播放体验", &card));
	gtk_box_append(GTK_BOX(card),
		       make_switch_row("导入后自动播放",
				       "视频转码或本地导入完成后立即播放",
				       &g_swin->sw_autoplay));
	gtk_box_append(GTK_BOX(card),
		       make_switch_row("记住上次播放位置",
				       "重启软件时自动定位到上次聆听的曲目与进度",
				       &g_swin->sw_remember));
	g_signal_connect(g_swin->sw_autoplay, "state-set",
			 G_CALLBACK(on_sw_autoplay), NULL);
	g_signal_connect(g_swin->sw_remember, "state-set",
			 G_CALLBACK(on_sw_remember), NULL);
	gtk_box_append(GTK_BOX(card),
		       make_switch_row("响度均衡 (ReplayGain)",
				       "自动平滑不同视频平台导入曲目的音量差异",
				       &g_swin->sw_replay_gain));
	g_signal_connect(g_swin->sw_replay_gain, "state-set",
			 G_CALLBACK(on_sw_replay_gain), NULL);
	gtk_box_append(GTK_BOX(card),
		       make_switch_row("原生 5 段均衡器 (EQ)",
				       "基于 GStreamer 音频滤镜链，预设切换即时生效",
				       &g_swin->sw_eq));
	g_signal_connect(g_swin->sw_eq, "state-set",
			 G_CALLBACK(on_sw_eq), NULL);
	{
		static const char *const eq_lbls[6] = {
			"原声", "流行", "人声", "重低音", "ACG", "深夜"
		};

		row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
		for (i = 0; i < 6; ++i) {
			GtkWidget *b = gtk_button_new_with_label(eq_lbls[i]);

			gtk_widget_add_css_class(b, "m3-pill-outlined");
			gtk_widget_set_hexpand(b, TRUE);
			g_signal_connect(b, "clicked",
					 G_CALLBACK(on_eq_preset_btn),
					 GINT_TO_POINTER(i));
			g_swin->eq_btns[i] = b;
			gtk_box_append(GTK_BOX(row), b);
		}
		gtk_box_append(GTK_BOX(card), row);
	}
	{
		static const char *const cf_lbls[4] = {
			"淡入关闭", "0.6秒", "1.5秒", "3.0秒"
		};
		static const int cf_vals[4] = { 0, 600, 1500, 3000 };

		row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		for (i = 0; i < 4; ++i) {
			GtkWidget *b = gtk_button_new_with_label(cf_lbls[i]);

			gtk_widget_add_css_class(b, "m3-pill-outlined");
			gtk_widget_set_hexpand(b, TRUE);
			g_signal_connect(b, "clicked", G_CALLBACK(on_cf_btn),
					 GINT_TO_POINTER(cf_vals[i]));
			g_swin->cf_btns[i] = b;
			gtk_box_append(GTK_BOX(row), b);
		}
		gtk_box_append(GTK_BOX(card), row);
	}

	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	{
		GtkWidget *sl = gtk_label_new("睡眠定时关闭");

		gtk_label_set_xalign(GTK_LABEL(sl), 0.0);
		gtk_widget_set_hexpand(sl, TRUE);
		g_swin->sleep_lbl = gtk_label_new("");
		gtk_widget_add_css_class(g_swin->sleep_lbl, "mono");
		gtk_box_append(GTK_BOX(row), sl);
		gtk_box_append(GTK_BOX(row), g_swin->sleep_lbl);
	}
	gtk_box_append(GTK_BOX(card), row);

	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	for (i = 0; i < 5; ++i) {
		GtkWidget *b = gtk_button_new_with_label(sleep_lbls[i]);

		gtk_widget_add_css_class(b, "m3-pill-outlined");
		gtk_widget_set_hexpand(b, TRUE);
		g_signal_connect(b, "clicked", G_CALLBACK(on_sleep_btn),
				 GINT_TO_POINTER(sleep_mins[i]));
		g_swin->sleep_btns[i] = b;
		gtk_box_append(GTK_BOX(row), b);
	}
	gtk_box_append(GTK_BOX(card), row);

	/* 卡片 4：本地曲库与存储 */
	gtk_box_append(GTK_BOX(root), make_card("本地曲库与存储", &card));
	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	{
		GtkWidget *sl = gtk_label_new("当前曲库统计");

		gtk_label_set_xalign(GTK_LABEL(sl), 0.0);
		gtk_widget_set_hexpand(sl, TRUE);
		g_swin->stats_lbl = gtk_label_new("0 首 · 0.0 MB");
		gtk_widget_add_css_class(g_swin->stats_lbl, "mono");
		gtk_box_append(GTK_BOX(row), sl);
		gtk_box_append(GTK_BOX(row), g_swin->stats_lbl);
	}
	gtk_box_append(GTK_BOX(card), row);

	adir = audio_dir();
	dir_lbl = gtk_label_new(adir);
	gtk_label_set_xalign(GTK_LABEL(dir_lbl), 0.0);
	gtk_label_set_ellipsize(GTK_LABEL(dir_lbl), PANGO_ELLIPSIZE_MIDDLE);
	gtk_widget_add_css_class(dir_lbl, "muted");
	gtk_box_append(GTK_BOX(card), dir_lbl);
	g_free(adir);

	gtk_box_append(GTK_BOX(card),
		       make_switch_row("自动优化曲库体积",
				       "将大体积无损自动转码为高兼容 M4A（已优化曲目不重复处理）",
				       &g_swin->sw_opt_audio));
	g_signal_connect(g_swin->sw_opt_audio, "state-set",
			 G_CALLBACK(on_sw_opt), NULL);

	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	for (i = 0; i < 3; ++i) {
		GtkWidget *b = gtk_button_new_with_label(br_lbls[i]);

		gtk_widget_add_css_class(b, "m3-pill-outlined");
		gtk_widget_set_hexpand(b, TRUE);
		g_signal_connect(b, "clicked", G_CALLBACK(on_br_btn),
				 GINT_TO_POINTER(br_vals[i]));
		g_swin->br_btns[i] = b;
		gtk_box_append(GTK_BOX(row), b);
	}
	gtk_box_append(GTK_BOX(card), row);

	g_swin->opt_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	g_swin->opt_lbl = gtk_label_new("");
	gtk_label_set_xalign(GTK_LABEL(g_swin->opt_lbl), 0.0);
	gtk_widget_add_css_class(g_swin->opt_lbl, "muted");
	g_swin->opt_bar = gtk_progress_bar_new();
	gtk_box_append(GTK_BOX(g_swin->opt_box), g_swin->opt_lbl);
	gtk_box_append(GTK_BOX(g_swin->opt_box), g_swin->opt_bar);
	gtk_widget_set_visible(g_swin->opt_box, FALSE);
	gtk_box_append(GTK_BOX(card), g_swin->opt_box);

	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	imp_loc = gtk_button_new_with_label("导入本地音频");
	{
		GtkWidget *imp_dir = gtk_button_new_with_label("整夹扫描导入");

		gtk_widget_add_css_class(imp_loc, "m3-pill-tonal");
		gtk_widget_add_css_class(imp_dir, "m3-pill-tonal");
		gtk_widget_set_hexpand(imp_loc, TRUE);
		gtk_widget_set_hexpand(imp_dir, TRUE);
		g_signal_connect(imp_loc, "clicked",
				 G_CALLBACK(on_imp_local_btn), NULL);
		g_signal_connect(imp_dir, "clicked",
				 G_CALLBACK(on_imp_folder_btn), NULL);
		gtk_box_append(GTK_BOX(row), imp_loc);
		gtk_box_append(GTK_BOX(row), imp_dir);
	}
	gtk_box_append(GTK_BOX(card), row);

	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	open_dir = gtk_button_new_with_label("打开目录");
	g_swin->btn_clear_cache = gtk_button_new_with_label("清缓存 (0 B)");
	gtk_widget_add_css_class(open_dir, "m3-pill-outlined");
	gtk_widget_add_css_class(g_swin->btn_clear_cache, "m3-pill-outlined");
	gtk_widget_set_hexpand(open_dir, TRUE);
	gtk_widget_set_hexpand(g_swin->btn_clear_cache, TRUE);
	g_signal_connect(open_dir, "clicked", G_CALLBACK(on_open_dir_btn), NULL);
	g_signal_connect(g_swin->btn_clear_cache, "clicked",
			 G_CALLBACK(on_clear_cache_btn), NULL);
	gtk_box_append(GTK_BOX(row), open_dir);
	gtk_box_append(GTK_BOX(row), g_swin->btn_clear_cache);
	gtk_box_append(GTK_BOX(card), row);

	/* 卡片 5：解析组件与 Cookies */
	gtk_box_append(GTK_BOX(root), make_card("解析组件与 Cookies", &card));
	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	g_swin->btn_cookies = gtk_button_new_with_label("导入 cookies.txt");
	g_swin->btn_clear_cookies = gtk_button_new_with_label("清除");
	gtk_widget_add_css_class(g_swin->btn_cookies, "m3-pill-tonal");
	gtk_widget_add_css_class(g_swin->btn_clear_cookies, "m3-pill-outlined");
	gtk_widget_set_hexpand(g_swin->btn_cookies, TRUE);
	g_signal_connect(g_swin->btn_cookies, "clicked",
			 G_CALLBACK(on_imp_cookies_btn), NULL);
	g_signal_connect(g_swin->btn_clear_cookies, "clicked",
			 G_CALLBACK(on_clear_cookies_btn), NULL);
	gtk_box_append(GTK_BOX(row), g_swin->btn_cookies);
	gtk_box_append(GTK_BOX(row), g_swin->btn_clear_cookies);
	gtk_box_append(GTK_BOX(card), row);

	g_swin->btn_update_ytdl = gtk_button_new_with_label(
		"在线更新 yt-dlp 解析组件");
	gtk_widget_add_css_class(g_swin->btn_update_ytdl, "m3-pill-outlined");
	g_signal_connect(g_swin->btn_update_ytdl, "clicked",
			 G_CALLBACK(on_upd_ytdl_btn), NULL);
	gtk_box_append(GTK_BOX(card), g_swin->btn_update_ytdl);

	/* 卡片 6：跨端生态、统计与维护 */
	gtk_box_append(GTK_BOX(root), make_card("跨端生态、统计与维护", &card));
	{
		GtkWidget *r1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		GtkWidget *r2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		GtkWidget *b_st = gtk_button_new_with_label("听歌足迹");
		GtkWidget *b_po = gtk_button_new_with_label("足迹海报");
		GtkWidget *b_mi = gtk_button_new_with_label("迷你模式");
		GtkWidget *b_sy = gtk_button_new_with_label("局域网同步");
		GtkWidget *b_ex = gtk_button_new_with_label("导出备份");
		GtkWidget *b_im = gtk_button_new_with_label("恢复备份");
		GtkWidget *b_up = gtk_button_new_with_label("检查更新");

		gtk_widget_add_css_class(b_st, "m3-pill-tonal");
		gtk_widget_add_css_class(b_po, "m3-pill-tonal");
		gtk_widget_add_css_class(b_mi, "m3-pill-outlined");
		gtk_widget_add_css_class(b_sy, "m3-pill-tonal");
		gtk_widget_add_css_class(b_ex, "m3-pill-outlined");
		gtk_widget_add_css_class(b_im, "m3-pill-outlined");
		gtk_widget_add_css_class(b_up, "m3-pill-tonal");
		gtk_widget_set_hexpand(b_st, TRUE);
		gtk_widget_set_hexpand(b_po, TRUE);
		gtk_widget_set_hexpand(b_mi, TRUE);
		gtk_widget_set_hexpand(b_sy, TRUE);
		gtk_widget_set_hexpand(b_ex, TRUE);
		gtk_widget_set_hexpand(b_im, TRUE);
		gtk_widget_set_hexpand(b_up, TRUE);
		g_signal_connect(b_st, "clicked", G_CALLBACK(on_eco_stats_btn),
				 NULL);
		g_signal_connect(b_po, "clicked", G_CALLBACK(on_eco_poster_btn),
				 NULL);
		g_signal_connect(b_mi, "clicked", G_CALLBACK(on_eco_mini_btn),
				 NULL);
		g_signal_connect(b_sy, "clicked", G_CALLBACK(on_eco_sync_btn),
				 NULL);
		g_signal_connect(b_ex, "clicked",
				 G_CALLBACK(on_eco_exp_bak_btn), NULL);
		g_signal_connect(b_im, "clicked",
				 G_CALLBACK(on_eco_imp_bak_btn), NULL);
		g_signal_connect(b_up, "clicked", G_CALLBACK(on_eco_upd_btn),
				 NULL);
		gtk_box_append(GTK_BOX(r1), b_st);
		gtk_box_append(GTK_BOX(r1), b_po);
		gtk_box_append(GTK_BOX(r1), b_mi);
		gtk_box_append(GTK_BOX(r1), b_sy);
		gtk_box_append(GTK_BOX(r2), b_ex);
		gtk_box_append(GTK_BOX(r2), b_im);
		gtk_box_append(GTK_BOX(r2), b_up);
		gtk_box_append(GTK_BOX(card), r1);
		gtk_box_append(GTK_BOX(card), r2);
	}

	/* 底部授权声明 */
	lic1 = gtk_label_new("GPL-3.0-only授权许可证");
	lic2 = gtk_label_new("版权归 linus trevian 所有");
	gtk_widget_add_css_class(lic1, "muted");
	gtk_widget_add_css_class(lic2, "muted");
	gtk_box_append(GTK_BOX(root), lic1);
	gtk_box_append(GTK_BOX(root), lic2);

	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scr), root);
	gtk_window_set_child(GTK_WINDOW(g_swin->win), scr);

	lumi_settings_window_refresh(cfg, pal);
	g_swin->timer_id = g_timeout_add_seconds(1, swin_timer_cb, NULL);
	gtk_window_present(GTK_WINDOW(g_swin->win));
}


/* ---------- 可视化图片位置调整与裁剪弹窗（GTK4 + Cairo） ---------- */

struct crop_dlg_ctx {
	GtkWidget	*win;
	GtkWidget	*da;
	GtkWidget	*zoom_scale;
	GtkWidget	*zoom_lbl;
	cairo_surface_t	*surf;
	int		iw;
	int		ih;
	double		aspect;
	bool		circle_guide;
	double		zoom;
	double		pan_x;
	double		pan_y;
	double		drag_orig_x;
	double		drag_orig_y;
	crop_dialog_cb	cb;
	void		*user_data;
	GDestroyNotify	destroy_data;
};

static void crop_ctx_box(const struct crop_dlg_ctx *c, int w, int h,
			 double *bx, double *by, double *bw, double *bh)
{
	double max_w = (double)w - 36.0;
	double max_h = (double)h - 28.0;

	if (max_w < 32.0)
		max_w = 32.0;
	if (max_h < 32.0)
		max_h = 32.0;
	if (max_w / max_h >= c->aspect) {
		*bh = max_h;
		*bw = *bh * c->aspect;
	} else {
		*bw = max_w;
		*bh = *bw / c->aspect;
	}
	*bx = ((double)w - *bw) * 0.5;
	*by = ((double)h - *bh) * 0.5;
}

static void crop_ctx_clamp(struct crop_dlg_ctx *c, int w, int h)
{
	double bx, by, bw, bh, base_sc, dw, dh, max_x, max_y;

	crop_ctx_box(c, w, h, &bx, &by, &bw, &bh);
	base_sc = (bw / c->iw > bh / c->ih) ? (bw / c->iw) : (bh / c->ih);
	dw = c->iw * base_sc * c->zoom;
	dh = c->ih * base_sc * c->zoom;
	max_x = (dw - bw) * 0.5;
	max_y = (dh - bh) * 0.5;
	if (max_x < 0.0)
		max_x = 0.0;
	if (max_y < 0.0)
		max_y = 0.0;
	if (c->pan_x < -max_x)
		c->pan_x = -max_x;
	if (c->pan_x > max_x)
		c->pan_x = max_x;
	if (c->pan_y < -max_y)
		c->pan_y = -max_y;
	if (c->pan_y > max_y)
		c->pan_y = max_y;
}

static void crop_draw_cb(GtkDrawingArea *da, cairo_t *cr, int w, int h,
			 gpointer p)
{
	struct crop_dlg_ctx *c = p;
	double bx, by, bw, bh, base_sc, sc, dw, dh, ix, iy;
	int k;

	(void)da;
	crop_ctx_clamp(c, w, h);
	crop_ctx_box(c, w, h, &bx, &by, &bw, &bh);
	base_sc = (bw / c->iw > bh / c->ih) ? (bw / c->iw) : (bh / c->ih);
	sc = base_sc * c->zoom;
	dw = c->iw * sc;
	dh = c->ih * sc;
	ix = bx + (bw - dw) * 0.5 + c->pan_x;
	iy = by + (bh - dh) * 0.5 + c->pan_y;

	cairo_set_source_rgb(cr, 0.09, 0.09, 0.11);
	cairo_paint(cr);

	if (c->surf) {
		cairo_save(cr);
		cairo_translate(cr, ix, iy);
		cairo_scale(cr, sc, sc);
		cairo_set_source_surface(cr, c->surf, 0.0, 0.0);
		cairo_pattern_set_filter(cairo_get_source(cr),
					 CAIRO_FILTER_BILINEAR);
		cairo_paint(cr);
		cairo_restore(cr);
	}

	/* 取景框四周半透明暗色遮罩 */
	cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.56);
	cairo_rectangle(cr, 0, 0, w, by);
	cairo_rectangle(cr, 0, by + bh, w, h - (by + bh));
	cairo_rectangle(cr, 0, by, bx, bh);
	cairo_rectangle(cr, bx + bw, by, w - (bx + bw), bh);
	cairo_fill(cr);

	/* 九宫格辅助线 */
	cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.25);
	cairo_set_line_width(cr, 1.0);
	for (k = 1; k <= 2; ++k) {
		cairo_move_to(cr, bx + bw * k / 3.0, by);
		cairo_line_to(cr, bx + bw * k / 3.0, by + bh);
		cairo_move_to(cr, bx, by + bh * k / 3.0);
		cairo_line_to(cr, bx + bw, by + bh * k / 3.0);
	}
	cairo_stroke(cr);

	cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.92);
	cairo_set_line_width(cr, 2.0);
	cairo_rectangle(cr, bx, by, bw, bh);
	cairo_stroke(cr);

	if (c->circle_guide) {
		double r = (bw < bh ? bw : bh) * 0.5;

		cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.58);
		cairo_set_line_width(cr, 1.6);
		cairo_arc(cr, bx + bw * 0.5, by + bh * 0.5, r,
			  0.0, 6.28318530718);
		cairo_stroke(cr);
	}
}

static void on_crop_drag_begin(GtkGestureDrag *g, double sx, double sy,
			       gpointer p)
{
	struct crop_dlg_ctx *c = p;

	(void)g;
	(void)sx;
	(void)sy;
	c->drag_orig_x = c->pan_x;
	c->drag_orig_y = c->pan_y;
}

static void on_crop_drag_update(GtkGestureDrag *g, double ox, double oy,
				gpointer p)
{
	struct crop_dlg_ctx *c = p;

	(void)g;
	c->pan_x = c->drag_orig_x + ox;
	c->pan_y = c->drag_orig_y + oy;
	gtk_widget_queue_draw(c->da);
}

static gboolean on_crop_scroll(GtkEventControllerScroll *ctrl, double dx,
			       double dy, gpointer p)
{
	struct crop_dlg_ctx *c = p;
	double nz = c->zoom - dy * 0.15;

	(void)ctrl;
	(void)dx;
	if (nz < 1.0)
		nz = 1.0;
	if (nz > 4.0)
		nz = 4.0;
	c->zoom = nz;
	gtk_range_set_value(GTK_RANGE(c->zoom_scale), nz);
	gtk_widget_queue_draw(c->da);
	return TRUE;
}

static void on_crop_zoom_changed(GtkRange *r, gpointer p)
{
	struct crop_dlg_ctx *c = p;
	char buf[24];

	c->zoom = gtk_range_get_value(r);
	g_snprintf(buf, sizeof(buf), "%.2fx", c->zoom);
	gtk_label_set_text(GTK_LABEL(c->zoom_lbl), buf);
	gtk_widget_queue_draw(c->da);
}

static void on_crop_reset(GtkWidget *b, gpointer p)
{
	struct crop_dlg_ctx *c = p;

	(void)b;
	c->zoom = 1.0;
	c->pan_x = 0.0;
	c->pan_y = 0.0;
	gtk_range_set_value(GTK_RANGE(c->zoom_scale), 1.0);
	gtk_widget_queue_draw(c->da);
}

static void on_crop_apply(GtkWidget *b, gpointer p)
{
	struct crop_dlg_ctx *c = p;
	int w = gtk_widget_get_width(c->da);
	int h = gtk_widget_get_height(c->da);
	double bx, by, bw, bh, base_sc, dw, dh, ix, iy;
	float cx = 0.0f, cy = 0.0f, cw = 1.0f, ch = 1.0f;

	(void)b;
	if (w < 32)
		w = 480;
	if (h < 32)
		h = 340;
	crop_ctx_clamp(c, w, h);
	crop_ctx_box(c, w, h, &bx, &by, &bw, &bh);
	base_sc = (bw / c->iw > bh / c->ih) ? (bw / c->iw) : (bh / c->ih);
	dw = c->iw * base_sc * c->zoom;
	dh = c->ih * base_sc * c->zoom;
	ix = bx + (bw - dw) * 0.5 + c->pan_x;
	iy = by + (bh - dh) * 0.5 + c->pan_y;
	if (dw > 1.0 && dh > 1.0) {
		cx = (float)((bx - ix) / dw);
		cy = (float)((by - iy) / dh);
		cw = (float)(bw / dw);
		ch = (float)(bh / dh);
		if (cx < 0.0f)
			cx = 0.0f;
		if (cy < 0.0f)
			cy = 0.0f;
		if (cw > 1.0f - cx)
			cw = 1.0f - cx;
		if (ch > 1.0f - cy)
			ch = 1.0f - cy;
	}
	if (c->cb)
		c->cb(cx, cy, cw, ch, c->user_data);
	gtk_window_destroy(GTK_WINDOW(c->win));
}

static void on_crop_destroy(GtkWidget *w, gpointer p)
{
	struct crop_dlg_ctx *c = p;

	(void)w;
	if (c->surf)
		cairo_surface_destroy(c->surf);
	if (c->destroy_data && c->user_data)
		c->destroy_data(c->user_data);
	g_free(c);
}

static cairo_surface_t *pixbuf_to_cairo_argb(GdkPixbuf *pb)
{
	int w = gdk_pixbuf_get_width(pb);
	int h = gdk_pixbuf_get_height(pb);
	int nch = gdk_pixbuf_get_n_channels(pb);
	int rstr = gdk_pixbuf_get_rowstride(pb);
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
							w, h);
	unsigned char *dst = cairo_image_surface_get_data(s);
	int dstr = cairo_image_surface_get_stride(s);
	int y, x;

	for (y = 0; y < h; ++y) {
		const guchar *sr = src + y * rstr;
		uint32_t *dr = (uint32_t *)(void *)(dst + y * dstr);

		for (x = 0; x < w; ++x) {
			uint32_t r = sr[x * nch + 0];
			uint32_t g = sr[x * nch + 1];
			uint32_t b = sr[x * nch + 2];
			uint32_t a = nch >= 4 ? sr[x * nch + 3] : 255U;

			if (a < 255U) {
				r = (r * a + 127U) / 255U;
				g = (g * a + 127U) / 255U;
				b = (b * a + 127U) / 255U;
			}
			dr[x] = (a << 24) | (r << 16) | (g << 8) | b;
		}
	}
	cairo_surface_mark_dirty(s);
	return s;
}

void lumi_open_crop_dialog(GtkWindow *parent, const char *title,
			   const char *img_path, float target_aspect,
			   bool circle_guide, crop_dialog_cb on_ok,
			   void *data, GDestroyNotify destroy_data)
{
	GdkPixbuf *pb;
	struct crop_dlg_ctx *c;
	GtkWidget *root, *hint, *zrow, *zl, *brow, *b_rst, *b_can, *b_ok;
	GtkGesture *drag;
	GtkEventController *scr;

	if (!img_path || !*img_path) {
		if (destroy_data && data)
			destroy_data(data);
		return;
	}
	pb = gdk_pixbuf_new_from_file_at_scale(img_path, 1024, 1024, TRUE,
					       NULL);
	if (!pb) {
		if (on_ok)
			on_ok(0.0f, 0.0f, 1.0f, 1.0f, data);
		if (destroy_data && data)
			destroy_data(data);
		return;
	}

	c = g_new0(struct crop_dlg_ctx, 1);
	c->surf = pixbuf_to_cairo_argb(pb);
	c->iw = gdk_pixbuf_get_width(pb);
	c->ih = gdk_pixbuf_get_height(pb);
	g_object_unref(pb);
	c->aspect = target_aspect > 0.1f ? target_aspect : 1.0f;
	c->circle_guide = circle_guide;
	c->zoom = 1.0;
	c->cb = on_ok;
	c->user_data = data;
	c->destroy_data = destroy_data;

	c->win = gtk_window_new();
	gtk_window_set_title(GTK_WINDOW(c->win),
			     title ? title : "调整图片位置与裁剪");
	gtk_window_set_transient_for(GTK_WINDOW(c->win), parent);
	gtk_window_set_modal(GTK_WINDOW(c->win), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(c->win), 560, 520);
	gtk_widget_add_css_class(c->win, "lumigtk-dlg");
	g_signal_connect(c->win, "destroy", G_CALLBACK(on_crop_destroy), c);

	root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_widget_set_margin_top(root, 16);
	gtk_widget_set_margin_bottom(root, 16);
	gtk_widget_set_margin_start(root, 18);
	gtk_widget_set_margin_end(root, 18);

	hint = gtk_label_new("拖动图片调整取景位置，滚动滚轮或滑动下方缩放条放大细节");
	gtk_label_set_xalign(GTK_LABEL(hint), 0.0);
	gtk_widget_add_css_class(hint, "muted");
	gtk_box_append(GTK_BOX(root), hint);

	c->da = gtk_drawing_area_new();
	gtk_widget_set_vexpand(c->da, TRUE);
	gtk_widget_set_hexpand(c->da, TRUE);
	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(c->da), 500);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(c->da), 340);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(c->da), crop_draw_cb,
				       c, NULL);
	gtk_widget_set_cursor_from_name(c->da, "grab");

	drag = gtk_gesture_drag_new();
	g_signal_connect(drag, "drag-begin", G_CALLBACK(on_crop_drag_begin), c);
	g_signal_connect(drag, "drag-update", G_CALLBACK(on_crop_drag_update),
			 c);
	gtk_widget_add_controller(c->da, GTK_EVENT_CONTROLLER(drag));

	scr = gtk_event_controller_scroll_new(
		GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
	g_signal_connect(scr, "scroll", G_CALLBACK(on_crop_scroll), c);
	gtk_widget_add_controller(c->da, scr);
	gtk_box_append(GTK_BOX(root), c->da);

	zrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	zl = gtk_label_new("缩放");
	gtk_widget_add_css_class(zl, "muted");
	c->zoom_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,
						 1.0, 4.0, 0.02);
	gtk_scale_set_draw_value(GTK_SCALE(c->zoom_scale), FALSE);
	gtk_widget_set_hexpand(c->zoom_scale, TRUE);
	c->zoom_lbl = gtk_label_new("1.00x");
	gtk_widget_add_css_class(c->zoom_lbl, "mono");
	g_signal_connect(c->zoom_scale, "value-changed",
			 G_CALLBACK(on_crop_zoom_changed), c);
	gtk_box_append(GTK_BOX(zrow), zl);
	gtk_box_append(GTK_BOX(zrow), c->zoom_scale);
	gtk_box_append(GTK_BOX(zrow), c->zoom_lbl);
	gtk_box_append(GTK_BOX(root), zrow);

	brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	b_rst = gtk_button_new_with_label("重置居中");
	b_can = gtk_button_new_with_label("取消");
	b_ok = gtk_button_new_with_label("应用裁剪");
	gtk_widget_add_css_class(b_rst, "m3-pill-outlined");
	gtk_widget_add_css_class(b_can, "m3-pill-outlined");
	gtk_widget_add_css_class(b_ok, "m3-pill-primary");
	gtk_widget_set_hexpand(b_rst, FALSE);
	{
		GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

		gtk_widget_set_hexpand(sp, TRUE);
		gtk_box_append(GTK_BOX(brow), b_rst);
		gtk_box_append(GTK_BOX(brow), sp);
		gtk_box_append(GTK_BOX(brow), b_can);
		gtk_box_append(GTK_BOX(brow), b_ok);
	}
	g_signal_connect(b_rst, "clicked", G_CALLBACK(on_crop_reset), c);
	g_signal_connect_swapped(b_can, "clicked",
				 G_CALLBACK(gtk_window_destroy), c->win);
	g_signal_connect(b_ok, "clicked", G_CALLBACK(on_crop_apply), c);
	gtk_box_append(GTK_BOX(root), brow);

	gtk_window_set_child(GTK_WINDOW(c->win), root);
	gtk_window_present(GTK_WINDOW(c->win));
}

/* ---------- 更新检查详情与可展开 Release Notes 弹窗 ---------- */

static void on_upd_open_site(GtkWidget *btn, gpointer p)
{
	const char *url = p;
	GtkWidget *win = GTK_WIDGET(gtk_widget_get_root(btn));
	GtkUriLauncher *launcher;

	if (!url || !*url)
		return;
	launcher = gtk_uri_launcher_new(url);
	gtk_uri_launcher_launch(launcher,
				GTK_IS_WINDOW(win) ? GTK_WINDOW(win) : NULL,
				NULL, NULL, NULL);
	g_object_unref(launcher);
}

void lumi_open_update_dialog(GtkWindow *parent, bool has_update,
			     const char *latest_ver, const char *release_title,
			     const char *summary, const char *release_notes,
			     const char *download_url)
{
	GtkWidget *win = gtk_window_new();
	GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	GtkWidget *hdr;
	GtkWidget *sub;
	GtkWidget *exp;
	GtkWidget *scr;
	GtkWidget *tv;
	GtkTextBuffer *buf;
	GtkWidget *brow;
	GtkWidget *b_close;
	char tbuf[192];

	gtk_window_set_title(GTK_WINDOW(win),
			     has_update ? "发现 LumiGTK 新版本" : "检查更新");
	gtk_window_set_transient_for(GTK_WINDOW(win), parent);
	gtk_window_set_modal(GTK_WINDOW(win), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(win),
				    has_update ? 560 : 440,
				    has_update ? 480 : 168);
	gtk_widget_add_css_class(win, "lumigtk-dlg");

	gtk_widget_set_margin_top(root, 18);
	gtk_widget_set_margin_bottom(root, 18);
	gtk_widget_set_margin_start(root, 20);
	gtk_widget_set_margin_end(root, 20);

	if (has_update)
		g_snprintf(tbuf, sizeof(tbuf), "发现新版本 %s",
			   (release_title && *release_title) ? release_title
							     : latest_ver);
	else
		g_snprintf(tbuf, sizeof(tbuf), "当前已是最新版本 v%s",
			   APP_VERSION);
	hdr = gtk_label_new(tbuf);
	gtk_label_set_xalign(GTK_LABEL(hdr), 0.0);
	gtk_widget_add_css_class(hdr, "page-title");
	gtk_box_append(GTK_BOX(root), hdr);

	sub = gtk_label_new(summary ? summary : "");
	gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
	gtk_label_set_wrap(GTK_LABEL(sub), TRUE);
	gtk_widget_add_css_class(sub, "muted");
	gtk_box_append(GTK_BOX(root), sub);

	if (has_update) {
		exp = gtk_expander_new("本次更新内容说明（点击可展开 / 收起）");
		gtk_expander_set_expanded(GTK_EXPANDER(exp), TRUE);
		gtk_widget_set_vexpand(exp, TRUE);

		scr = gtk_scrolled_window_new();
		gtk_widget_set_vexpand(scr, TRUE);
		gtk_widget_set_size_request(scr, -1, 260);
		tv = gtk_text_view_new();
		gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
		gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(tv), FALSE);
		gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv),
					    GTK_WRAP_WORD_CHAR);
		gtk_text_view_set_top_margin(GTK_TEXT_VIEW(tv), 10);
		gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(tv), 10);
		gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), 12);
		gtk_text_view_set_right_margin(GTK_TEXT_VIEW(tv), 12);
		buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
		gtk_text_buffer_set_text(
			buf,
			(release_notes && *release_notes)
				? release_notes
				: "暂无详细更新说明，可前往官方服务器查看完整发布记录。",
			-1);
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scr), tv);
		gtk_expander_set_child(GTK_EXPANDER(exp), scr);
		gtk_box_append(GTK_BOX(root), exp);
	}

	brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_widget_set_halign(brow, GTK_ALIGN_END);
	if (download_url && *download_url) {
		GtkWidget *b_web = gtk_button_new_with_label(
			has_update ? "前往官方服务器下载更新" : "访问官方下载页");
		char *u_copy = g_strdup(download_url);

		gtk_widget_add_css_class(
			b_web, has_update ? "m3-pill-primary"
					  : "m3-pill-outlined");
		g_object_set_data_full(G_OBJECT(win), "upd-url", u_copy, g_free);
		g_signal_connect(b_web, "clicked", G_CALLBACK(on_upd_open_site),
				 u_copy);
		gtk_box_append(GTK_BOX(brow), b_web);
	}
	b_close = gtk_button_new_with_label("关闭");
	gtk_widget_add_css_class(b_close, "m3-pill-outlined");
	g_signal_connect_swapped(b_close, "clicked",
				 G_CALLBACK(gtk_window_destroy), win);
	gtk_box_append(GTK_BOX(brow), b_close);
	gtk_box_append(GTK_BOX(root), brow);

	gtk_window_set_child(GTK_WINDOW(win), root);
	gtk_window_present(GTK_WINDOW(win));
}

/* ---------- 应用内多行 .lrc 歌词编辑器 ---------- */

struct lrc_editor_ctx {
	GtkWidget	*win;
	GtkWidget	*tv;
	name_dialog_cb	cb;
	void		*user_data;
	GDestroyNotify	destroy_data;
};

static void on_lrc_ed_destroy(GtkWidget *w, gpointer p)
{
	struct lrc_editor_ctx *c = p;

	if (c->destroy_data && c->user_data)
		c->destroy_data(c->user_data);
	g_free(c);
}

static void on_lrc_ed_save(GtkWidget *b, gpointer p)
{
	struct lrc_editor_ctx *c = p;
	GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->tv));
	GtkTextIter s, e;
	char *text;

	gtk_text_buffer_get_bounds(buf, &s, &e);
	text = gtk_text_buffer_get_text(buf, &s, &e, FALSE);
	if (c->cb)
		c->cb(text ? text : "", c->user_data);
	g_free(text);
	gtk_window_destroy(GTK_WINDOW(c->win));
}

void lumi_open_lyrics_editor(GtkWindow *parent, const char *track_title,
			     const char *init_text, name_dialog_cb on_save,
			     void *data, GDestroyNotify destroy_data)
{
	struct lrc_editor_ctx *c = g_new0(struct lrc_editor_ctx, 1);
	GtkWidget *root, *hdr, *scr, *brow, *b_cancel, *b_save;
	GtkTextBuffer *buf;
	char *title;

	c->cb = on_save;
	c->user_data = data;
	c->destroy_data = destroy_data;

	c->win = gtk_window_new();
	title = g_strdup_printf("编辑同步歌词 - %s",
				(track_title && *track_title) ? track_title
							      : "当前曲目");
	gtk_window_set_title(GTK_WINDOW(c->win), title);
	g_free(title);
	gtk_window_set_transient_for(GTK_WINDOW(c->win), parent);
	gtk_window_set_modal(GTK_WINDOW(c->win), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(c->win), 580, 480);
	gtk_widget_add_css_class(c->win, "lumigtk-dlg");
	g_signal_connect(c->win, "destroy", G_CALLBACK(on_lrc_ed_destroy), c);

	root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_widget_set_margin_top(root, 16);
	gtk_widget_set_margin_bottom(root, 16);
	gtk_widget_set_margin_start(root, 16);
	gtk_widget_set_margin_end(root, 16);

	hdr = gtk_label_new("支持标准 [mm:ss.xx] 与 ELRC <mm:ss.xx> 逐字时间戳");
	gtk_label_set_xalign(GTK_LABEL(hdr), 0.0);
	gtk_widget_add_css_class(hdr, "muted");
	gtk_box_append(GTK_BOX(root), hdr);

	scr = gtk_scrolled_window_new();
	gtk_widget_set_vexpand(scr, TRUE);
	c->tv = gtk_text_view_new();
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(c->tv), GTK_WRAP_WORD_CHAR);
	gtk_text_view_set_monospace(GTK_TEXT_VIEW(c->tv), TRUE);
	gtk_text_view_set_top_margin(GTK_TEXT_VIEW(c->tv), 10);
	gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(c->tv), 10);
	gtk_text_view_set_left_margin(GTK_TEXT_VIEW(c->tv), 12);
	gtk_text_view_set_right_margin(GTK_TEXT_VIEW(c->tv), 12);
	buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->tv));
	gtk_text_buffer_set_text(buf, init_text ? init_text : "", -1);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scr), c->tv);
	gtk_box_append(GTK_BOX(root), scr);

	brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_widget_set_halign(brow, GTK_ALIGN_END);
	b_cancel = gtk_button_new_with_label("取消");
	b_save = gtk_button_new_with_label("保存歌词");
	gtk_widget_add_css_class(b_cancel, "m3-pill-outlined");
	gtk_widget_add_css_class(b_save, "m3-pill-primary");
	g_signal_connect_swapped(b_cancel, "clicked",
				 G_CALLBACK(gtk_window_destroy), c->win);
	g_signal_connect(b_save, "clicked", G_CALLBACK(on_lrc_ed_save), c);
	gtk_box_append(GTK_BOX(brow), b_cancel);
	gtk_box_append(GTK_BOX(brow), b_save);
	gtk_box_append(GTK_BOX(root), brow);

	gtk_window_set_child(GTK_WINDOW(c->win), root);
	gtk_window_present(GTK_WINDOW(c->win));
}
