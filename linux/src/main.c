/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * LumiGTK Linux v1.4.4 (GTK4 + GStreamer + Cairo)：
 * - 三大封面入口首页（歌单 / 收藏 / 曲库）+ 平滑页面过渡；
 * - 完整歌单体系、我的收藏、每曲圆形封面头像、实时搜索 (Ctrl+F)、纯随机洗牌队列；
 * - 全屏沉浸播放页（自底向上平滑滑入、大圆形唱片旋转封面 + M3 动态极坐标波浪环、
 *   完整封面柔焦氛围背景、严格隔离的封面 Monet 取色、无框居中滚动歌词、内置倍速胶囊）；
 * - 全部动画由 GtkWidgetTickCallback 跟随显示器原生刷新率，暂停空闲 0% CPU。
 */
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "audio_fx.h"
#include "audio_opt.h"
#include "backup.h"
#include "common.h"
#include "covers.h"
#include "desktop_ext.h"
#include "dialogs_gtk.h"
#include "importer.h"
#include "lyrics.h"
#include "meta.h"
#include "monet.h"
#include "mpris.h"
#include "player.h"
#include "playlists.h"
#include "poster.h"
#include "queue.h"
#include "settings.h"
#include "sync.h"
#include "widgets.h"

enum app_page {
	PAGE_HOME = 0,
	PAGE_PLAYLISTS = 1,
	PAGE_PLAYLIST_DETAIL = 2,
	PAGE_FAVORITES = 3,
	PAGE_LIBRARY = 4,
};

struct app_state {
	GtkWidget		*window;
	GtkWidget		*root_stack;	/* main vs now_playing */
	GtkWidget		*wp_backdrop;
	GtkWidget		*btn_left;	/* 首页=LumiGTK设置，子页=返回 */
	GtkWidget		*btn_import;
	GtkWidget		*page_stack;
	GtkWidget		*home_box;
	GtkWidget		*playlists_box;
	GtkWidget		*pl_detail_box;
	GtkWidget		*favorites_box;
	GtkWidget		*library_box;
	GtkWidget		*search_entry;
	GtkWidget		*fav_search_entry;

	/* 无框底部播放栏 */
	GtkWidget		*bot_avatar;
	GtkWidget		*bot_title;
	GtkWidget		*bot_sub;
	GtkWidget		*bot_time;
	GtkWidget		*bot_scrubber;
	GtkWidget		*bot_play_btn;
	GtkWidget		*bot_play_ic;
	GtkWidget		*bot_mode_btn;
	GtkWidget		*bot_vol_scale;
	GtkWidget		*bot_imp_bar;

	/* 全屏沉浸播放页（独立 .np-root 配色隔离） */
	GtkWidget		*np_overlay;
	GtkWidget		*np_backdrop;
	GtkWidget		*np_stage_box;
	GtkWidget		*np_polar;
	GtkWidget		*np_lyrics_scr;
	GtkWidget		*np_lyrics_box;
	GtkWidget		*np_title;
	GtkWidget		*np_fav_btn;
	GtkWidget		*np_speed_btn;
	GtkWidget		*np_lyrics_btn;
	GtkWidget		*np_ab_a_btn;
	GtkWidget		*np_ab_b_btn;
	GtkWidget		*np_ab_trim_btn;
	GtkWidget		*np_poster_btn;
	GtkWidget		*np_edit_lrc_btn;
	GtkWidget		*lib_smart_btn;
	GtkWidget		*lib_multi_btn;
	GtkWidget		*lib_batch_bar;
	GtkWidget		*np_scrubber;
	GtkWidget		*np_pos_lbl;
	GtkWidget		*np_dur_lbl;
	GtkWidget		*np_play_btn;
	GtkWidget		*np_play_ic;
	GtkWidget		*np_mode_btn;
	GtkWidget		*np_vol_scale;

	struct app_settings	cfg;
	struct monet_palette	pal;
	struct monet_palette	np_pal;
	bool			has_cover_seed;
	int			cover_seed[3];
	struct play_queue	queue;
	struct playlist_store	playlists;
	struct favorites_store	favorites;
	struct lyrics_doc	lyrics;
	int			last_lyric_idx;
	int			last_bot_lyric_idx;
	int64_t			lyric_manual_until_us;
	guint			lyric_resume_timer_id;
	bool			show_lyrics;
	bool			fetching_lyrics;

	GPtrArray		*tracks;	/* char * 完整路径 */
	char			*playing;
	enum app_page		page;
	char			*active_pl_id;
	bool			np_open;
	bool			importing;
	bool			updating_ytdl;
	bool			dragging_seek;
	double			drag_frac;
	bool			vol_updating;
	int			sleep_rem_sec;
	int			sleep_sel_min;
	bool			sleep_after_current;
	guint			sleep_timer_id;
	int64_t			ab_a_ms;
	int64_t			ab_b_ms;
	int			smart_filter;
	bool			multi_mode;
	GHashTable		*multi_sel;
	GPtrArray		*batch_lrc_queue;
	int			last_elrc_split;
	guint			progress_timer_id;
	GCancellable		*win_cancel;
	bool			closing;
	uint64_t		np_visual_req_id;
	uint64_t		cached_lib_bytes;
	uint64_t		cached_cache_bytes;
	int64_t			last_stats_us;
	bool			stats_scanning;
	char			last_time_combo[40];
	char			last_np_pos[16];
	char			last_np_dur[16];
	int			opt_done;
	int			opt_total;
	uint64_t		opt_bytes_saved;
	int64_t			last_saved_pos_ns;
	char			*status_text;
	GtkApplication		*gapp;
	bool			mini_mode;
	char			**batch_urls;
	int			batch_count;
	int			batch_cursor;
	double			fade_elapsed_ms;
	bool			fade_active;
	double			stat_accum_sec;
	bool			stat_play_counted;
	char			*stat_track_fname;
	int64_t			last_tick_us;
};

static struct app_state app;

static const char *const mode_labels[4] = {
	"顺序播放", "列表循环", "单曲循环", "随机播放",
};

static void rebuild_current_view(void);
static void update_now_playing_visuals(void);
static void play_track_path(const char *path, int64_t start_ns, bool paused);
static void open_settings_dialog(void);
static void on_open_import_clicked(GtkWidget *w, gpointer u);
static void trigger_stats_scan_async(bool force);
static gboolean on_progress_tick(gpointer unused);
static void sync_progress_timer(void);
static void sync_float_lyrics_now(int64_t pos_ns);

static char *title_of_path(const char *path)
{
	char *base = g_path_get_basename(path);
	char *dot = strrchr(base, '.');

	if (dot)
		*dot = '\0';
	return base;
}

static char *fname_of_path(const char *path)
{
	return path ? g_path_get_basename(path) : g_strdup("");
}

static const char *find_track_by_fname(const char *fname)
{
	guint i;

	if (!fname || !*fname)
		return NULL;
	for (i = 0; i < app.tracks->len; ++i) {
		const char *p = g_ptr_array_index(app.tracks, i);
		const char *slash = strrchr(p, '/');
		const char *base = slash ? slash + 1 : p;

		if (strcmp(base, fname) == 0)
			return p;
	}
	return NULL;
}

static int find_playlist_idx(const char *id)
{
	guint i;

	if (!id || !*id || !app.playlists.items)
		return -1;
	for (i = 0; i < app.playlists.items->len; ++i) {
		struct playlist_item *pl = g_ptr_array_index(app.playlists.items,
							     i);

		if (strcmp(pl->id, id) == 0)
			return (int)i;
	}
	return -1;
}

static void set_status(const char *msg)
{
	g_free(app.status_text);
	app.status_text = g_strdup(msg ? msg : "");
	if (app.bot_sub && app.lyrics.count == 0)
		gtk_label_set_text(GTK_LABEL(app.bot_sub), app.status_text);
}

static void format_mmss(char *buf, size_t cap, int64_t ns)
{
	int64_t s = ns > 0 ? ns / 1000000000LL : 0;

	g_snprintf(buf, cap, "%02d:%02d", (int)(s / 60), (int)(s % 60));
}

/* ---------- 曲库扫描与自定义顺序 ---------- */

struct order_sort_ctx {
	GHashTable *rank;
};

static int cmp_track_order(gconstpointer a, gconstpointer b, gpointer data)
{
	struct order_sort_ctx *c = data;
	const char *pa = *(char *const *)a;
	const char *pb = *(char *const *)b;
	const char *ba = strrchr(pa, '/') ? strrchr(pa, '/') + 1 : pa;
	const char *bb = strrchr(pb, '/') ? strrchr(pb, '/') + 1 : pb;
	gpointer ra = g_hash_table_lookup(c->rank, ba);
	gpointer rb = g_hash_table_lookup(c->rank, bb);
	int ia = ra ? GPOINTER_TO_INT(ra) : G_MAXINT;
	int ib = rb ? GPOINTER_TO_INT(rb) : G_MAXINT;

	if (ia != ib)
		return ia < ib ? -1 : 1;
	return g_ascii_strcasecmp(ba, bb);
}

static void scan_library(void)
{
	char *dir = audio_dir();
	GDir *d = g_dir_open(dir, 0, NULL);
	const char *name;
	GPtrArray *order = track_order_load();
	GHashTable *rank = g_hash_table_new(g_str_hash, g_str_equal);
	struct order_sort_ctx sctx = { .rank = rank };
	guint i;

	for (i = 0; i < order->len; ++i)
		g_hash_table_insert(rank, g_ptr_array_index(order, i),
				    GINT_TO_POINTER((int)i + 1));

	g_ptr_array_set_size(app.tracks, 0);
	if (d) {
		while ((name = g_dir_read_name(d))) {
			if (is_supported_audio(name))
				g_ptr_array_add(app.tracks,
						g_build_filename(dir, name,
								 NULL));
		}
		g_dir_close(d);
	}
	g_ptr_array_sort_with_data(app.tracks, cmp_track_order, &sctx);
	g_hash_table_unref(rank);
	g_ptr_array_unref(order);
	g_free(dir);
}

static void save_current_library_order(void)
{
	GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
	guint i;

	for (i = 0; i < app.tracks->len; ++i)
		g_ptr_array_add(names, fname_of_path(
					       g_ptr_array_index(app.tracks, i)));
	track_order_save(names);
	g_ptr_array_unref(names);
}

static void sync_queue_to_library(void)
{
	queue_set_tracks(&app.queue, (const char *const *)app.tracks->pdata,
			 (int)app.tracks->len);
}

/* ---------- 配色与外观刷新（主界面与全屏播放页严格隔离） ---------- */

static void apply_theme_and_backdrop(void)
{
	bool dark = app.cfg.mode == THEME_DARK;

	settings_apply(&app.cfg, &app.pal);
	settings_apply_now_playing(&app.cfg,
				   app.has_cover_seed ? app.cover_seed : NULL,
				   &app.np_pal);

	lumi_backdrop_set_image_path(app.wp_backdrop, app.cfg.wallpaper, dark,
				     &app.pal);
	lumi_wavy_scrubber_set_palette(app.bot_scrubber, &app.pal);
	lumi_wavy_scrubber_set_palette(app.np_scrubber, &app.np_pal);
	lumi_polar_ring_set_palette(app.np_polar, &app.np_pal);
	lumi_settings_window_refresh(&app.cfg, &app.pal);
	if (float_lyrics_is_visible())
		sync_float_lyrics_now(player_position());

	if (app.playing) {
		char *fn = fname_of_path(app.playing);
		char *cov = covers_get_path(fn, NULL);

		lumi_circle_avatar_update(app.bot_avatar, cov, &app.pal);
		g_free(cov);
		g_free(fn);
	} else {
		lumi_circle_avatar_update(app.bot_avatar, NULL, &app.pal);
	}
	update_now_playing_visuals();
}

static void on_settings_changed_cb(void *unused)
{
	settings_save(&app.cfg);
	apply_theme_and_backdrop();
	rebuild_current_view();
}

/* ---------- 全屏播放页视觉、独立取色与无框居中歌词 ---------- */

static void on_lyric_row_clicked(GtkGestureClick *g, int n, double x, double y,
				 gpointer p)
{
	int idx = GPOINTER_TO_INT(p);

	if (idx >= 0 && idx < app.lyrics.count)
		player_seek(app.lyrics.lines[idx].time_ms * 1000000LL);
}

static void rebuild_lyrics_clickable(void)
{
	GtkWidget *ch;
	int i;

	while ((ch = gtk_widget_get_first_child(app.np_lyrics_box)))
		gtk_box_remove(GTK_BOX(app.np_lyrics_box), ch);

	app.last_lyric_idx = -1;
	gtk_widget_set_visible(app.np_lyrics_scr,
			       app.lyrics.count > 0 && app.show_lyrics);
	if (app.lyrics.count <= 0)
		return;

	for (i = 0; i < app.lyrics.count; ++i) {
		GtkWidget *lbl;
		GtkGesture *clk = gtk_gesture_click_new();

		if (app.lyrics.lines[i].trans && app.lyrics.lines[i].trans[0]) {
			char *comb = g_strdup_printf(
				"%s\n%s", app.lyrics.lines[i].text,
				app.lyrics.lines[i].trans);

			lbl = gtk_label_new(comb);
			g_free(comb);
		} else {
			lbl = gtk_label_new(app.lyrics.lines[i].text);
		}
		gtk_widget_add_css_class(lbl, "np-lyric-line");
		gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
		gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
		gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);
		g_signal_connect(clk, "pressed",
				 G_CALLBACK(on_lyric_row_clicked),
				 GINT_TO_POINTER(i));
		gtk_widget_add_controller(lbl, GTK_EVENT_CONTROLLER(clk));
		gtk_box_append(GTK_BOX(app.np_lyrics_box), lbl);
	}
}

static void update_fav_button(void)
{
	bool liked = false;

	if (app.playing) {
		char *fn = fname_of_path(app.playing);

		liked = favorites_contains(&app.favorites, fn);
		g_free(fn);
	}
	gtk_button_set_label(GTK_BUTTON(app.np_fav_btn), liked ? "♥" : "♡");
	if (liked)
		gtk_widget_add_css_class(app.np_fav_btn, "liked");
	else
		gtk_widget_remove_css_class(app.np_fav_btn, "liked");
}

struct np_visual_job {
	uint64_t		req_id;
	char			*track_path;
	char			*track_fname;
	bool			want_blur;
	char			*cover_path;
	bool			has_seed;
	int			seed_rgb[3];
	cairo_surface_t		*blur_surf;
};

static gboolean deliver_np_visuals(gpointer p)
{
	struct np_visual_job *j = p;
	bool dark = app.cfg.mode == THEME_DARK;

	if (!app.closing && app.window && j->req_id == app.np_visual_req_id) {
		app.has_cover_seed = j->has_seed;
		if (j->has_seed)
			memcpy(app.cover_seed, j->seed_rgb, sizeof(int) * 3);
		settings_apply_now_playing(
			&app.cfg,
			app.has_cover_seed ? app.cover_seed : NULL,
			&app.np_pal);
		lumi_polar_ring_set_palette(app.np_polar, &app.np_pal);
		lumi_wavy_scrubber_set_palette(app.np_scrubber, &app.np_pal);
		lumi_polar_ring_set_cover(app.np_polar, j->cover_path);
		lumi_circle_avatar_update(app.bot_avatar, j->cover_path,
					  &app.pal);
		if (app.playing) {
			char *t = title_of_path(app.playing);
			int64_t dur = player_duration();

			mpris_update_metadata(app.playing, t, j->cover_path,
					      dur > 0 ? dur / 1000LL : 0);
			g_free(t);
		}
		if (app.cfg.now_playing_blur_bg && j->blur_surf) {
			lumi_backdrop_set_surface(app.np_backdrop,
						  j->blur_surf, dark,
						  &app.np_pal);
		} else {
			lumi_backdrop_set_image_path(app.np_backdrop,
						     app.cfg.wallpaper, dark,
						     &app.np_pal);
		}
		update_fav_button();
		if (float_lyrics_is_visible())
			sync_float_lyrics_now(player_position());
	}
	if (j->blur_surf)
		cairo_surface_destroy(j->blur_surf);
	g_free(j->cover_path);
	g_free(j->track_fname);
	g_free(j->track_path);
	g_free(j);
	return G_SOURCE_REMOVE;
}

static gpointer np_visual_worker(gpointer p)
{
	struct np_visual_job *j = p;
	int extracted[3][3];

	if (j->track_fname && *j->track_fname) {
		j->cover_path = covers_get_path(j->track_fname, NULL);
		if (!j->cover_path && j->track_path && *j->track_path &&
		    covers_extract_embedded(j->track_path, j->track_fname))
			j->cover_path = covers_get_path(j->track_fname, NULL);
		if (j->cover_path) {
			if (monet_extract_palette_from_image(j->cover_path,
							     extracted)) {
				memcpy(j->seed_rgb, extracted[0],
				       sizeof(int) * 3);
				j->has_seed = true;
			}
			if (j->want_blur)
				j->blur_surf = covers_make_blurred_surface(
					j->cover_path);
		}
	}
	g_idle_add(deliver_np_visuals, j);
	return NULL;
}

static void update_now_playing_visuals(void)
{
	struct np_visual_job *j;
	GThread *th;

	++app.np_visual_req_id;
	update_fav_button();
	if (!app.playing) {
		app.has_cover_seed = false;
		settings_apply_now_playing(&app.cfg, NULL, &app.np_pal);
		lumi_polar_ring_set_palette(app.np_polar, &app.np_pal);
		lumi_wavy_scrubber_set_palette(app.np_scrubber, &app.np_pal);
		lumi_polar_ring_set_cover(app.np_polar, NULL);
		lumi_backdrop_set_image_path(app.np_backdrop, app.cfg.wallpaper,
					     app.cfg.mode == THEME_DARK,
					     &app.np_pal);
		return;
	}
	j = g_new0(struct np_visual_job, 1);
	j->req_id = app.np_visual_req_id;
	j->track_path = g_strdup(app.playing);
	j->track_fname = fname_of_path(app.playing);
	j->want_blur = app.cfg.now_playing_blur_bg;
	th = g_thread_try_new("np-visual", np_visual_worker, j, NULL);
	if (th) {
		g_thread_unref(th);
	} else {
		g_free(j->track_path);
		g_free(j->track_fname);
		g_free(j);
	}
}

static void update_play_buttons(void)
{
	bool pl = player_is_playing();
	enum lumi_icon_kind k = pl ? LUMI_ICON_PAUSE : LUMI_ICON_PLAY;
	int64_t pos = player_position();

	lumi_vector_icon_set_kind(app.bot_play_ic, k);
	lumi_vector_icon_set_kind(app.np_play_ic, k);
	mpris_update_playback(pl, app.playing == NULL,
			      pos > 0 ? pos / 1000LL : 0,
			      app.cfg.playback_speed, app.cfg.volume);
	sync_progress_timer();
}

static void update_mode_buttons(void)
{
	const char *lbl = mode_labels[app.cfg.play_mode & 3];

	gtk_button_set_label(GTK_BUTTON(app.bot_mode_btn), lbl);
	gtk_button_set_label(GTK_BUTTON(app.np_mode_btn), lbl);
}

static void update_speed_button(void)
{
	char buf[32];

	g_snprintf(buf, sizeof(buf), "倍速 %.2gx", app.cfg.playback_speed);
	gtk_button_set_label(GTK_BUTTON(app.np_speed_btn), buf);
}

/* ---------- 播放控制与状态轮询 ---------- */

static void persist_last_playback(double pos_sec)
{
	if (!app.cfg.remember_playback || !app.playing)
		return;
	g_free(app.cfg.last_track);
	app.cfg.last_track = fname_of_path(app.playing);
	app.cfg.last_position_sec = pos_sec > 0.0 ? pos_sec : 0.0;
	settings_save(&app.cfg);
}

static void flush_listen_stats(void)
{
	if (app.stat_track_fname && app.stat_accum_sec >= 1.0) {
		uint32_t sec = (uint32_t)app.stat_accum_sec;

		meta_record_play(app.stat_track_fname, false, sec);
		app.stat_accum_sec -= (double)sec;
	}
}

static void refresh_scrubber_waveform(void)
{
	double dbars[64];
	float fbars[64];
	int i;

	if (audio_fx_sample_waveform(dbars, 64)) {
		for (i = 0; i < 64; ++i)
			fbars[i] = (float)dbars[i];
		lumi_wavy_scrubber_set_waveform(app.bot_scrubber, fbars, 64);
		lumi_wavy_scrubber_set_waveform(app.np_scrubber, fbars, 64);
	} else {
		lumi_wavy_scrubber_set_waveform(app.bot_scrubber, NULL, 0);
		lumi_wavy_scrubber_set_waveform(app.np_scrubber, NULL, 0);
	}
}

static void refresh_ab_ui(void)
{
	char la[24], lb[24];
	bool has_a = app.ab_a_ms >= 0;
	bool has_b = has_a && app.ab_b_ms > app.ab_a_ms;
	int64_t dur = player_duration();
	double af = (has_a && dur > 0)
		    ? (double)app.ab_a_ms * 1e6 / (double)dur : -1.0;
	double bf = (has_b && dur > 0)
		    ? (double)app.ab_b_ms * 1e6 / (double)dur : -1.0;

	if (app.bot_scrubber)
		lumi_wavy_scrubber_set_ab(app.bot_scrubber, af, bf);
	if (app.np_scrubber)
		lumi_wavy_scrubber_set_ab(app.np_scrubber, af, bf);
	if (app.np_ab_a_btn) {
		if (has_a)
			g_snprintf(la, sizeof(la), "A %d:%02d",
				   (int)(app.ab_a_ms / 60000LL),
				   (int)((app.ab_a_ms / 1000LL) % 60LL));
		else
			g_strlcpy(la, "设 A 点", sizeof(la));
		gtk_button_set_label(GTK_BUTTON(app.np_ab_a_btn), la);
	}
	if (app.np_ab_b_btn) {
		if (has_b)
			g_snprintf(lb, sizeof(lb), "B %d:%02d",
				   (int)(app.ab_b_ms / 60000LL),
				   (int)((app.ab_b_ms / 1000LL) % 60LL));
		else
			g_strlcpy(lb, "设 B 点", sizeof(lb));
		gtk_button_set_label(GTK_BUTTON(app.np_ab_b_btn), lb);
	}
	if (app.np_ab_trim_btn)
		gtk_widget_set_sensitive(app.np_ab_trim_btn, has_b);
}

static void on_audio_fx_ready_cb(const char *track_fname, float gain_db,
				 bool has_gain, bool has_env, void *unused)
{
	char *cur_fn;

	(void)unused;
	if (app.closing || !app.window || !app.playing || !track_fname)
		return;
	cur_fn = fname_of_path(app.playing);
	if (strcmp(cur_fn, track_fname) == 0) {
		if (has_gain && app.cfg.replay_gain)
			player_set_gain_linear(audio_fx_db_to_linear(gain_db));
		if (has_env && audio_fx_load_envelope(track_fname))
			refresh_scrubber_waveform();
	}
	g_free(cur_fn);
}

static void apply_track_audio_fx(const char *path, const char *fn)
{
	float db = 0.0f;

	if (!path || !fn) {
		player_set_gain_linear(1.0);
		audio_fx_clear_active_envelope();
		refresh_scrubber_waveform();
		return;
	}
	if (app.cfg.replay_gain && audio_fx_get_gain_db(fn, &db))
		player_set_gain_linear(audio_fx_db_to_linear(db));
	else
		player_set_gain_linear(1.0);
	if (audio_fx_load_envelope(fn))
		refresh_scrubber_waveform();
	else
		lumi_wavy_scrubber_set_waveform(app.bot_scrubber, NULL, 0);
	if (!audio_fx_load_envelope(fn) || !audio_fx_get_gain_db(fn, &db))
		audio_fx_analyze_async(path, fn, on_audio_fx_ready_cb, NULL);
}

static void sync_float_lyrics_now(int64_t pos_ns)
{
	const char *pm = "LumiGTK";
	const char *tr = "";
	char *title_tmp = NULL;

	if (!float_lyrics_is_visible())
		return;
	if (app.playing) {
		title_tmp = title_of_path(app.playing);
		pm = title_tmp;
		if (app.lyrics.count > 0 && pos_ns >= 0) {
			int li = lyrics_active_index(&app.lyrics,
						     pos_ns / 1000000LL);

			if (li >= 0 && li < app.lyrics.count) {
				pm = app.lyrics.lines[li].text;
				tr = app.lyrics.lines[li].trans
				     ? app.lyrics.lines[li].trans : "";
			}
		}
	}
	float_lyrics_update(pm, tr, &app.np_pal);
	g_free(title_tmp);
}

static void play_track_path(const char *path, int64_t start_ns, bool paused)
{
	char *title;
	char *fn;
	char *cov;

	if (!path || !*path)
		return;
	flush_listen_stats();
	if (!paused && app.cfg.crossfade_ms > 0) {
		app.fade_active = true;
		app.fade_elapsed_ms = 0.0;
		player_set_fade_factor(0.05);
	} else {
		app.fade_active = false;
		player_set_fade_factor(1.0);
	}
	if (!player_open_at(path, start_ns, paused)) {
		app.fade_active = false;
		player_set_fade_factor(1.0);
		set_status("无法播放该文件");
		return;
	}
	g_free(app.playing);
	app.playing = g_strdup(path);
	audio_opt_set_playing(app.playing);
	queue_on_selected(&app.queue, app.playing);

	title = title_of_path(app.playing);
	fn = fname_of_path(app.playing);
	g_free(app.stat_track_fname);
	app.stat_track_fname = g_strdup(fn);
	app.stat_accum_sec = 0.0;
	app.stat_play_counted = false;
	app.ab_a_ms = -1;
	app.ab_b_ms = -1;
	refresh_ab_ui();
	app.last_tick_us = g_get_monotonic_time();

	gtk_label_set_text(GTK_LABEL(app.bot_title), title);
	gtk_label_set_text(GTK_LABEL(app.np_title), title);
	g_free(title);

	cov = covers_get_path(fn, NULL);
	lumi_circle_avatar_update(app.bot_avatar, cov, &app.pal);
	g_free(cov);

	lyrics_load(app.playing, fn, &app.lyrics);
	app.last_lyric_idx = -2;
	app.last_bot_lyric_idx = -2;
	app.lyric_manual_until_us = 0;
	if (app.lyric_resume_timer_id) {
		g_source_remove(app.lyric_resume_timer_id);
		app.lyric_resume_timer_id = 0;
	}
	rebuild_lyrics_clickable();
	apply_track_audio_fx(app.playing, fn);
	sync_float_lyrics_now(start_ns);
	g_free(fn);

	/* 封面内嵌提取、柔焦底图与 Monet 取色全部异步化，切歌零主线程卡顿 */
	update_now_playing_visuals();
	update_play_buttons();
	set_status(paused ? "已恢复上次播放位置" : "正在播放");
	persist_last_playback((double)start_ns / 1e9);
	if (app.page != PAGE_HOME)
		rebuild_current_view();
}

static void on_player_eos(void *unused)
{
	const char *next;

	if (app.closing || !app.window)
		return;
	if (app.sleep_after_current) {
		app.sleep_after_current = false;
		app.sleep_sel_min = 0;
		app.sleep_rem_sec = 0;
		player_pause();
		update_play_buttons();
		set_status("本首已播完，定时停止已触发");
		return;
	}
	next = queue_next(&app.queue, true);

	if (!next) {
		player_stop();
		update_play_buttons();
		set_status("播放结束");
		return;
	}
	{
		char *copy = g_strdup(next);

		play_track_path(copy, 0, false);
		g_free(copy);
	}
}

static void on_play_toggle(GtkWidget *w, gpointer u)
{
	if (!app.playing) {
		if (app.tracks->len > 0) {
			sync_queue_to_library();
			play_track_path(g_ptr_array_index(app.tracks, 0),
					0, false);
		} else {
			set_status("曲库为空，请先点击右上角“导入”");
		}
		return;
	}
	player_toggle();
	update_play_buttons();
	set_status(player_is_playing() ? "正在播放" : "已暂停");
	if (!player_is_playing()) {
		int64_t pos = player_position();

		if (pos >= 0)
			persist_last_playback((double)pos / 1e9);
	}
}

static void on_prev_clicked(GtkWidget *w, gpointer u)
{
	const char *prev;

	if (app.queue.tracks->len == 0)
		sync_queue_to_library();
	prev = queue_prev(&app.queue);
	if (prev) {
		char *copy = g_strdup(prev);

		play_track_path(copy, 0, false);
		g_free(copy);
	}
}

static void on_next_clicked(GtkWidget *w, gpointer u)
{
	const char *next;

	if (app.queue.tracks->len == 0)
		sync_queue_to_library();
	next = queue_next(&app.queue, false);
	if (!next) {
		set_status("已经是最后一首");
		return;
	}
	{
		char *copy = g_strdup(next);

		play_track_path(copy, 0, false);
		g_free(copy);
	}
}

static void on_scrubber_drag(bool dragging, double frac, void *unused)
{
	app.dragging_seek = dragging;
	app.drag_frac = frac;
	player_set_drag_mute(dragging);
	sync_progress_timer();
	if (dragging)
		on_progress_tick(NULL);
}

static void on_scrubber_seek(double frac, void *unused)
{
	int64_t dur = player_duration();

	if (dur > 0 && app.playing)
		player_seek((int64_t)(frac * (double)dur));
	on_progress_tick(NULL);
	sync_progress_timer();
}

static void scroll_lyrics_to_idx(int idx)
{
	GtkAdjustment *adj;
	double upper;
	double page;
	double ratio;
	double target;

	if (idx < 0 || app.lyrics.count <= 0 || !app.np_open)
		return;
	adj = gtk_scrolled_window_get_vadjustment(
		GTK_SCROLLED_WINDOW(app.np_lyrics_scr));
	if (!adj)
		return;
	upper = gtk_adjustment_get_upper(adj);
	page = gtk_adjustment_get_page_size(adj);
	ratio = (double)idx / (double)app.lyrics.count;
	target = ratio * upper - page * 0.42;
	if (target < 0.0)
		target = 0.0;
	if (upper > page && target > upper - page)
		target = upper - page;
	else if (upper <= page)
		target = 0.0;
	gtk_adjustment_set_value(adj, target);
}

static gboolean on_lyric_manual_resume(gpointer unused)
{
	(void)unused;
	app.lyric_resume_timer_id = 0;
	app.lyric_manual_until_us = 0;
	if (!app.closing && app.np_open && app.last_lyric_idx >= 0)
		scroll_lyrics_to_idx(app.last_lyric_idx);
	return G_SOURCE_REMOVE;
}

static void highlight_active_lyric(int idx)
{
	GtkWidget *child;
	int i = 0;

	if (idx == app.last_lyric_idx)
		return;
	app.last_lyric_idx = idx;
	for (child = gtk_widget_get_first_child(app.np_lyrics_box);
	     child; child = gtk_widget_get_next_sibling(child), ++i) {
		if (i == idx)
			gtk_widget_add_css_class(child, "active");
		else
			gtk_widget_remove_css_class(child, "active");
	}
	if (idx >= 0 && app.lyrics.count > 0 && app.np_open &&
	    g_get_monotonic_time() >= app.lyric_manual_until_us)
		scroll_lyrics_to_idx(idx);
}

static void sync_progress_timer(void)
{
	bool need;

	if (app.closing || !app.window) {
		if (app.progress_timer_id) {
			g_source_remove(app.progress_timer_id);
			app.progress_timer_id = 0;
		}
		return;
	}
	need = (app.playing && player_is_playing()) || app.dragging_seek;
	if (need) {
		if (!app.progress_timer_id)
			app.progress_timer_id = g_timeout_add(
				150, on_progress_tick, NULL);
	} else {
		if (app.progress_timer_id) {
			g_source_remove(app.progress_timer_id);
			app.progress_timer_id = 0;
		}
		/* 暂停/空闲时最后刷新一次静态进度与停波状态，随后彻底 0 唤醒 */
		on_progress_tick(NULL);
	}
}

static gboolean on_progress_tick(gpointer unused)
{
	if (app.closing || !app.window) {
		app.progress_timer_id = 0;
		return G_SOURCE_REMOVE;
	}
	int64_t dur = player_duration();
	int64_t pos = app.dragging_seek && dur > 0
		      ? (int64_t)(app.drag_frac * (double)dur)
		      : player_position();
	double frac = (dur > 0 && pos >= 0) ? (double)pos / (double)dur : 0.0;
	bool playing = player_is_playing();
	char a[16], b[16], combo[40];

	if (frac < 0.0)
		frac = 0.0;
	if (frac > 1.0)
		frac = 1.0;

	format_mmss(a, sizeof(a), pos > 0 ? pos : 0);
	format_mmss(b, sizeof(b), dur > 0 ? dur : 0);
	g_snprintf(combo, sizeof(combo), "%s / %s", a, b);
	if (strcmp(app.last_time_combo, combo) != 0) {
		g_strlcpy(app.last_time_combo, combo,
			  sizeof(app.last_time_combo));
		gtk_label_set_text(GTK_LABEL(app.bot_time), combo);
	}
	if (app.np_open) {
		if (strcmp(app.last_np_pos, a) != 0) {
			g_strlcpy(app.last_np_pos, a, sizeof(app.last_np_pos));
			gtk_label_set_text(GTK_LABEL(app.np_pos_lbl), a);
		}
		if (strcmp(app.last_np_dur, b) != 0) {
			g_strlcpy(app.last_np_dur, b, sizeof(app.last_np_dur));
			gtk_label_set_text(GTK_LABEL(app.np_dur_lbl), b);
		}
	}

	/* 全屏播放页覆盖主界面时暂停隐藏的底栏波浪动画，消除后台双绘 */
	{
		double en = (playing && app.cfg.audio_reactive && pos >= 0)
			    ? audio_fx_sample_energy(pos / 1000000LL) : 0.0;

		lumi_wavy_scrubber_set_energy(app.bot_scrubber,
					      app.np_open ? 0.0 : en,
					      app.cfg.audio_reactive);
		lumi_wavy_scrubber_set_state(app.bot_scrubber, frac,
					     playing && !app.np_open,
					     app.playing && dur > 0);
		if (app.np_open) {
			lumi_wavy_scrubber_set_energy(app.np_scrubber, en,
						      app.cfg.audio_reactive);
			lumi_polar_ring_set_energy(app.np_polar, en,
						   app.cfg.audio_reactive);
			lumi_wavy_scrubber_set_state(app.np_scrubber, frac,
						     playing,
						     app.playing && dur > 0);
			lumi_polar_ring_set_state(app.np_polar, frac, playing,
						  app.cfg.wavy_ring_enabled,
						  app.cfg.cover_vinyl_spin);
		} else {
			lumi_wavy_scrubber_set_energy(app.np_scrubber, 0.0,
						      app.cfg.audio_reactive);
			lumi_wavy_scrubber_set_state(app.np_scrubber, frac,
						     false,
						     app.playing && dur > 0);
			lumi_polar_ring_set_state(app.np_polar, frac, false,
						  app.cfg.wavy_ring_enabled,
						  app.cfg.cover_vinyl_spin);
		}
	}

	if (playing) {
		int64_t now_us = g_get_monotonic_time();
		double dt = app.last_tick_us > 0
			    ? (double)(now_us - app.last_tick_us) / 1e6 : 0.12;

		app.last_tick_us = now_us;
		if (dt < 0.0 || dt > 1.0)
			dt = 0.12;
		if (app.playing && !app.dragging_seek &&
		    app.ab_a_ms >= 0 && app.ab_b_ms > app.ab_a_ms + 300 &&
		    pos >= 0 && pos / 1000000LL >= app.ab_b_ms) {
			player_seek(app.ab_a_ms * 1000000LL);
			pos = app.ab_a_ms * 1000000LL;
		}
		if (app.fade_active && app.cfg.crossfade_ms > 0) {
			double f;

			app.fade_elapsed_ms += dt * 1000.0;
			f = app.fade_elapsed_ms / (double)app.cfg.crossfade_ms;
			if (f >= 1.0) {
				f = 1.0;
				app.fade_active = false;
			}
			player_set_fade_factor(f);
		}
		if (app.stat_track_fname) {
			app.stat_accum_sec += dt;
			if (!app.stat_play_counted &&
			    app.stat_accum_sec >= 15.0) {
				app.stat_play_counted = true;
				meta_record_play(app.stat_track_fname, true, 15);
				app.stat_accum_sec -= 15.0;
			}
		}
	}

	if (app.lyrics.count > 0 && pos >= 0) {
		int idx = lyrics_active_index(&app.lyrics, pos / 1000000LL);

		highlight_active_lyric(idx);
		/* ELRC 逐字扫色高亮：按 <mm:ss.xx> 进度用 Pango markup 前景高亮已唱字符 */
		if (app.np_open && idx >= 0 && idx < app.lyrics.count &&
		    app.lyrics.lines[idx].word_count > 0 &&
		    app.lyrics.lines[idx].text &&
		    app.lyrics.lines[idx].text[0]) {
			double pr = lyrics_line_progress(&app.lyrics, idx,
							 pos / 1000000LL);
			const char *txt = app.lyrics.lines[idx].text;
			glong nchars = g_utf8_strlen(txt, -1);
			glong split = (glong)llround(pr * (double)nchars);

			if (split < 0)
				split = 0;
			if (split > nchars)
				split = nchars;
			if (split != app.last_elrc_split) {
				GtkWidget *ch = gtk_widget_get_first_child(
					app.np_lyrics_box);
				int k = 0;

				app.last_elrc_split = (int)split;
				while (ch && k < idx) {
					ch = gtk_widget_get_next_sibling(ch);
					++k;
				}
				if (ch && GTK_IS_LABEL(ch)) {
					const char *cut =
						g_utf8_offset_to_pointer(
							txt, split);
					char *lpart = g_markup_escape_text(
						txt, (gssize)(cut - txt));
					char *rpart = g_markup_escape_text(
						cut, -1);
					char *tr = app.lyrics.lines[idx].trans
						   ? g_markup_escape_text(
							   app.lyrics.lines[idx]
								   .trans, -1)
						   : NULL;
					char *mk = tr
						   ? g_strdup_printf(
							   "<b>%s</b><span alpha='55%%'>%s</span>\n%s",
							   lpart, rpart, tr)
						   : g_strdup_printf(
							   "<b>%s</b><span alpha='55%%'>%s</span>",
							   lpart, rpart);

					gtk_label_set_markup(GTK_LABEL(ch), mk);
					g_free(mk);
					g_free(tr);
					g_free(lpart);
					g_free(rpart);
				}
			}
		}
		if (idx != app.last_bot_lyric_idx &&
		    idx >= 0 && idx < app.lyrics.count) {
			app.last_bot_lyric_idx = idx;
			gtk_label_set_text(GTK_LABEL(app.bot_sub),
					   app.lyrics.lines[idx].text);
		}
	}
	sync_float_lyrics_now(pos);

	if (playing && pos > 0 &&
	    llabs(pos - app.last_saved_pos_ns) >= 5000000000LL) {
		app.last_saved_pos_ns = pos;
		persist_last_playback((double)pos / 1e9);
	}
	if (!playing && !app.dragging_seek) {
		app.progress_timer_id = 0;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

/* ---------- 音量、模式、倍速、全屏播放页切换 ---------- */

static void on_volume_changed(GtkRange *r, gpointer u)
{
	double v;

	if (app.vol_updating)
		return;
	v = gtk_range_get_value(r);
	app.cfg.volume = v;
	player_set_volume(v);
	app.vol_updating = true;
	gtk_range_set_value(GTK_RANGE(app.bot_vol_scale), v);
	gtk_range_set_value(GTK_RANGE(app.np_vol_scale), v);
	app.vol_updating = false;
	settings_save(&app.cfg);
}

static void on_mode_pick_item(GtkWidget *btn, gpointer p)
{
	int m = GPOINTER_TO_INT(p);
	GtkWidget *pop = gtk_widget_get_ancestor(btn, GTK_TYPE_POPOVER);

	app.cfg.play_mode = m;
	queue_set_mode(&app.queue, (enum play_mode)m);
	update_mode_buttons();
	settings_save(&app.cfg);
	if (pop)
		gtk_popover_popdown(GTK_POPOVER(pop));
}

static void open_mode_popover(GtkWidget *anchor, gpointer unused)
{
	GtkWidget *pop = gtk_popover_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	int i;

	for (i = 0; i < 4; ++i) {
		GtkWidget *b = gtk_button_new_with_label(mode_labels[i]);

		gtk_widget_add_css_class(b, "menu-item");
		if (app.cfg.play_mode == i)
			gtk_widget_add_css_class(b, "active");
		g_signal_connect(b, "clicked", G_CALLBACK(on_mode_pick_item),
				 GINT_TO_POINTER(i));
		gtk_box_append(GTK_BOX(box), b);
	}
	gtk_popover_set_child(GTK_POPOVER(pop), box);
	gtk_widget_set_parent(pop, anchor);
	g_signal_connect(pop, "closed", G_CALLBACK(gtk_widget_unparent), NULL);
	gtk_popover_popup(GTK_POPOVER(pop));
}

static void on_speed_pick_item(GtkWidget *btn, gpointer p)
{
	static const double speeds[5] = { 0.75, 1.0, 1.25, 1.5, 2.0 };
	int idx = GPOINTER_TO_INT(p);
	GtkWidget *pop = gtk_widget_get_ancestor(btn, GTK_TYPE_POPOVER);

	app.cfg.playback_speed = speeds[idx];
	player_set_speed(app.cfg.playback_speed);
	update_speed_button();
	settings_save(&app.cfg);
	if (pop)
		gtk_popover_popdown(GTK_POPOVER(pop));
}

static void open_speed_popover(GtkWidget *anchor, gpointer unused)
{
	static const char *const lbls[5] = {
		"0.75x", "1.0x", "1.25x", "1.5x", "2.0x",
	};
	GtkWidget *pop = gtk_popover_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	int i;

	for (i = 0; i < 5; ++i) {
		GtkWidget *b = gtk_button_new_with_label(lbls[i]);

		gtk_widget_add_css_class(b, "menu-item");
		g_signal_connect(b, "clicked", G_CALLBACK(on_speed_pick_item),
				 GINT_TO_POINTER(i));
		gtk_box_append(GTK_BOX(box), b);
	}
	gtk_popover_set_child(GTK_POPOVER(pop), box);
	gtk_widget_set_parent(pop, anchor);
	g_signal_connect(pop, "closed", G_CALLBACK(gtk_widget_unparent), NULL);
	gtk_popover_popup(GTK_POPOVER(pop));
}

static void sync_left_header_label(void)
{
	if (app.np_open) {
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "← 返回");
		return;
	}
	switch (app.page) {
	case PAGE_HOME:
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "♪  LumiGTK");
		break;
	case PAGE_PLAYLIST_DETAIL:
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "← 返回歌单");
		break;
	default:
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "← 返回首页");
		break;
	}
}

static void open_now_playing(void)
{
	if (!app.playing) {
		if (app.tracks->len > 0) {
			sync_queue_to_library();
			play_track_path(g_ptr_array_index(app.tracks, 0),
					0, false);
		} else {
			set_status("曲库为空，请先导入音乐");
			return;
		}
	}
	app.np_open = true;
	sync_left_header_label();
	gtk_stack_set_transition_type(GTK_STACK(app.root_stack),
				      GTK_STACK_TRANSITION_TYPE_OVER_UP);
	gtk_stack_set_visible_child_name(GTK_STACK(app.root_stack),
					 "now_playing");
	update_now_playing_visuals();
	on_progress_tick(NULL);
}

static void close_now_playing(void)
{
	if (!app.np_open)
		return;
	app.np_open = false;
	sync_left_header_label();
	gtk_stack_set_transition_type(GTK_STACK(app.root_stack),
				      GTK_STACK_TRANSITION_TYPE_UNDER_DOWN);
	gtk_stack_set_visible_child_name(GTK_STACK(app.root_stack), "main");
	on_progress_tick(NULL);
}

/* ---------- 文件选择（封面 / 歌词 / 壁纸 / 本地音频 / Cookies / 导出） ---------- */

static GtkFileDialog *make_file_dialog(const char *title, const char *fname,
				       const char *const *exts)
{
	GtkFileDialog *fd = gtk_file_dialog_new();
	GtkFileFilter *flt = gtk_file_filter_new();
	GListStore *store = g_list_store_new(GTK_TYPE_FILE_FILTER);
	int i;

	gtk_file_filter_set_name(flt, fname);
	for (i = 0; exts[i]; ++i)
		gtk_file_filter_add_suffix(flt, exts[i]);
	g_list_store_append(store, flt);
	gtk_file_dialog_set_title(fd, title);
	gtk_file_dialog_set_filters(fd, G_LIST_MODEL(store));
	g_object_unref(store);
	g_object_unref(flt);
	return fd;
}

static const char *const img_suffixes[] = {
	"png", "jpg", "jpeg", "webp", "bmp", NULL,
};
static const char *const audio_suffixes[] = {
	"flac", "m4a", "mp3", "ogg", "opus", "wav", "aac", NULL,
};
static const char *const lrc_suffixes[] = { "lrc", "txt", NULL };
static const char *const txt_suffixes[] = { "txt", NULL };

struct track_crop_ctx {
	char *track_path;
	char *img_path;
};

static void track_crop_ctx_free(gpointer p)
{
	struct track_crop_ctx *c = p;

	if (!c)
		return;
	g_free(c->track_path);
	g_free(c->img_path);
	g_free(c);
}

static void on_track_cover_cropped(float cx, float cy, float cw, float ch,
				   void *p)
{
	struct track_crop_ctx *c = p;
	char *fn;

	if (!c || app.closing || !app.window)
		return;
	fn = fname_of_path(c->track_path);
	if (covers_set_custom_cropped(fn, c->img_path, cx, cy, cw, ch)) {
		lumi_avatar_cache_clear();
		set_status("已裁剪并持久化保存歌曲封面");
		if (app.playing && strcmp(app.playing, c->track_path) == 0) {
			char *cov = covers_get_path(fn, NULL);

			lumi_circle_avatar_update(app.bot_avatar, cov,
						  &app.pal);
			g_free(cov);
			update_now_playing_visuals();
		}
		rebuild_current_view();
	} else {
		set_status("保存歌曲封面失败");
	}
	g_free(fn);
}

static void on_track_cover_chosen(GObject *src, GAsyncResult *res, gpointer p)
{
	char *track_path = p;
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);

	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		g_free(track_path);
		return;
	}
	{
		char *img = g_file_get_path(f);

		g_object_unref(f);
		if (img) {
			struct track_crop_ctx *ctx =
				g_new0(struct track_crop_ctx, 1);

			ctx->track_path = track_path;
			ctx->img_path = img;
			lumi_open_crop_dialog(
				GTK_WINDOW(app.window), "调整歌曲封面位置与裁剪",
				img, 1.0f, true, on_track_cover_cropped,
				ctx, track_crop_ctx_free);
			return;
		}
	}
	g_free(track_path);
}

static void pick_track_cover(const char *track_path)
{
	GtkFileDialog *fd;

	if (!track_path || app.closing || !app.window)
		return;
	fd = make_file_dialog("选择歌曲封面", "图片", img_suffixes);
	gtk_file_dialog_open(fd, GTK_WINDOW(app.window), app.win_cancel,
			     on_track_cover_chosen, g_strdup(track_path));
}

static void on_lrc_chosen(GObject *src, GAsyncResult *res, gpointer p)
{
	char *track_path = p;
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);

	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		g_free(track_path);
		return;
	}
	{
		char *lrc = g_file_get_path(f);
		char *fn = fname_of_path(track_path);

		if (lrc && lyrics_import_lrc(fn, lrc)) {
			set_status("已导入同步歌词");
			if (app.playing && strcmp(app.playing, track_path) == 0) {
				lyrics_load(app.playing, fn, &app.lyrics);
				rebuild_lyrics_clickable();
			}
		} else {
			set_status("导入歌词失败（未检测到有效 [mm:ss] 时间轴）");
		}
		g_free(fn);
		g_free(lrc);
		g_object_unref(f);
	}
	g_free(track_path);
}

static void pick_lrc_for_track(const char *track_path)
{
	GtkFileDialog *fd;

	if (!track_path || app.closing || !app.window)
		return;
	fd = make_file_dialog("导入同步歌词 (.lrc)", "LRC 歌词", lrc_suffixes);
	gtk_file_dialog_open(fd, GTK_WINDOW(app.window), app.win_cancel,
			     on_lrc_chosen, g_strdup(track_path));
}

static void fetch_online_lyrics_for(const char *track_path);

static void start_next_batch_lyrics(void)
{
	while (app.batch_lrc_queue && app.batch_lrc_queue->len > 0) {
		char *p = g_strdup(g_ptr_array_index(app.batch_lrc_queue, 0));

		g_ptr_array_remove_index(app.batch_lrc_queue, 0);
		if (p && g_file_test(p, G_FILE_TEST_IS_REGULAR)) {
			fetch_online_lyrics_for(p);
			g_free(p);
			return;
		}
		g_free(p);
	}
}

static void on_lyrics_fetch_done(bool ok, const char *track_fname,
				 const char *msg, void *unused)
{
	app.fetching_lyrics = false;
	if (app.closing || !app.window)
		return;
	set_status(msg);
	if (ok && app.playing) {
		char *fn = fname_of_path(app.playing);

		if (strcmp(fn, track_fname) == 0) {
			lyrics_load(app.playing, fn, &app.lyrics);
			rebuild_lyrics_clickable();
		}
		g_free(fn);
	}
	if (app.batch_lrc_queue && app.batch_lrc_queue->len > 0)
		start_next_batch_lyrics();
}

static void fetch_online_lyrics_for(const char *track_path)
{
	char *fn, *title;

	if (!track_path)
		return;
	if (app.fetching_lyrics) {
		set_status("正在查询在线歌词，请稍候…");
		return;
	}
	fn = fname_of_path(track_path);
	title = title_of_path(track_path);
	app.fetching_lyrics = lyrics_fetch_online_async(
		fn, title, on_lyrics_fetch_done, NULL);
	set_status(app.fetching_lyrics ? "正在尝试在线匹配同步歌词…"
				       : "无法启动在线歌词查询");
	g_free(fn);
	g_free(title);
}

struct pl_crop_ctx {
	char *pl_id;
	char *img_path;
};

static void pl_crop_ctx_free(gpointer p)
{
	struct pl_crop_ctx *c = p;

	if (!c)
		return;
	g_free(c->pl_id);
	g_free(c->img_path);
	g_free(c);
}

static void on_pl_cover_cropped(float cx, float cy, float cw, float ch,
				void *p)
{
	struct pl_crop_ctx *c = p;
	int idx;

	if (!c || app.closing || !app.window)
		return;
	idx = find_playlist_idx(c->pl_id);
	if (idx >= 0 &&
	    playlists_set_cover_cropped(&app.playlists, idx, c->img_path,
					cx, cy, cw, ch)) {
		lumi_avatar_cache_clear();
		set_status("已裁剪并更新歌单封面");
		rebuild_current_view();
	} else {
		set_status("保存歌单封面失败");
	}
}

static void on_pl_cover_chosen(GObject *src, GAsyncResult *res, gpointer p)
{
	char *pl_id = p;
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);

	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		g_free(pl_id);
		return;
	}
	{
		char *img = g_file_get_path(f);

		g_object_unref(f);
		if (img) {
			struct pl_crop_ctx *ctx = g_new0(struct pl_crop_ctx, 1);

			ctx->pl_id = pl_id;
			ctx->img_path = img;
			lumi_open_crop_dialog(
				GTK_WINDOW(app.window), "调整歌单封面位置与裁剪",
				img, 1.0f, true, on_pl_cover_cropped,
				ctx, pl_crop_ctx_free);
			return;
		}
	}
	g_free(pl_id);
}

static void pick_playlist_cover(const char *pl_id)
{
	GtkFileDialog *fd;

	if (!pl_id || app.closing || !app.window)
		return;
	fd = make_file_dialog("选择歌单封面", "图片", img_suffixes);
	gtk_file_dialog_open(fd, GTK_WINDOW(app.window), app.win_cancel,
			     on_pl_cover_chosen, g_strdup(pl_id));
}

struct home_crop_ctx {
	enum home_card_kind	kind;
	char			*img_path;
};

static void home_crop_ctx_free(gpointer p)
{
	struct home_crop_ctx *c = p;

	if (!c)
		return;
	g_free(c->img_path);
	g_free(c);
}

static void on_home_cover_cropped(float cx, float cy, float cw, float ch,
				  void *p)
{
	struct home_crop_ctx *c = p;

	if (!c || app.closing || !app.window)
		return;
	if (home_cover_set_cropped(c->kind, c->img_path, cx, cy, cw, ch)) {
		set_status("已裁剪并更新首页入口封面");
		rebuild_current_view();
	} else {
		set_status("保存入口封面失败");
	}
}

static void on_home_cover_chosen(GObject *src, GAsyncResult *res, gpointer p)
{
	enum home_card_kind k = (enum home_card_kind)GPOINTER_TO_INT(p);
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);

	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		return;
	}
	{
		char *img = g_file_get_path(f);

		g_object_unref(f);
		if (img) {
			struct home_crop_ctx *ctx =
				g_new0(struct home_crop_ctx, 1);

			ctx->kind = k;
			ctx->img_path = img;
			lumi_open_crop_dialog(
				GTK_WINDOW(app.window), "调整入口封面位置与裁剪",
				img, 1.0f, false, on_home_cover_cropped,
				ctx, home_crop_ctx_free);
		}
	}
}

/* ---------- 后台音频体积优化 ---------- */

static void on_opt_prog(const struct opt_progress_ev *ev, void *unused)
{
	if (app.closing || !app.window)
		return;
	app.opt_done = ev->done;
	app.opt_total = ev->total;
	app.opt_bytes_saved = ev->bytes_saved;
	if (ev->old_fname && ev->new_fname &&
	    strcmp(ev->old_fname, ev->new_fname) != 0) {
		char *adir = audio_dir();
		char *old_p = g_build_filename(adir, ev->old_fname, NULL);
		char *new_p = g_build_filename(adir, ev->new_fname, NULL);

		audio_opt_rename_record(ev->old_fname, ev->new_fname);
		audio_fx_on_rename(ev->old_fname, ev->new_fname);
		meta_on_rename(ev->old_fname, ev->new_fname);
		covers_on_rename(ev->old_fname, ev->new_fname);
		lyrics_on_rename(ev->old_fname, ev->new_fname);
		playlists_on_track_rename(&app.playlists, ev->old_fname,
					  ev->new_fname);
		favorites_on_track_rename(&app.favorites, ev->old_fname,
					  ev->new_fname);
		queue_on_rename(&app.queue, old_p, new_p);
		g_free(old_p);
		g_free(new_p);
		g_free(adir);
		scan_library();
		rebuild_current_view();
	}
	if (ev->text)
		set_status(ev->text);
}

static void on_opt_done(const struct opt_done_ev *ev, void *unused)
{
	if (app.closing || !app.window)
		return;
	app.opt_done = 0;
	app.opt_total = 0;
	app.opt_bytes_saved = 0;
	if (ev->optimized > 0) {
		char msg[160];

		g_snprintf(msg, sizeof(msg),
			   "曲库体积优化完成：优化 %d 首，释放 %.1f MB",
			   ev->optimized,
			   (double)ev->bytes_saved / (1024.0 * 1024.0));
		scan_library();
		rebuild_current_view();
		set_status(msg);
	}
}

static void trigger_library_opt(void)
{
	if (!app.cfg.optimize_audio)
		return;
	audio_opt_set_bitrate(app.cfg.audio_bitrate_kbps);
	audio_opt_start_library(on_opt_prog, on_opt_done, NULL);
}

/* ---------- 曲目重命名 / 删除 / 导出 / 加入歌单 ---------- */

static void do_rename_track_cb(const char *raw, void *p)
{
	char *old_path = p;
	char *old_fn = fname_of_path(old_path);
	const char *dot = strrchr(old_fn, '.');
	const char *ext = dot ? dot : ".m4a";
	char *clean = sanitize_filename(raw);
	char *dir = g_path_get_dirname(old_path);
	char *new_fn;
	char *new_path;

	if (!*clean) {
		set_status("名称不能为空");
		goto out;
	}
	new_fn = g_strdup_printf("%s%s", clean, ext);
	new_path = g_build_filename(dir, new_fn, NULL);
	if (strcmp(new_path, old_path) != 0) {
		if (g_file_test(new_path, G_FILE_TEST_EXISTS)) {
			set_status("已存在同名歌曲");
		} else {
			if (app.playing && strcmp(app.playing, old_path) == 0) {
				player_stop();
				audio_opt_set_playing(NULL);
				g_clear_pointer(&app.playing, g_free);
				update_play_buttons();
			}
			if (g_rename(old_path, new_path) == 0) {
				audio_opt_rename_record(old_fn, new_fn);
				audio_fx_on_rename(old_fn, new_fn);
				meta_on_rename(old_fn, new_fn);
				covers_on_rename(old_fn, new_fn);
				lyrics_on_rename(old_fn, new_fn);
				playlists_on_track_rename(&app.playlists,
							  old_fn, new_fn);
				favorites_on_track_rename(&app.favorites,
							  old_fn, new_fn);
				queue_on_rename(&app.queue, old_path, new_path);
				scan_library();
				rebuild_current_view();
				set_status("已重命名（封面、歌词与歌单已同步）");
			} else {
				set_status("重命名失败");
			}
		}
	}
	g_free(new_fn);
	g_free(new_path);
out:
	g_free(dir);
	g_free(clean);
	g_free(old_fn);
}

static void do_delete_track_cb(void *p)
{
	char *path = p;
	char *fn = fname_of_path(path);

	if (app.playing && strcmp(app.playing, path) == 0) {
		player_stop();
		audio_opt_set_playing(NULL);
		g_clear_pointer(&app.playing, g_free);
		gtk_label_set_text(GTK_LABEL(app.bot_title), "未播放");
		gtk_label_set_text(GTK_LABEL(app.np_title), "未播放");
		update_play_buttons();
	}
	if (g_unlink(path) == 0) {
		audio_opt_remove_record(fn);
		audio_fx_on_delete(fn);
		meta_on_delete(fn);
		covers_on_delete(fn);
		lyrics_on_delete(fn);
		playlists_on_track_delete(&app.playlists, fn);
		favorites_on_track_delete(&app.favorites, fn);
		queue_on_delete(&app.queue, path);
		scan_library();
		rebuild_current_view();
		set_status("已删除曲目");
	} else {
		set_status("删除失败");
	}
	g_free(fn);
}

static void on_export_track_chosen(GObject *src, GAsyncResult *res, gpointer p)
{
	char *src_path = p;
	GFile *dst = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res,
						 NULL);

	g_object_unref(src);
	if (!dst || app.closing || !app.window) {
		if (dst)
			g_object_unref(dst);
		g_free(src_path);
		return;
	}
	{
		GFile *sf = g_file_new_for_path(src_path);
		bool ok = g_file_copy(sf, dst, G_FILE_COPY_OVERWRITE,
				      NULL, NULL, NULL, NULL);

		set_status(ok ? "已导出音频文件" : "导出音频文件失败");
		g_object_unref(sf);
		g_object_unref(dst);
	}
	g_free(src_path);
}

struct track_menu_ctx {
	char	*path;
	char	*pl_id;
	int	row_idx;
};

static void track_menu_ctx_free(gpointer p)
{
	struct track_menu_ctx *c = p;

	g_free(c->path);
	g_free(c->pl_id);
	g_free(c);
}

static void on_add_to_pl_item(GtkWidget *btn, gpointer p)
{
	struct track_menu_ctx *c = p;
	int pl_idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "pl-idx"));
	char *fn = fname_of_path(c->path);
	int r = playlists_add_track(&app.playlists, pl_idx, fn);
	GtkWidget *pop = gtk_widget_get_ancestor(btn, GTK_TYPE_POPOVER);

	if (r == 1)
		set_status("已添加到歌单");
	else if (r == 0)
		set_status("该曲目已在歌单中");
	g_free(fn);
	if (pop)
		gtk_popover_popdown(GTK_POPOVER(pop));
}

static void do_edit_tags_cb(const char *raw, void *p)
{
	char *fn = p;

	if (!fn)
		return;
	meta_set_tags(fn, raw ? raw : "");
	rebuild_current_view();
	set_status((raw && *raw) ? "已更新曲目标签（搜索框输入 #标签名 筛选）"
				 : "已清除曲目标签");
}

static void on_trim_done_cb(bool ok, const char *track_fname,
			    const char *message, void *unused)
{
	(void)track_fname;
	(void)unused;
	if (app.closing || !app.window)
		return;
	if (ok) {
		scan_library();
		rebuild_current_view();
	}
	set_status(message ? message : "裁剪完成");
}

static void do_trim_track_cb(const char *raw, void *p)
{
	char *path = p;
	char *fn;
	const char *dash;
	char *s_str;
	double st, ed;

	if (!path || !raw || !*raw)
		return;
	dash = strchr(raw, '-');
	if (!dash) {
		set_status("格式无效：请输入 起-止，例如 0:05-3:40");
		return;
	}
	s_str = g_strndup(raw, (gsize)(dash - raw));
	st = parse_trim_seconds(s_str);
	ed = parse_trim_seconds(dash + 1);
	g_free(s_str);
	if (st < 0.0 || ed <= st + 0.5) {
		set_status("裁剪起止时间无效（结束须大于起始 0.5 秒以上）");
		return;
	}
	if (app.playing && strcmp(app.playing, path) == 0) {
		player_stop();
		audio_opt_set_playing(NULL);
		g_clear_pointer(&app.playing, g_free);
		update_play_buttons();
	}
	fn = fname_of_path(path);
	if (audio_fx_trim_async(path, fn, st, ed, on_trim_done_cb, NULL))
		set_status("正在毫秒级无损裁剪音频…");
	else
		set_status("无法启动无损裁剪线程");
	g_free(fn);
}

static void on_track_menu_action(GtkWidget *btn, gpointer p)
{
	struct track_menu_ctx *c = p;
	int act = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "act"));
	GtkWidget *pop = gtk_widget_get_ancestor(btn, GTK_TYPE_POPOVER);
	/*
	 * GTK4 中 gtk_popover_popdown() 会同步触发 "closed" -> unparent -> finalize，
	 * 从而立刻释放挂在 pop 上的 tmenu-ctx；必须在 popdown 之前深拷贝所有所需字段。
	 */
	char *path_owned = g_strdup(c->path);
	char *pl_id_owned = c->pl_id ? g_strdup(c->pl_id) : NULL;
	int row_idx = c->row_idx;
	char *fn = fname_of_path(path_owned);
	char *title = title_of_path(path_owned);

	if (pop)
		gtk_popover_popdown(GTK_POPOVER(pop));

	switch (act) {
	case 1: /* 收藏切换 */
		set_status(favorites_toggle(&app.favorites, fn)
			   ? "已添加到收藏" : "已取消收藏");
		update_fav_button();
		rebuild_current_view();
		break;
	case 2: /* 更换封面 */
		pick_track_cover(path_owned);
		break;
	case 3: /* 恢复默认封面 */
		if (covers_clear_custom(fn)) {
			lumi_avatar_cache_clear();
			set_status("已恢复默认封面");
			update_now_playing_visuals();
			rebuild_current_view();
		} else {
			set_status("该曲目当前未使用自定义封面");
		}
		break;
	case 4: /* 导入歌词 */
		pick_lrc_for_track(path_owned);
		break;
	case 5: /* 在线匹配歌词 */
		fetch_online_lyrics_for(path_owned);
		break;
	case 6: /* 从当前歌单移除 */
		if (pl_id_owned) {
			int pidx = find_playlist_idx(pl_id_owned);

			if (pidx >= 0 &&
			    playlists_remove_track(&app.playlists, pidx, fn)) {
				set_status("已从歌单移除曲目");
				rebuild_current_view();
			}
		}
		break;
	case 7: /* 重命名 */
		lumi_open_name_dialog(GTK_WINDOW(app.window), "重命名曲目",
				      title, "输入新名称", "确定",
				      do_rename_track_cb, g_strdup(path_owned),
				      g_free);
		break;
	case 8: /* 导出音频 */
		{
			GtkFileDialog *fd = gtk_file_dialog_new();

			gtk_file_dialog_set_title(fd, "导出音频文件");
			gtk_file_dialog_set_initial_name(fd, fn);
			gtk_file_dialog_save(fd, GTK_WINDOW(app.window),
					     app.win_cancel,
					     on_export_track_chosen,
					     g_strdup(path_owned));
		}
		break;
	case 9: /* 打开目录 */
		open_in_file_manager(path_owned);
		break;
	case 10: /* 上移一位 */
	case 11: /* 下移一位 */
		{
			int delta = act == 10 ? -1 : 1;

			if (pl_id_owned) {
				int pidx = find_playlist_idx(pl_id_owned);

				if (pidx >= 0 &&
				    playlists_move_track(&app.playlists, pidx,
							 row_idx,
							 row_idx + delta))
					rebuild_current_view();
			} else if (app.page == PAGE_FAVORITES) {
				if (favorites_move_track(&app.favorites, fn,
							 delta))
					rebuild_current_view();
			} else {
				/* 按路径反查真实下标，避免搜索过滤态下标错位 */
				int real_idx = -1;
				guint k;

				for (k = 0; k < app.tracks->len; ++k) {
					if (strcmp(g_ptr_array_index(app.tracks, k),
						   path_owned) == 0) {
						real_idx = (int)k;
						break;
					}
				}
				if (real_idx >= 0 &&
				    real_idx + delta >= 0 &&
				    real_idx + delta < (int)app.tracks->len) {
					gpointer tmp = app.tracks->pdata[real_idx];

					app.tracks->pdata[real_idx] =
						app.tracks->pdata[real_idx + delta];
					app.tracks->pdata[real_idx + delta] = tmp;
					save_current_library_order();
					rebuild_current_view();
				}
			}
		}
		break;
	case 12: /* 删除曲目 */
		{
			char msg[256];

			g_snprintf(msg, sizeof(msg),
				   "确定要删除“%s”吗？此操作无法撤销。", title);
			lumi_open_confirm_delete(GTK_WINDOW(app.window),
						 "删除曲目", msg,
						 do_delete_track_cb,
						 g_strdup(path_owned), g_free);
		}
		break;
	case 13: /* 下一首播放 */
		if (queue_play_next(&app.queue, path_owned))
			set_status("已插入为下一首播放");
		break;
	case 14: /* 加入待播队列 */
		if (queue_enqueue(&app.queue, path_owned))
			set_status("已添加到待播队列末尾");
		break;
	case 15: /* 编辑标签 */
		{
			char *cur = meta_get_tags(fn);

			lumi_open_name_dialog(
				GTK_WINDOW(app.window), "编辑标签",
				cur ? cur : "", "逗号分隔，如：鸣潮,纯音乐",
				"保存", do_edit_tags_cb, g_strdup(fn), g_free);
			g_free(cur);
		}
		break;
	case 16: /* 无损裁剪片头/片尾 */
		lumi_open_name_dialog(
			GTK_WINDOW(app.window), "无损裁剪片头/片尾",
			"0:00-3:00", "格式 分:秒-分:秒（如 0:05-3:40）",
			"开始裁剪", do_trim_track_cb, g_strdup(path_owned),
			g_free);
		break;
	default:
		break;
	}
	g_free(title);
	g_free(fn);
	g_free(pl_id_owned);
	g_free(path_owned);
}

static void add_menu_btn(GtkWidget *box, const char *label, int act,
			 struct track_menu_ctx *c, bool danger)
{
	GtkWidget *b = gtk_button_new_with_label(label);

	gtk_widget_add_css_class(b, "menu-item");
	if (danger)
		gtk_widget_add_css_class(b, "danger");
	gtk_button_set_has_frame(GTK_BUTTON(b), FALSE);
	g_object_set_data(G_OBJECT(b), "act", GINT_TO_POINTER(act));
	g_signal_connect(b, "clicked", G_CALLBACK(on_track_menu_action), c);
	gtk_box_append(GTK_BOX(box), b);
}

static void open_track_popover(GtkWidget *anchor, const char *path,
			       const char *pl_id, int row_idx)
{
	GtkWidget *pop = gtk_popover_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	struct track_menu_ctx *c = g_new0(struct track_menu_ctx, 1);
	char *fn = fname_of_path(path);
	bool fav = favorites_contains(&app.favorites, fn);
	guint i;

	c->path = g_strdup(path);
	c->pl_id = pl_id ? g_strdup(pl_id) : NULL;
	c->row_idx = row_idx;

	if (app.playlists.items && app.playlists.items->len > 0) {
		GtkWidget *hdr = gtk_label_new("添加到歌单");

		gtk_widget_add_css_class(hdr, "muted");
		gtk_label_set_xalign(GTK_LABEL(hdr), 0.0);
		gtk_box_append(GTK_BOX(box), hdr);
		for (i = 0; i < app.playlists.items->len; ++i) {
			struct playlist_item *pl = g_ptr_array_index(
				app.playlists.items, i);
			char lb[160];
			GtkWidget *b;

			g_snprintf(lb, sizeof(lb), "  + %s", pl->name);
			b = gtk_button_new_with_label(lb);
			gtk_widget_add_css_class(b, "menu-item");
			g_object_set_data(G_OBJECT(b), "pl-idx",
					  GINT_TO_POINTER((int)i));
			g_signal_connect(b, "clicked",
					 G_CALLBACK(on_add_to_pl_item), c);
			gtk_box_append(GTK_BOX(box), b);
		}
	}

	if (pl_id)
		add_menu_btn(box, "从当前歌单移除", 6, c, false);
	add_menu_btn(box, fav ? "取消收藏" : "添加到收藏", 1, c, false);
	add_menu_btn(box, "下一首播放", 13, c, false);
	add_menu_btn(box, "加入待播队列", 14, c, false);
	add_menu_btn(box, "更换封面", 2, c, false);
	add_menu_btn(box, "恢复默认封面", 3, c, false);
	add_menu_btn(box, "导入歌词 (.lrc)", 4, c, false);
	add_menu_btn(box, "匹配/翻译双语歌词", 5, c, false);
	add_menu_btn(box, "编辑标签 (#标签)", 15, c, false);
	add_menu_btn(box, "无损裁剪片头/片尾", 16, c, false);
	add_menu_btn(box, "重命名曲目", 7, c, false);
	add_menu_btn(box, "导出音频文件", 8, c, false);
	add_menu_btn(box, "打开所在目录", 9, c, false);
	add_menu_btn(box, "上移一位", 10, c, false);
	add_menu_btn(box, "下移一位", 11, c, false);
	add_menu_btn(box, "删除曲目", 12, c, true);

	g_object_set_data_full(G_OBJECT(pop), "tmenu-ctx", c,
			       track_menu_ctx_free);
	gtk_popover_set_child(GTK_POPOVER(pop), box);
	gtk_widget_set_parent(pop, anchor);
	g_signal_connect(pop, "closed", G_CALLBACK(gtk_widget_unparent), NULL);
	gtk_popover_popup(GTK_POPOVER(pop));
	g_free(fn);
}

/* ---------- 导航与三大封面入口首页 ---------- */

static void navigate_to(enum app_page page, const char *pl_id)
{
	bool forward = page >= app.page;

	app.page = page;
	if (page == PAGE_PLAYLIST_DETAIL && pl_id) {
		g_free(app.active_pl_id);
		app.active_pl_id = g_strdup(pl_id);
	}

	gtk_stack_set_transition_type(
		GTK_STACK(app.page_stack),
		forward ? GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT
			: GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);

	switch (page) {
	case PAGE_HOME:
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "♪  LumiGTK");
		gtk_stack_set_visible_child_name(GTK_STACK(app.page_stack),
						 "home");
		break;
	case PAGE_PLAYLISTS:
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "← 返回首页");
		gtk_stack_set_visible_child_name(GTK_STACK(app.page_stack),
						 "playlists");
		break;
	case PAGE_PLAYLIST_DETAIL:
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "← 返回歌单");
		gtk_stack_set_visible_child_name(GTK_STACK(app.page_stack),
						 "pl_detail");
		break;
	case PAGE_FAVORITES:
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "← 返回首页");
		gtk_stack_set_visible_child_name(GTK_STACK(app.page_stack),
						 "favorites");
		break;
	case PAGE_LIBRARY:
		gtk_button_set_label(GTK_BUTTON(app.btn_left), "← 返回首页");
		gtk_stack_set_visible_child_name(GTK_STACK(app.page_stack),
						 "library");
		break;
	}
	rebuild_current_view();
}

static void on_left_header_clicked(GtkWidget *w, gpointer u)
{
	if (app.np_open) {
		close_now_playing();
		return;
	}
	switch (app.page) {
	case PAGE_HOME:
		open_settings_dialog();
		break;
	case PAGE_PLAYLIST_DETAIL:
		navigate_to(PAGE_PLAYLISTS, NULL);
		break;
	default:
		navigate_to(PAGE_HOME, NULL);
		break;
	}
}

static char *resolve_playlist_display_cover(const struct playlist_item *pl)
{
	char *cov;
	guint i;

	if (!pl || playlists_cover_is_none(pl))
		return NULL;
	cov = playlists_cover_path(pl);
	if (cov)
		return cov;
	for (i = 0; pl->tracks && i < pl->tracks->len; ++i) {
		cov = covers_get_path(g_ptr_array_index(pl->tracks, i), NULL);
		if (cov)
			return cov;
	}
	return NULL;
}

static char *resolve_home_fallback_cover(enum home_card_kind k);

static void on_home_card_menu_act(GtkWidget *btn, gpointer p)
{
	int packed = GPOINTER_TO_INT(p);
	enum home_card_kind k = (enum home_card_kind)(packed & 0xF);
	int act = packed >> 4;
	GtkWidget *pop = gtk_widget_get_ancestor(btn, GTK_TYPE_POPOVER);

	if (pop)
		gtk_popover_popdown(GTK_POPOVER(pop));
	if (act == 1) {
		GtkFileDialog *fd = make_file_dialog("选择入口封面", "图片",
						     img_suffixes);

		gtk_file_dialog_open(fd, GTK_WINDOW(app.window), app.win_cancel,
				     on_home_cover_chosen,
				     GINT_TO_POINTER((int)k));
	} else if (act == 2) {
		char *cur = resolve_home_fallback_cover(k);

		if (!cur) {
			set_status("当前卡片为无图初始封面，请先“更换封面并裁剪”");
			return;
		}
		{
			struct home_crop_ctx *ctx =
				g_new0(struct home_crop_ctx, 1);

			ctx->kind = k;
			ctx->img_path = cur;
			lumi_open_crop_dialog(
				GTK_WINDOW(app.window), "调整当前入口封面位置",
				cur, 1.0f, false, on_home_cover_cropped,
				ctx, home_crop_ctx_free);
		}
	} else if (act == 3) {
		if (home_cover_set_none(k)) {
			set_status("已切换为初始无图封面");
			rebuild_current_view();
		}
	} else {
		if (home_cover_clear(k)) {
			set_status("已恢复自动跟随封面");
			rebuild_current_view();
		} else {
			set_status("当前已处于自动跟随封面模式");
		}
	}
}

static void open_home_card_menu(GtkWidget *anchor, enum home_card_kind k)
{
	GtkWidget *pop = gtk_popover_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	GtkWidget *b1 = gtk_button_new_with_label("更换封面并裁剪");
	GtkWidget *b2 = gtk_button_new_with_label("调整当前封面位置");
	GtkWidget *b3 = gtk_button_new_with_label("切换初始封面（无图）");
	GtkWidget *b4 = gtk_button_new_with_label("恢复自动跟随封面");

	gtk_widget_add_css_class(b1, "menu-item");
	gtk_widget_add_css_class(b2, "menu-item");
	gtk_widget_add_css_class(b3, "menu-item");
	gtk_widget_add_css_class(b4, "menu-item");
	g_signal_connect(b1, "clicked", G_CALLBACK(on_home_card_menu_act),
			 GINT_TO_POINTER((1 << 4) | (int)k));
	g_signal_connect(b2, "clicked", G_CALLBACK(on_home_card_menu_act),
			 GINT_TO_POINTER((2 << 4) | (int)k));
	g_signal_connect(b3, "clicked", G_CALLBACK(on_home_card_menu_act),
			 GINT_TO_POINTER((3 << 4) | (int)k));
	g_signal_connect(b4, "clicked", G_CALLBACK(on_home_card_menu_act),
			 GINT_TO_POINTER((4 << 4) | (int)k));
	gtk_box_append(GTK_BOX(box), b1);
	gtk_box_append(GTK_BOX(box), b2);
	gtk_box_append(GTK_BOX(box), b3);
	gtk_box_append(GTK_BOX(box), b4);
	gtk_popover_set_child(GTK_POPOVER(pop), box);
	gtk_widget_set_parent(pop, anchor);
	g_signal_connect(pop, "closed", G_CALLBACK(gtk_widget_unparent), NULL);
	gtk_popover_popup(GTK_POPOVER(pop));
}

static void on_home_card_clicked(GtkGestureClick *g, int n, double x, double y,
				 gpointer p)
{
	enum home_card_kind k = (enum home_card_kind)GPOINTER_TO_INT(p);

	if (k == HOME_CARD_PLAYLISTS)
		navigate_to(PAGE_PLAYLISTS, NULL);
	else if (k == HOME_CARD_FAVORITES)
		navigate_to(PAGE_FAVORITES, NULL);
	else
		navigate_to(PAGE_LIBRARY, NULL);
}

static void on_home_card_rclick(GtkGestureClick *g, int n, double x, double y,
				gpointer p)
{
	GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));

	open_home_card_menu(w, (enum home_card_kind)GPOINTER_TO_INT(p));
}

static void on_home_card_dots(GtkWidget *btn, gpointer p)
{
	open_home_card_menu(btn, (enum home_card_kind)GPOINTER_TO_INT(p));
}

static char *resolve_home_fallback_cover(enum home_card_kind k)
{
	char *custom;
	guint i;

	if (home_cover_is_none(k))
		return NULL;
	custom = home_cover_get(k);
	if (custom)
		return custom;
	if (k == HOME_CARD_PLAYLISTS && app.playlists.items) {
		for (i = 0; i < app.playlists.items->len; ++i) {
			struct playlist_item *pl = g_ptr_array_index(
				app.playlists.items, i);
			char *c = resolve_playlist_display_cover(pl);

			if (c)
				return c;
		}
	} else if (k == HOME_CARD_FAVORITES && app.favorites.tracks) {
		for (i = 0; i < app.favorites.tracks->len; ++i) {
			char *c = covers_get_path(
				g_ptr_array_index(app.favorites.tracks, i), NULL);

			if (c)
				return c;
		}
	} else if (k == HOME_CARD_LIBRARY && app.tracks) {
		for (i = 0; i < app.tracks->len; ++i) {
			char *fn = fname_of_path(g_ptr_array_index(app.tracks, i));
			char *c = covers_get_path(fn, NULL);

			g_free(fn);
			if (c)
				return c;
		}
	}
	return NULL;
}

static GtkWidget *build_home_card(enum home_card_kind k, const char *title,
				  const char *sub)
{
	GtkWidget *ov = gtk_overlay_new();
	GtkWidget *art = lumi_backdrop_new();
	GtkWidget *txt_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	GtkWidget *t_lbl = gtk_label_new(title);
	GtkWidget *s_lbl = gtk_label_new(sub);
	GtkWidget *dots = gtk_button_new_with_label("⋮");
	GtkGesture *lclk = gtk_gesture_click_new();
	GtkGesture *rclk = gtk_gesture_click_new();
	char *cov = resolve_home_fallback_cover(k);

	gtk_widget_add_css_class(ov, "home-card");
	gtk_widget_set_overflow(ov, GTK_OVERFLOW_HIDDEN);
	gtk_widget_set_hexpand(ov, TRUE);
	gtk_widget_set_vexpand(ov, TRUE);
	gtk_widget_set_size_request(ov, 220, 260);

	lumi_backdrop_set_image_path(art, cov, true, &app.pal);
	if (k == HOME_CARD_PLAYLISTS)
		lumi_backdrop_set_card_fallback(art, app.pal.primary_container,
						app.pal.on_primary_container,
						LUMI_ICON_PLAYLISTS);
	else if (k == HOME_CARD_FAVORITES)
		lumi_backdrop_set_card_fallback(art, app.pal.tertiary_container,
						app.pal.on_tertiary_container,
						LUMI_ICON_HEART);
	else
		lumi_backdrop_set_card_fallback(art, app.pal.secondary_container,
						app.pal.on_secondary_container,
						LUMI_ICON_LIBRARY);
	g_free(cov);
	gtk_overlay_set_child(GTK_OVERLAY(ov), art);

	gtk_widget_add_css_class(t_lbl, "home-card-title");
	gtk_widget_add_css_class(s_lbl, "home-card-sub");
	gtk_label_set_xalign(GTK_LABEL(t_lbl), 0.0);
	gtk_label_set_xalign(GTK_LABEL(s_lbl), 0.0);
	gtk_widget_set_valign(txt_box, GTK_ALIGN_END);
	gtk_widget_set_halign(txt_box, GTK_ALIGN_START);
	gtk_widget_set_margin_start(txt_box, 20);
	gtk_widget_set_margin_bottom(txt_box, 18);
	gtk_widget_set_can_target(txt_box, FALSE);
	gtk_box_append(GTK_BOX(txt_box), t_lbl);
	gtk_box_append(GTK_BOX(txt_box), s_lbl);
	gtk_overlay_add_overlay(GTK_OVERLAY(ov), txt_box);

	gtk_widget_add_css_class(dots, "m3-ghost");
	gtk_widget_set_halign(dots, GTK_ALIGN_END);
	gtk_widget_set_valign(dots, GTK_ALIGN_START);
	gtk_widget_set_margin_top(dots, 10);
	gtk_widget_set_margin_end(dots, 10);
	g_signal_connect(dots, "clicked", G_CALLBACK(on_home_card_dots),
			 GINT_TO_POINTER((int)k));
	gtk_overlay_add_overlay(GTK_OVERLAY(ov), dots);

	gtk_widget_set_cursor_from_name(art, "pointer");
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(lclk),
				      GDK_BUTTON_PRIMARY);
	g_signal_connect(lclk, "pressed", G_CALLBACK(on_home_card_clicked),
			 GINT_TO_POINTER((int)k));
	gtk_widget_add_controller(art, GTK_EVENT_CONTROLLER(lclk));

	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rclk),
				      GDK_BUTTON_SECONDARY);
	g_signal_connect(rclk, "pressed", G_CALLBACK(on_home_card_rclick),
			 GINT_TO_POINTER((int)k));
	gtk_widget_add_controller(art, GTK_EVENT_CONTROLLER(rclk));
	return ov;
}

static void rebuild_home_page(void)
{
	GtkWidget *ch;
	GtkWidget *grid = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
	char s1[64], s2[64], s3[64];

	while ((ch = gtk_widget_get_first_child(app.home_box)))
		gtk_box_remove(GTK_BOX(app.home_box), ch);

	g_snprintf(s1, sizeof(s1), "%u 个自定义歌单",
		   app.playlists.items ? app.playlists.items->len : 0U);
	g_snprintf(s2, sizeof(s2), "%u 首喜爱曲目",
		   app.favorites.tracks ? app.favorites.tracks->len : 0U);
	g_snprintf(s3, sizeof(s3), "%u 首本地曲目", app.tracks->len);

	gtk_box_set_homogeneous(GTK_BOX(grid), TRUE);
	gtk_widget_set_vexpand(grid, TRUE);
	gtk_widget_set_valign(grid, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_start(grid, 20);
	gtk_widget_set_margin_end(grid, 20);
	gtk_box_append(GTK_BOX(grid),
		       build_home_card(HOME_CARD_PLAYLISTS, "歌单", s1));
	gtk_box_append(GTK_BOX(grid),
		       build_home_card(HOME_CARD_FAVORITES, "收藏", s2));
	gtk_box_append(GTK_BOX(grid),
		       build_home_card(HOME_CARD_LIBRARY, "曲库", s3));
	gtk_box_append(GTK_BOX(app.home_box), grid);
}

/* ---------- 通用无框曲目行构建 ---------- */

struct row_play_ctx {
	GPtrArray	*scope;		/* char * 完整路径 */
	int		idx;
	char		*pl_id;
};

static void row_play_ctx_free(gpointer p)
{
	struct row_play_ctx *c = p;

	if (c->scope)
		g_ptr_array_unref(c->scope);
	g_free(c->pl_id);
	g_free(c);
}

static void on_track_row_click(GtkGestureClick *g, int n, double x, double y,
			       gpointer p)
{
	struct row_play_ctx *c = p;

	if (!c || c->idx < 0 || c->idx >= (int)c->scope->len)
		return;
	if (app.page == PAGE_LIBRARY && app.multi_mode && app.multi_sel) {
		const char *path = g_ptr_array_index(c->scope, c->idx);
		char *fn = fname_of_path(path);

		if (g_hash_table_contains(app.multi_sel, fn))
			g_hash_table_remove(app.multi_sel, fn);
		else
			g_hash_table_add(app.multi_sel, g_strdup(fn));
		g_free(fn);
		rebuild_current_view();
		return;
	}
	queue_set_tracks(&app.queue, (const char *const *)c->scope->pdata,
			 (int)c->scope->len);
	play_track_path(g_ptr_array_index(c->scope, c->idx), 0, false);
}

static void on_track_row_rclick(GtkGestureClick *g, int n, double x, double y,
				gpointer p)
{
	struct row_play_ctx *c = p;
	GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));

	if (c && c->idx >= 0 && c->idx < (int)c->scope->len)
		open_track_popover(w, g_ptr_array_index(c->scope, c->idx),
				   c->pl_id, c->idx);
}

static void on_track_row_dots(GtkWidget *btn, gpointer p)
{
	struct row_play_ctx *c = p;

	if (!c || c->idx < 0 || c->idx >= (int)c->scope->len)
		return;
	if (app.page == PAGE_LIBRARY && app.multi_mode && app.multi_sel) {
		const char *path = g_ptr_array_index(c->scope, c->idx);
		char *fn = fname_of_path(path);

		if (g_hash_table_contains(app.multi_sel, fn))
			g_hash_table_remove(app.multi_sel, fn);
		else
			g_hash_table_add(app.multi_sel, g_strdup(fn));
		g_free(fn);
		rebuild_current_view();
		return;
	}
	open_track_popover(btn, g_ptr_array_index(c->scope, c->idx),
			   c->pl_id, c->idx);
}

static void populate_track_rows(GtkWidget *container, GPtrArray *scope,
				const char *pl_id, const char *empty_hint)
{
	guint i;

	if (scope->len == 0) {
		GtkWidget *lbl = gtk_label_new(empty_hint);

		gtk_widget_add_css_class(lbl, "muted");
		gtk_widget_set_margin_top(lbl, 48);
		gtk_box_append(GTK_BOX(container), lbl);
		return;
	}
	for (i = 0; i < scope->len; ++i) {
		const char *path = g_ptr_array_index(scope, i);
		char *fn = fname_of_path(path);
		char *title = title_of_path(path);
		char *cov = covers_get_path(fn, NULL);
		GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
		GtkWidget *av = lumi_circle_avatar_new(cov, 36, &app.pal);
		GtkWidget *lbl = gtk_label_new(title);
		GtkWidget *dots = gtk_button_new_with_label("⋮");
		GtkGesture *lclk = gtk_gesture_click_new();
		GtkGesture *rclk = gtk_gesture_click_new();
		struct row_play_ctx *c = g_new0(struct row_play_ctx, 1);

		bool in_multi = (app.page == PAGE_LIBRARY && app.multi_mode &&
				 !pl_id && app.multi_sel != NULL);
		bool checked = in_multi &&
			       g_hash_table_contains(app.multi_sel, fn);

		c->scope = g_ptr_array_ref(scope);
		c->idx = (int)i;
		c->pl_id = pl_id ? g_strdup(pl_id) : NULL;

		gtk_widget_add_css_class(row, "track-row");
		if (checked || (app.playing && strcmp(app.playing, path) == 0))
			gtk_widget_add_css_class(row, "selected");

		gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
		gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
		gtk_widget_set_hexpand(lbl, TRUE);
		gtk_widget_add_css_class(dots, "m3-ghost");
		if (in_multi)
			gtk_button_set_label(GTK_BUTTON(dots),
					     checked ? "☑" : "☐");

		gtk_box_append(GTK_BOX(row), av);
		gtk_box_append(GTK_BOX(row), lbl);
		gtk_box_append(GTK_BOX(row), dots);

		g_object_set_data_full(G_OBJECT(row), "row-ctx", c,
				       row_play_ctx_free);
		g_signal_connect(dots, "clicked",
				 G_CALLBACK(on_track_row_dots), c);

		gtk_widget_set_cursor_from_name(row, "pointer");
		gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(lclk),
					      GDK_BUTTON_PRIMARY);
		g_signal_connect(lclk, "pressed",
				 G_CALLBACK(on_track_row_click), c);
		gtk_widget_add_controller(lbl, GTK_EVENT_CONTROLLER(lclk));
		{
			GtkGesture *av_lclk = gtk_gesture_click_new();

			gtk_gesture_single_set_button(
				GTK_GESTURE_SINGLE(av_lclk), GDK_BUTTON_PRIMARY);
			g_signal_connect(av_lclk, "pressed",
					 G_CALLBACK(on_track_row_click), c);
			gtk_widget_add_controller(
				av, GTK_EVENT_CONTROLLER(av_lclk));
		}

		gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rclk),
					      GDK_BUTTON_SECONDARY);
		g_signal_connect(rclk, "pressed",
				 G_CALLBACK(on_track_row_rclick), c);
		gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(rclk));

		gtk_box_append(GTK_BOX(container), row);
		g_free(cov);
		g_free(title);
		g_free(fn);
	}
}

/* ---------- 歌单总览页与歌单详情页 ---------- */

static void on_create_pl_ok(const char *name, void *unused)
{
	if (playlists_create(&app.playlists, name) >= 0) {
		set_status("已创建歌单");
		rebuild_current_view();
	} else {
		set_status("歌单名称不能为空");
	}
}

static void on_new_playlist_btn(GtkWidget *w, gpointer u)
{
	lumi_open_name_dialog(GTK_WINDOW(app.window), "新建歌单", "",
			      "输入歌单名称", "创建", on_create_pl_ok,
			      NULL, NULL);
}

static void on_rename_pl_ok(const char *name, void *p)
{
	char *pl_id = p;
	int idx = find_playlist_idx(pl_id);

	if (idx >= 0 && playlists_rename(&app.playlists, idx, name)) {
		set_status("已更新歌单名称");
		rebuild_current_view();
	}
}

static void on_delete_pl_ok(void *p)
{
	char *pl_id = p;
	int idx = find_playlist_idx(pl_id);

	if (idx >= 0 && playlists_delete(&app.playlists, idx)) {
		set_status("已删除歌单");
		if (app.page == PAGE_PLAYLIST_DETAIL &&
		    g_strcmp0(app.active_pl_id, pl_id) == 0)
			navigate_to(PAGE_PLAYLISTS, NULL);
		else
			rebuild_current_view();
	}
}

static void on_pl_menu_act(GtkWidget *btn, gpointer p)
{
	/* 先深拷贝 pl_id，再 popdown 防止 GTK4 同步 closed -> unparent 释放 pop 数据 */
	char *pl_id_owned = g_strdup((const char *)p);
	int act = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "act"));
	int idx = find_playlist_idx(pl_id_owned);
	GtkWidget *pop = gtk_widget_get_ancestor(btn, GTK_TYPE_POPOVER);

	if (pop)
		gtk_popover_popdown(GTK_POPOVER(pop));
	if (idx < 0) {
		g_free(pl_id_owned);
		return;
	}
	if (act == 1) {
		struct playlist_item *pl = g_ptr_array_index(app.playlists.items,
							     idx);

		lumi_open_name_dialog(GTK_WINDOW(app.window), "重命名歌单",
				      pl->name, "输入新名称", "确定",
				      on_rename_pl_ok, g_strdup(pl_id_owned),
				      g_free);
	} else if (act == 2) {
		pick_playlist_cover(pl_id_owned);
	} else if (act == 3) {
		struct playlist_item *pl = g_ptr_array_index(app.playlists.items,
							     idx);
		char *cur = resolve_playlist_display_cover(pl);

		if (!cur) {
			set_status("该歌单当前无图片封面，请先选择“更换封面并裁剪”");
		} else {
			struct pl_crop_ctx *ctx = g_new0(struct pl_crop_ctx, 1);

			ctx->pl_id = g_strdup(pl_id_owned);
			ctx->img_path = cur;
			lumi_open_crop_dialog(
				GTK_WINDOW(app.window), "调整当前歌单封面位置",
				cur, 1.0f, true, on_pl_cover_cropped,
				ctx, pl_crop_ctx_free);
		}
	} else if (act == 4) {
		if (playlists_set_cover_none(&app.playlists, idx)) {
			lumi_avatar_cache_clear();
			set_status("已切换为初始无图歌单封面");
			rebuild_current_view();
		}
	} else if (act == 5) {
		if (playlists_clear_cover(&app.playlists, idx)) {
			lumi_avatar_cache_clear();
			set_status("已恢复自动跟随歌单曲目封面");
			rebuild_current_view();
		} else {
			set_status("当前已处于自动跟随封面模式");
		}
	} else if (act == 6) {
		struct playlist_item *pl = g_ptr_array_index(app.playlists.items,
							     idx);
		char msg[256];

		g_snprintf(msg, sizeof(msg),
			   "确定要删除歌单“%s”吗？（不会删除曲库原音频）",
			   pl->name);
		lumi_open_confirm_delete(GTK_WINDOW(app.window), "删除歌单",
					 msg, on_delete_pl_ok,
					 g_strdup(pl_id_owned), g_free);
	}
	g_free(pl_id_owned);
}

static void open_playlist_popover(GtkWidget *anchor, const char *pl_id)
{
	GtkWidget *pop = gtk_popover_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	static const char *const labels[6] = {
		"重命名歌单",
		"更换封面并裁剪",
		"调整当前封面位置",
		"切换初始封面（无图）",
		"恢复自动跟随封面",
		"删除歌单",
	};
	char *copy = g_strdup(pl_id);
	int i;

	for (i = 0; i < 6; ++i) {
		GtkWidget *b = gtk_button_new_with_label(labels[i]);

		gtk_widget_add_css_class(b, "menu-item");
		if (i == 5)
			gtk_widget_add_css_class(b, "danger");
		g_object_set_data(G_OBJECT(b), "act", GINT_TO_POINTER(i + 1));
		g_signal_connect(b, "clicked", G_CALLBACK(on_pl_menu_act),
				 copy);
		gtk_box_append(GTK_BOX(box), b);
	}
	g_object_set_data_full(G_OBJECT(pop), "pl-id", copy, g_free);
	gtk_popover_set_child(GTK_POPOVER(pop), box);
	gtk_widget_set_parent(pop, anchor);
	g_signal_connect(pop, "closed", G_CALLBACK(gtk_widget_unparent), NULL);
	gtk_popover_popup(GTK_POPOVER(pop));
}

static void on_pl_row_open(GtkGestureClick *g, int n, double x, double y,
			   gpointer p)
{
	navigate_to(PAGE_PLAYLIST_DETAIL, (const char *)p);
}

static void on_pl_avatar_click(GtkGestureClick *g, int n, double x, double y,
			       gpointer p)
{
	pick_playlist_cover((const char *)p);
}

static void on_pl_dots_click(GtkWidget *btn, gpointer p)
{
	open_playlist_popover(btn, (const char *)p);
}

static void rebuild_playlists_page(void)
{
	GtkWidget *ch;
	GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget *title;
	GtkWidget *add_btn = gtk_button_new_with_label("+ 添加新歌单");
	GtkWidget *scr = gtk_scrolled_window_new();
	GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	char tbuf[64];
	guint i;

	while ((ch = gtk_widget_get_first_child(app.playlists_box)))
		gtk_box_remove(GTK_BOX(app.playlists_box), ch);

	g_snprintf(tbuf, sizeof(tbuf), "我的歌单 (%u)",
		   app.playlists.items ? app.playlists.items->len : 0U);
	title = gtk_label_new(tbuf);
	gtk_widget_add_css_class(title, "page-title");
	gtk_label_set_xalign(GTK_LABEL(title), 0.0);
	gtk_widget_set_hexpand(title, TRUE);
	gtk_widget_add_css_class(add_btn, "m3-pill-primary");
	g_signal_connect(add_btn, "clicked",
			 G_CALLBACK(on_new_playlist_btn), NULL);
	gtk_box_append(GTK_BOX(hdr), title);
	gtk_box_append(GTK_BOX(hdr), add_btn);
	gtk_box_append(GTK_BOX(app.playlists_box), hdr);

	gtk_widget_add_css_class(scr, "frameless-scroll");
	gtk_widget_set_vexpand(scr, TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scr), list);
	gtk_box_append(GTK_BOX(app.playlists_box), scr);

	if (!app.playlists.items || app.playlists.items->len == 0) {
		GtkWidget *e = gtk_label_new(
			"暂无歌单，点击右上角“+ 添加新歌单”创建");

		gtk_widget_add_css_class(e, "muted");
		gtk_widget_set_margin_top(e, 48);
		gtk_box_append(GTK_BOX(list), e);
		return;
	}

	for (i = 0; i < app.playlists.items->len; ++i) {
		struct playlist_item *pl = g_ptr_array_index(app.playlists.items,
							     i);
		char *cov = resolve_playlist_display_cover(pl);
		GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
		GtkWidget *av;
		GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
		GtkWidget *nm = gtk_label_new(pl->name);
		char sbuf[48];
		GtkWidget *sub;
		GtkWidget *dots = gtk_button_new_with_label("⋮");
		GtkGesture *av_clk = gtk_gesture_click_new();
		GtkGesture *open_clk = gtk_gesture_click_new();

		av = lumi_circle_avatar_new(cov, 46, &app.pal);
		g_free(cov);

		g_snprintf(sbuf, sizeof(sbuf), "%u 首曲目", pl->tracks->len);
		sub = gtk_label_new(sbuf);
		gtk_label_set_xalign(GTK_LABEL(nm), 0.0);
		gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
		gtk_widget_add_css_class(nm, "now-title");
		gtk_widget_add_css_class(sub, "muted");
		gtk_widget_set_hexpand(col, TRUE);
		gtk_box_append(GTK_BOX(col), nm);
		gtk_box_append(GTK_BOX(col), sub);

		gtk_widget_add_css_class(row, "pl-row");
		gtk_widget_add_css_class(dots, "m3-ghost");

		{
			char *id_copy = g_strdup(pl->id);

			g_object_set_data_full(G_OBJECT(row), "pl-id-owned",
					       id_copy, g_free);
			g_signal_connect(av_clk, "pressed",
					 G_CALLBACK(on_pl_avatar_click),
					 id_copy);
			gtk_widget_add_controller(
				av, GTK_EVENT_CONTROLLER(av_clk));
			g_signal_connect(open_clk, "pressed",
					 G_CALLBACK(on_pl_row_open), id_copy);
			gtk_widget_add_controller(
				col, GTK_EVENT_CONTROLLER(open_clk));
			g_signal_connect(dots, "clicked",
					 G_CALLBACK(on_pl_dots_click), id_copy);
		}

		gtk_box_append(GTK_BOX(row), av);
		gtk_box_append(GTK_BOX(row), col);
		gtk_box_append(GTK_BOX(row), dots);
		gtk_box_append(GTK_BOX(list), row);
	}
}

static void on_pl_add_tracks_cb(GPtrArray *selected, void *p)
{
	char *pl_id = p;
	int pidx = find_playlist_idx(pl_id);
	int added = 0;
	guint i;

	if (pidx < 0)
		return;
	for (i = 0; i < selected->len; ++i) {
		if (playlists_add_track(&app.playlists, pidx,
					g_ptr_array_index(selected, i)) == 1)
			++added;
	}
	if (added > 0) {
		char msg[96];

		g_snprintf(msg, sizeof(msg), "已添加 %d 首曲目到歌单", added);
		set_status(msg);
		rebuild_current_view();
	}
}

static void on_pl_detail_add_btn(GtkWidget *w, gpointer p)
{
	const char *pl_id = p;
	int pidx = find_playlist_idx(pl_id);

	if (pidx < 0)
		return;
	lumi_open_add_tracks_dialog(
		GTK_WINDOW(app.window),
		g_ptr_array_index(app.playlists.items, pidx),
		app.tracks, &app.pal, on_pl_add_tracks_cb,
		g_strdup(pl_id), g_free);
}

static void on_play_all_scope(GtkWidget *w, gpointer p)
{
	GPtrArray *scope = p;

	if (!scope || scope->len == 0)
		return;
	queue_set_tracks(&app.queue, (const char *const *)scope->pdata,
			 (int)scope->len);
	play_track_path(g_ptr_array_index(scope, 0), 0, false);
}

static void rebuild_pl_detail_page(void)
{
	GtkWidget *ch;
	int pidx = find_playlist_idx(app.active_pl_id);
	struct playlist_item *pl;
	GPtrArray *scope;
	GtkWidget *hdr, *av, *col, *nm, *sub, *play_all, *add_btn, *dots;
	GtkWidget *scr, *list;
	GtkGesture *av_clk;
	char *cov;
	char sbuf[48];
	guint i;

	while ((ch = gtk_widget_get_first_child(app.pl_detail_box)))
		gtk_box_remove(GTK_BOX(app.pl_detail_box), ch);

	if (pidx < 0)
		return;
	pl = g_ptr_array_index(app.playlists.items, pidx);
	scope = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < pl->tracks->len; ++i) {
		const char *p = find_track_by_fname(
			g_ptr_array_index(pl->tracks, i));

		if (p)
			g_ptr_array_add(scope, g_strdup(p));
	}

	hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	{
		char *pl_id_owned = g_strdup(pl->id);

		g_object_set_data_full(G_OBJECT(hdr), "pl-id-owned",
				       pl_id_owned, g_free);
		cov = resolve_playlist_display_cover(pl);
		av = lumi_circle_avatar_new(cov, 54, &app.pal);
		g_free(cov);
		av_clk = gtk_gesture_click_new();
		g_signal_connect(av_clk, "pressed",
				 G_CALLBACK(on_pl_avatar_click), pl_id_owned);
		gtk_widget_add_controller(av, GTK_EVENT_CONTROLLER(av_clk));

		col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
		nm = gtk_label_new(pl->name);
		g_snprintf(sbuf, sizeof(sbuf), "共 %u 首曲目", scope->len);
		sub = gtk_label_new(sbuf);
		gtk_widget_add_css_class(nm, "page-title");
		gtk_widget_add_css_class(sub, "muted");
		gtk_label_set_xalign(GTK_LABEL(nm), 0.0);
		gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
		gtk_widget_set_hexpand(col, TRUE);
		gtk_box_append(GTK_BOX(col), nm);
		gtk_box_append(GTK_BOX(col), sub);

		play_all = gtk_button_new_with_label("▶ 播放全部");
		add_btn = gtk_button_new_with_label("+ 添加歌曲");
		dots = gtk_button_new_with_label("⋮");
		gtk_widget_add_css_class(play_all, "m3-pill-primary");
		gtk_widget_add_css_class(add_btn, "m3-pill-tonal");
		gtk_widget_add_css_class(dots, "m3-ghost");
		gtk_widget_set_sensitive(play_all, scope->len > 0);
		g_object_set_data_full(G_OBJECT(play_all), "scope-ref",
				       g_ptr_array_ref(scope),
				       (GDestroyNotify)g_ptr_array_unref);
		g_signal_connect(play_all, "clicked",
				 G_CALLBACK(on_play_all_scope), scope);
		g_signal_connect(add_btn, "clicked",
				 G_CALLBACK(on_pl_detail_add_btn), pl_id_owned);
		g_signal_connect(dots, "clicked",
				 G_CALLBACK(on_pl_dots_click), pl_id_owned);
	}

	gtk_box_append(GTK_BOX(hdr), av);
	gtk_box_append(GTK_BOX(hdr), col);
	gtk_box_append(GTK_BOX(hdr), play_all);
	gtk_box_append(GTK_BOX(hdr), add_btn);
	gtk_box_append(GTK_BOX(hdr), dots);
	gtk_box_append(GTK_BOX(app.pl_detail_box), hdr);

	scr = gtk_scrolled_window_new();
	list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	gtk_widget_add_css_class(scr, "frameless-scroll");
	gtk_widget_set_vexpand(scr, TRUE);
	populate_track_rows(list, scope, pl->id,
			    "歌单还没有歌曲，点击上方“+ 添加歌曲”从曲库直接挑选");
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scr), list);
	gtk_box_append(GTK_BOX(app.pl_detail_box), scr);
	g_ptr_array_unref(scope);
}

/* ---------- 我的收藏页与本地曲库页 ---------- */

static GPtrArray *filter_tracks_by_query(GPtrArray *src, const char *raw_q)
{
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	char *q = g_utf8_strdown(raw_q ? raw_q : "", -1);
	guint i;

	g_strstrip(q);
	for (i = 0; i < src->len; ++i) {
		const char *p = g_ptr_array_index(src, i);

		if (*q) {
			char *t = title_of_path(p);
			char *fn = fname_of_path(p);
			char *low = g_utf8_strdown(t, -1);
			bool hit;

			if (q[0] == '#' && q[1])
				hit = meta_track_has_tag(fn, q + 1);
			else
				hit = strstr(low, q) != NULL ||
				      meta_track_has_tag(fn, q);

			g_free(low);
			g_free(fn);
			g_free(t);
			if (!hit)
				continue;
		}
		g_ptr_array_add(out, g_strdup(p));
	}
	g_free(q);
	return out;
}

static void rebuild_favorites_list(void)
{
	GtkWidget *ch;
	GtkWidget *list_box = g_object_get_data(G_OBJECT(app.favorites_box),
						"list-box");
	GtkWidget *title_lbl = g_object_get_data(G_OBJECT(app.favorites_box),
						 "title-lbl");
	GPtrArray *all_fav = g_ptr_array_new_with_free_func(g_free);
	GPtrArray *shown;
	char tbuf[64];
	guint i;

	if (!list_box) {
		g_ptr_array_unref(all_fav);
		return;
	}
	for (i = 0; app.favorites.tracks && i < app.favorites.tracks->len; ++i) {
		const char *p = find_track_by_fname(
			g_ptr_array_index(app.favorites.tracks, i));

		if (p)
			g_ptr_array_add(all_fav, g_strdup(p));
	}
	g_snprintf(tbuf, sizeof(tbuf), "我的收藏 (%u)", all_fav->len);
	if (title_lbl)
		gtk_label_set_text(GTK_LABEL(title_lbl), tbuf);

	shown = filter_tracks_by_query(
		all_fav,
		gtk_editable_get_text(GTK_EDITABLE(app.fav_search_entry)));
	while ((ch = gtk_widget_get_first_child(list_box)))
		gtk_box_remove(GTK_BOX(list_box), ch);
	populate_track_rows(
		list_box, shown, NULL,
		"暂无收藏曲目：在播放页点亮心形或通过曲目三点菜单加入收藏");
	g_ptr_array_unref(shown);
	g_ptr_array_unref(all_fav);
}

static const char *const smart_labels[5] = {
	"全部曲目", "最多播放", "最近常听", "最近导入", "从未听过",
};

static int cmp_smart_plays(gconstpointer a, gconstpointer b)
{
	const char *pa = *(char *const *)a;
	const char *pb = *(char *const *)b;
	char *fa = fname_of_path(pa);
	char *fb = fname_of_path(pb);
	uint32_t ca = 0, cb = 0;

	meta_get_track_stat(fa, &ca, NULL);
	meta_get_track_stat(fb, &cb, NULL);
	g_free(fa);
	g_free(fb);
	if (cb != ca)
		return cb > ca ? 1 : -1;
	return g_ascii_strcasecmp(pa, pb);
}

static int cmp_smart_recent_play(gconstpointer a, gconstpointer b)
{
	const char *pa = *(char *const *)a;
	const char *pb = *(char *const *)b;
	char *fa = fname_of_path(pa);
	char *fb = fname_of_path(pb);
	int64_t ta = 0, tb = 0;

	meta_get_track_stat(fa, NULL, &ta);
	meta_get_track_stat(fb, NULL, &tb);
	g_free(fa);
	g_free(fb);
	if (tb != ta)
		return tb > ta ? 1 : -1;
	return g_ascii_strcasecmp(pa, pb);
}

static int cmp_smart_recent_add(gconstpointer a, gconstpointer b)
{
	const char *pa = *(char *const *)a;
	const char *pb = *(char *const *)b;
	GStatBuf sa = { 0 }, sb = { 0 };

	g_stat(pa, &sa);
	g_stat(pb, &sb);
	if (sb.st_mtime != sa.st_mtime)
		return sb.st_mtime > sa.st_mtime ? 1 : -1;
	return g_ascii_strcasecmp(pa, pb);
}

static void rebuild_library_list(void)
{
	GtkWidget *ch;
	GtkWidget *list_box = g_object_get_data(G_OBJECT(app.library_box),
						"list-box");
	GtkWidget *title_lbl = g_object_get_data(G_OBJECT(app.library_box),
						 "title-lbl");
	GPtrArray *shown;
	char tbuf[96];

	if (!list_box)
		return;
	shown = filter_tracks_by_query(
		app.tracks,
		gtk_editable_get_text(GTK_EDITABLE(app.search_entry)));
	if (app.smart_filter > 0) {
		GPtrArray *flt = g_ptr_array_new_with_free_func(g_free);
		guint i;

		for (i = 0; i < shown->len; ++i) {
			const char *p = g_ptr_array_index(shown, i);
			char *fn = fname_of_path(p);
			uint32_t plays = 0;
			int64_t last_ep = 0;
			bool keep = true;

			meta_get_track_stat(fn, &plays, &last_ep);
			if (app.smart_filter == 1 && plays == 0)
				keep = false;
			else if (app.smart_filter == 2 && last_ep == 0)
				keep = false;
			else if (app.smart_filter == 4 && plays > 0)
				keep = false;
			if (keep)
				g_ptr_array_add(flt, g_strdup(p));
			g_free(fn);
		}
		if (app.smart_filter == 1)
			g_ptr_array_sort(flt, cmp_smart_plays);
		else if (app.smart_filter == 2)
			g_ptr_array_sort(flt, cmp_smart_recent_play);
		else if (app.smart_filter == 3)
			g_ptr_array_sort(flt, cmp_smart_recent_add);
		g_ptr_array_unref(shown);
		shown = flt;
	}
	g_snprintf(tbuf, sizeof(tbuf), "本地曲库 (%u)", shown->len);
	if (title_lbl)
		gtk_label_set_text(GTK_LABEL(title_lbl), tbuf);
	if (app.lib_smart_btn)
		gtk_button_set_label(GTK_BUTTON(app.lib_smart_btn),
				     smart_labels[app.smart_filter % 5]);
	if (app.lib_multi_btn)
		gtk_button_set_label(GTK_BUTTON(app.lib_multi_btn),
				     app.multi_mode ? "多选中" : "多选");
	if (app.lib_batch_bar)
		gtk_widget_set_visible(app.lib_batch_bar, app.multi_mode);

	while ((ch = gtk_widget_get_first_child(list_box)))
		gtk_box_remove(GTK_BOX(list_box), ch);
	populate_track_rows(
		list_box, shown, NULL,
		"曲库为空：复制 B 站 / 抖音 / 快手链接后点击右上角“导入”");
	g_ptr_array_unref(shown);
}

static void rebuild_current_view(void)
{
	switch (app.page) {
	case PAGE_HOME:
		rebuild_home_page();
		break;
	case PAGE_PLAYLISTS:
		rebuild_playlists_page();
		break;
	case PAGE_PLAYLIST_DETAIL:
		rebuild_pl_detail_page();
		break;
	case PAGE_FAVORITES:
		rebuild_favorites_list();
		break;
	case PAGE_LIBRARY:
		rebuild_library_list();
		break;
	}
}

/* ---------- 导入、设置回调与睡眠定时 ---------- */

static void on_import_progress_cb(double frac, const char *text, void *unused)
{
	if (app.closing || !app.window)
		return;
	gtk_widget_set_visible(app.bot_imp_bar, TRUE);
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.bot_imp_bar), frac);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.bot_imp_bar), text);
	set_status(text);
}

static void set_import_btn_state(bool importing)
{
	if (!app.btn_import)
		return;
	if (importing) {
		gtk_button_set_label(GTK_BUTTON(app.btn_import), "取消导入");
		gtk_widget_remove_css_class(app.btn_import, "m3-pill-primary");
		gtk_widget_add_css_class(app.btn_import, "m3-pill-danger");
	} else {
		gtk_button_set_label(GTK_BUTTON(app.btn_import), "导入");
		gtk_widget_remove_css_class(app.btn_import, "m3-pill-danger");
		gtk_widget_add_css_class(app.btn_import, "m3-pill-primary");
	}
}

static void clear_batch_queue(void)
{
	importer_free_urls(app.batch_urls, app.batch_count);
	app.batch_urls = NULL;
	app.batch_count = 0;
	app.batch_cursor = 0;
}

static void on_import_done_cb(bool ok, const char *msg, const char *audio_path,
			      void *unused);

static void start_next_batch_url(void)
{
	char msg[128];

	if (app.importing || app.batch_cursor >= app.batch_count)
		return;
	g_snprintf(msg, sizeof(msg), "批量导入中 (%d/%d)...",
		   app.batch_cursor + 1, app.batch_count);
	set_status(msg);
	app.importing = true;
	set_import_btn_state(true);
	gtk_widget_set_visible(app.bot_imp_bar, TRUE);
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.bot_imp_bar), 0.02);
	importer_start_ex(app.batch_urls[app.batch_cursor++], -1.0, -1.0,
			  on_import_progress_cb, on_import_done_cb, NULL);
}

static void on_import_done_cb(bool ok, const char *msg, const char *audio_path,
			      void *unused)
{
	app.importing = false;
	if (app.closing || !app.window)
		return;
	set_import_btn_state(false);
	gtk_widget_set_visible(app.bot_imp_bar, FALSE);
	set_status(msg);
	trigger_stats_scan_async(true);
	if (ok) {
		scan_library();
		rebuild_current_view();
		if (app.cfg.autoplay_import && audio_path && *audio_path &&
		    app.batch_cursor >= app.batch_count) {
			sync_queue_to_library();
			play_track_path(audio_path, 0, false);
		}
	}
	if (app.batch_cursor < app.batch_count)
		start_next_batch_url();
	else
		clear_batch_queue();
}

static void on_import_url_dialog(const char *raw, double s, double e,
				 void *unused)
{
	char **urls = NULL;
	int cnt = 0;

	if (app.importing) {
		set_status("已有导入任务在进行中");
		return;
	}
	if (s >= 0.0 && e >= 0.0 && e <= s) {
		set_status("裁剪结束时间必须大于开始时间");
		return;
	}
	urls = importer_extract_all_urls(raw ? raw : "", &cnt);
	if (cnt == 0) {
		set_status("未找到受支持的链接（B站 / 抖音 / 快手 / YouTube / TikTok）");
		return;
	}
	if (cnt == 1 && s < 0.0 && e < 0.0) {
		int exp_cnt = 0;
		char **exp = importer_expand_playlist(urls[0], &exp_cnt);

		if (exp && exp_cnt > 1) {
			importer_free_urls(urls, cnt);
			urls = exp;
			cnt = exp_cnt;
		}
	}
	if (cnt == 1) {
		app.importing = true;
		set_import_btn_state(true);
		gtk_widget_set_visible(app.bot_imp_bar, TRUE);
		gtk_progress_bar_set_fraction(
			GTK_PROGRESS_BAR(app.bot_imp_bar), 0.02);
		importer_start_ex(urls[0], s, e, on_import_progress_cb,
				  on_import_done_cb, NULL);
		importer_free_urls(urls, cnt);
		return;
	}
	clear_batch_queue();
	app.batch_urls = urls;
	app.batch_count = cnt;
	app.batch_cursor = 0;
	start_next_batch_url();
}

struct local_import_job {
	char	*src_path;
	char	*dst_path;
	bool	already_in_lib;
	bool	ok;
};

static gboolean deliver_local_import(gpointer p)
{
	struct local_import_job *j = p;

	if (!app.closing && app.window) {
		if (j->ok) {
			scan_library();
			rebuild_current_view();
			set_status(j->already_in_lib ? "该音频已在曲库中"
						     : "已导入本地音频");
			if (app.cfg.autoplay_import && j->dst_path) {
				sync_queue_to_library();
				play_track_path(j->dst_path, 0, false);
			}
			trigger_library_opt();
		} else {
			set_status("导入本地音频失败");
		}
	}
	g_free(j->src_path);
	g_free(j->dst_path);
	g_free(j);
	return G_SOURCE_REMOVE;
}

static gpointer local_import_worker(gpointer p)
{
	struct local_import_job *j = p;
	char *base = g_path_get_basename(j->src_path);
	char *adir = audio_dir();
	size_t alen = strlen(adir);

	if (strncmp(j->src_path, adir, alen) == 0 && j->src_path[alen] == '/') {
		j->dst_path = g_strdup(j->src_path);
		j->already_in_lib = true;
		j->ok = true;
	} else {
		const char *dot = strrchr(base, '.');
		const char *ext = dot ? dot : ".flac";
		char *raw_stem = dot
				 ? g_strndup(base, (gsize)(dot - base))
				 : g_strdup(base);
		char *clean = sanitize_filename(raw_stem);
		char *dst_name;
		char *dst;
		int n = 2;
		GFile *sf = g_file_new_for_path(j->src_path);
		GFile *df;

		if (!*clean) {
			g_free(clean);
			clean = g_strdup("未命名音频");
		}
		dst_name = g_strdup_printf("%s%s", clean, ext);
		dst = g_build_filename(adir, dst_name, NULL);
		while (g_file_test(dst, G_FILE_TEST_EXISTS) && n < 10000) {
			g_free(dst_name);
			g_free(dst);
			dst_name = g_strdup_printf("%s (%d)%s", clean, n++, ext);
			dst = g_build_filename(adir, dst_name, NULL);
		}
		df = g_file_new_for_path(dst);
		if (g_file_copy(sf, df, G_FILE_COPY_NONE,
				NULL, NULL, NULL, NULL)) {
			covers_extract_embedded(dst, dst_name);
			j->dst_path = dst;
			dst = NULL;
			j->ok = true;
		}
		g_object_unref(df);
		g_object_unref(sf);
		g_free(dst);
		g_free(dst_name);
		g_free(clean);
		g_free(raw_stem);
	}
	g_free(adir);
	g_free(base);
	g_idle_add(deliver_local_import, j);
	return NULL;
}

static void on_local_audio_chosen(GObject *src, GAsyncResult *res, gpointer u)
{
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
	char *src_path;
	char *base;

	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		return;
	}
	src_path = g_file_get_path(f);
	base = src_path ? g_path_get_basename(src_path) : NULL;
	g_object_unref(f);
	if (!src_path || !base || !is_supported_audio(base)) {
		set_status("不支持该音频格式");
		g_free(base);
		g_free(src_path);
		return;
	}
	{
		struct local_import_job *j = g_new0(struct local_import_job, 1);
		GThread *th;

		j->src_path = src_path;
		set_status("正在导入本地音频…");
		th = g_thread_try_new("local-imp", local_import_worker, j, NULL);
		if (th) {
			g_thread_unref(th);
		} else {
			g_free(j->src_path);
			g_free(j);
			set_status("无法启动导入线程");
		}
	}
	g_free(base);
}

static void pick_local_audio_from(GtkWindow *parent)
{
	GtkFileDialog *fd;

	if (app.closing || !app.window)
		return;
	fd = make_file_dialog("导入本地音频", "音频文件", audio_suffixes);
	gtk_file_dialog_open(fd, parent, app.win_cancel,
			     on_local_audio_chosen, NULL);
}

static void on_import_local_from_dlg(void *unused)
{
	pick_local_audio_from(GTK_WINDOW(app.window));
}

static void on_open_import_clicked(GtkWidget *w, gpointer u)
{
	if (app.importing) {
		clear_batch_queue();
		importer_cancel();
		set_status("正在取消导入…");
		return;
	}
	lumi_open_import_dialog(GTK_WINDOW(app.window), on_import_url_dialog,
				on_import_local_from_dlg, NULL);
}

static void on_wp_cropped(float cx, float cy, float cw, float ch, void *p)
{
	char *img = p;

	if (!img || app.closing || !app.window)
		return;
	if (!settings_set_wallpaper_cropped(&app.cfg, img, cx, cy, cw, ch))
		settings_set_wallpaper(&app.cfg, img);
	settings_save(&app.cfg);
	apply_theme_and_backdrop();
	lumi_settings_window_refresh(&app.cfg, &app.pal);
	set_status("已裁剪设置壁纸并提取 Monet 动态配色");
}

static void on_wp_chosen(GObject *src, GAsyncResult *res, gpointer u)
{
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);

	(void)u;
	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		return;
	}
	{
		char *p = g_file_get_path(f);

		g_object_unref(f);
		if (p) {
			lumi_open_crop_dialog(
				GTK_WINDOW(app.window), "调整壁纸位置与裁剪", p,
				16.0f / 9.0f, false, on_wp_cropped, p, g_free);
		}
	}
}

static void cb_pick_wallpaper(GtkWindow *win, void *u)
{
	GtkFileDialog *fd;

	(void)u;
	if (app.closing || !app.window)
		return;
	fd = make_file_dialog("选择壁纸", "图片", img_suffixes);
	gtk_file_dialog_open(fd, win, app.win_cancel, on_wp_chosen, NULL);
}

static void cb_crop_wallpaper(GtkWindow *win, void *u)
{
	char *copy;

	(void)u;
	if (app.closing || !app.window || !app.cfg.wallpaper ||
	    !*app.cfg.wallpaper)
		return;
	copy = g_strdup(app.cfg.wallpaper);
	lumi_open_crop_dialog(win, "调整当前壁纸裁剪", copy, 16.0f / 9.0f,
			      false, on_wp_cropped, copy, g_free);
}

static void cb_clear_wallpaper(void *u)
{
	settings_clear_wallpaper(&app.cfg);
	settings_save(&app.cfg);
	apply_theme_and_backdrop();
	set_status("已清除壁纸");
}

static gboolean on_sleep_tick(gpointer unused)
{
	if (app.sleep_rem_sec <= 1) {
		app.sleep_rem_sec = 0;
		app.sleep_sel_min = 0;
		app.sleep_timer_id = 0;
		player_pause();
		update_play_buttons();
		set_status("定时停止已触发，已暂停播放");
		return G_SOURCE_REMOVE;
	}
	--app.sleep_rem_sec;
	return G_SOURCE_CONTINUE;
}

static void cb_sleep_timer(int minutes, void *u)
{
	if (app.sleep_timer_id) {
		g_source_remove(app.sleep_timer_id);
		app.sleep_timer_id = 0;
	}
	if (minutes == -1) {
		app.sleep_rem_sec = 0;
		app.sleep_sel_min = -1;
		app.sleep_after_current = true;
		set_status("已设为播完当前曲目后自动暂停");
		return;
	}
	app.sleep_after_current = false;
	if (minutes <= 0) {
		app.sleep_rem_sec = 0;
		app.sleep_sel_min = 0;
		set_status("已关闭定时停止");
		return;
	}
	app.sleep_rem_sec = minutes * 60;
	app.sleep_sel_min = minutes;
	app.sleep_timer_id = g_timeout_add_seconds(1, on_sleep_tick, NULL);
	{
		char msg[64];

		g_snprintf(msg, sizeof(msg), "已设置 %d 分钟后自动暂停",
			   minutes);
		set_status(msg);
	}
}

static void cb_bitrate_changed(int kbps, void *u)
{
	audio_opt_set_bitrate(kbps);
}

static void cb_opt_toggle(bool enabled, void *u)
{
	(void)u;
	if (enabled)
		trigger_library_opt();
	else
		audio_opt_request_stop();
}

static int import_dropped_path(const char *src, int depth);

static void cb_import_local(GtkWindow *win, void *u)
{
	pick_local_audio_from(win);
}

static void on_folder_chosen(GObject *src, GAsyncResult *res, gpointer u)
{
	GFile *f = gtk_file_dialog_select_folder_finish(
		GTK_FILE_DIALOG(src), res, NULL);

	(void)u;
	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		return;
	}
	{
		char *dir = g_file_get_path(f);

		g_object_unref(f);
		if (dir) {
			int added = import_dropped_path(dir, 0);

			g_free(dir);
			if (added > 0) {
				char msg[96];

				scan_library();
				rebuild_current_view();
				trigger_library_opt();
				g_snprintf(msg, sizeof(msg),
					   "整夹扫描导入完成：新增 %d 首本地音频",
					   added);
				set_status(msg);
			} else {
				set_status("所选文件夹未发现可导入的新音频文件");
			}
		}
	}
}

static void cb_import_folder(GtkWindow *win, void *u)
{
	GtkFileDialog *fd;

	(void)u;
	if (app.closing || !app.window)
		return;
	fd = gtk_file_dialog_new();
	gtk_file_dialog_set_title(fd, "选择本地音乐文件夹（递归去重导入）");
	gtk_file_dialog_select_folder(fd, win, app.win_cancel,
				      on_folder_chosen, NULL);
}

static void cb_eq_changed(bool enabled, int preset, const int bands[5], void *u)
{
	int i;

	(void)u;
	app.cfg.eq_enabled = enabled;
	app.cfg.eq_preset = preset;
	if (bands) {
		for (i = 0; i < 5; ++i)
			app.cfg.eq_bands[i] = bands[i];
	}
	settings_save(&app.cfg);
	player_set_eq(app.cfg.eq_enabled, app.cfg.eq_bands);
	set_status(enabled ? "已启用原生 5 段均衡器" : "已关闭原生 5 段均衡器");
}

static void on_stats_poster_save_chosen(GObject *src, GAsyncResult *res,
					gpointer u)
{
	GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);

	(void)u;
	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		return;
	}
	{
		char *p = g_file_get_path(f);
		struct stats_summary st;

		flush_listen_stats();
		meta_get_summary(&st);
		if (p && poster_export_stats(p, &st, &app.pal))
			set_status("已导出 M3 莫奈听歌足迹海报 PNG");
		else
			set_status("导出足迹海报 PNG 失败");
		meta_free_summary(&st);
		g_free(p);
	}
	g_object_unref(f);
}

static void cb_export_stats_poster(GtkWindow *parent, void *u)
{
	GtkFileDialog *fd = gtk_file_dialog_new();

	(void)u;
	gtk_file_dialog_set_title(fd, "导出听歌足迹海报 PNG");
	gtk_file_dialog_set_initial_name(fd, "LumiGTK-听歌足迹海报.png");
	gtk_file_dialog_save(fd, parent, app.win_cancel,
			     on_stats_poster_save_chosen, NULL);
}

static void cb_open_audio_dir(void *u)
{
	char *dir = audio_dir();

	open_in_file_manager(dir);
	g_free(dir);
}

struct stats_scan_res {
	uint64_t	lib_bytes;
	uint64_t	cache_bytes;
};

static gboolean deliver_stats_scan(gpointer p)
{
	struct stats_scan_res *r = p;

	app.stats_scanning = false;
	if (!app.closing && app.window) {
		app.cached_lib_bytes = r->lib_bytes;
		app.cached_cache_bytes = r->cache_bytes;
		app.last_stats_us = g_get_monotonic_time();
	}
	g_free(r);
	return G_SOURCE_REMOVE;
}

static gpointer stats_scan_worker(gpointer p)
{
	GHashTable *live_pl = p;
	struct stats_scan_res *r = g_new0(struct stats_scan_res, 1);
	char *adir = audio_dir();
	char *pdir = playlists_dir();
	GDir *d;
	const char *name;
	uint64_t pl_orphans = 0;

	r->lib_bytes = dir_total_bytes(adir);
	r->cache_bytes = temp_cache_bytes() + covers_orphan_bytes();
	d = g_dir_open(pdir, 0, NULL);
	if (d) {
		while ((name = g_dir_read_name(d))) {
			char *full;
			GStatBuf st;

			if (g_hash_table_contains(live_pl, name) ||
			    strstr(name, ".tmp.") != NULL ||
			    g_str_has_suffix(name, ".tmp"))
				continue;
			full = g_build_filename(pdir, name, NULL);
			if (g_lstat(full, &st) == 0 && S_ISREG(st.st_mode))
				pl_orphans += (uint64_t)st.st_size;
			g_free(full);
		}
		g_dir_close(d);
	}
	r->cache_bytes += pl_orphans;
	g_free(pdir);
	g_free(adir);
	g_hash_table_unref(live_pl);
	g_idle_add(deliver_stats_scan, r);
	return NULL;
}

static void trigger_stats_scan_async(bool force)
{
	int64_t now = g_get_monotonic_time();
	GHashTable *live;
	GThread *th;
	guint i;

	if (app.stats_scanning || app.closing)
		return;
	if (!force && app.last_stats_us > 0 &&
	    (now - app.last_stats_us) < 3000000LL)
		return;
	live = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (i = 0; app.playlists.items && i < app.playlists.items->len; ++i) {
		struct playlist_item *pl = g_ptr_array_index(
			app.playlists.items, i);

		if (pl->cover_file && *pl->cover_file)
			g_hash_table_add(live, g_strdup(pl->cover_file));
	}
	for (i = 0; i < HOME_CARD_COUNT; ++i) {
		char *hp = home_cover_get((enum home_card_kind)i);

		if (hp) {
			g_hash_table_add(live, g_path_get_basename(hp));
			g_free(hp);
		}
	}
	app.stats_scanning = true;
	th = g_thread_try_new("stats-scan", stats_scan_worker, live, NULL);
	if (th) {
		g_thread_unref(th);
	} else {
		app.stats_scanning = false;
		g_hash_table_unref(live);
	}
}

static void cb_clear_cache(void *u)
{
	uint64_t freed;
	char sz[48], msg[128];

	if (app.importing || audio_opt_is_running()) {
		set_status("导入或音频优化进行中，请稍后再清理缓存");
		return;
	}
	freed = clear_temp_cache() + covers_gc_orphans() +
		playlists_gc_orphans(&app.playlists);
	app.cached_cache_bytes = 0;
	trigger_stats_scan_async(true);
	if (freed == 0) {
		set_status("当前无临时缓存可清理");
		return;
	}
	format_size_bytes(freed, sz, sizeof(sz));
	g_snprintf(msg, sizeof(msg), "已清理临时缓存与孤立封面 %s", sz);
	set_status(msg);
}

static void on_cookies_chosen(GObject *src, GAsyncResult *res, gpointer u)
{
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);

	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		return;
	}
	{
		char *src_path = g_file_get_path(f);
		char *dst = cookies_target_path();
		char *data = NULL;
		size_t len = 0;
		bool ok = false;

		if (src_path && read_file_bounded(src_path, 2U * 1024U * 1024U,
						  &data, &len) && len > 0) {
			ok = atomic_write_file(dst, data, len);
			if (ok)
				g_chmod(dst, 0600);
		}
		set_status(ok ? "已安全导入 cookies.txt" : "导入 cookies.txt 失败");
		g_free(data);
		g_free(dst);
		g_free(src_path);
	}
	g_object_unref(f);
}

static void cb_import_cookies(GtkWindow *win, void *u)
{
	GtkFileDialog *fd;

	if (app.closing || !app.window)
		return;
	fd = make_file_dialog("选择 cookies.txt", "文本文件", txt_suffixes);
	gtk_file_dialog_open(fd, win, app.win_cancel, on_cookies_chosen, NULL);
}

static void cb_clear_cookies(void *u)
{
	char *p = cookies_target_path();

	g_unlink(p);
	g_free(p);
	set_status("已清除 cookies.txt");
}

static void on_ytdl_upd_done(bool ok, const char *msg, void *u)
{
	app.updating_ytdl = false;
	if (app.closing || !app.window)
		return;
	set_status(msg);
}

static void cb_update_ytdl(void *u)
{
	if (app.updating_ytdl)
		return;
	app.updating_ytdl = importer_update_ytdl(on_ytdl_upd_done, NULL);
	if (app.updating_ytdl)
		set_status("正在更新 yt-dlp 组件…");
}

static void cb_query_info(struct settings_view_info *out, void *u)
{
	char *ck = cookies_path();

	trigger_stats_scan_async(false);
	out->track_count = (int)app.tracks->len;
	out->library_bytes = app.cached_lib_bytes;
	out->cache_bytes = app.cached_cache_bytes;
	out->has_cookies = ck != NULL;
	out->updating_ytdl = app.updating_ytdl;
	out->sleep_remaining_sec = app.sleep_rem_sec;
	out->sleep_selected_min = app.sleep_sel_min;
	out->opt_running = audio_opt_is_running();
	out->opt_done = app.opt_done;
	out->opt_total = app.opt_total;
	out->opt_bytes_saved = app.opt_bytes_saved;
	g_free(ck);
}

static void show_info_dialog(GtkWindow *parent, const char *title,
			     const char *detail)
{
	GtkAlertDialog *dlg = gtk_alert_dialog_new("%s", title);

	gtk_alert_dialog_set_detail(dlg, detail ? detail : "");
	gtk_alert_dialog_show(dlg, parent ? parent : GTK_WINDOW(app.window));
	g_object_unref(dlg);
}

static void cb_replay_gain_toggle(bool enabled, void *u)
{
	(void)u;
	app.cfg.replay_gain = enabled;
	settings_save(&app.cfg);
	if (app.playing) {
		char *fn = fname_of_path(app.playing);

		apply_track_audio_fx(app.playing, fn);
		g_free(fn);
	}
	set_status(enabled ? "已开启响度均衡 (ReplayGain)" : "已关闭响度均衡");
}

static void cb_audio_reactive_toggle(bool enabled, void *u)
{
	(void)u;
	app.cfg.audio_reactive = enabled;
	settings_save(&app.cfg);
	set_status(enabled ? "已开启实时音频能量律动" : "已切回平滑正弦波浪");
}

static void cb_crossfade_changed(int ms, void *u)
{
	char msg[64];

	(void)u;
	app.cfg.crossfade_ms = ms;
	settings_save(&app.cfg);
	if (ms <= 0)
		set_status("已关闭切歌淡入淡出");
	else {
		g_snprintf(msg, sizeof(msg), "切歌柔和淡入已设为 %.1f 秒",
			   (double)ms / 1000.0);
		set_status(msg);
	}
}

static void cb_desktop_lyrics_toggle(bool enabled, void *u)
{
	(void)u;
	app.cfg.desktop_lyrics = enabled;
	settings_save(&app.cfg);
	float_lyrics_show(app.gapp, enabled);
	if (enabled)
		sync_float_lyrics_now(player_position());
	set_status(enabled ? "已开启桌面悬浮歌词条" : "已隐藏桌面悬浮歌词条");
}

static void cb_toggle_mini_mode(void *u)
{
	(void)u;
	app.mini_mode = !app.mini_mode;
	if (app.mini_mode) {
		close_now_playing();
		gtk_widget_set_visible(app.page_stack, FALSE);
		gtk_window_set_default_size(GTK_WINDOW(app.window), 460, 190);
		set_status("已切换迷你模式（再次点击还原）");
	} else {
		gtk_widget_set_visible(app.page_stack, TRUE);
		gtk_window_set_default_size(GTK_WINDOW(app.window), 960, 680);
		set_status("已还原标准窗口模式");
	}
}

static void cb_open_stats(GtkWindow *parent, void *u)
{
	struct stats_summary st;
	GString *s;
	int i;

	(void)u;
	flush_listen_stats();
	meta_get_summary(&st);
	s = g_string_new("");
	g_string_append_printf(
		s,
		"纯本地听歌足迹（零数据上传）\n\n"
		"累计有效播放：%llu 次\n"
		"累计聆听时长：%llu 分钟 (%llu 秒)\n"
		"已记录曲目数：%d 首\n",
		(unsigned long long)st.total_plays,
		(unsigned long long)(st.total_listen_sec / 60ULL),
		(unsigned long long)st.total_listen_sec,
		st.tracked_songs);
	if (st.top_count > 0) {
		g_string_append_printf(s, "\n最常听 Top %d：\n", st.top_count);
		for (i = 0; i < st.top_count; ++i) {
			char *t = title_of_path(st.top[i].fname);

			g_string_append_printf(
				s, "%d. %s — %u 次 (%llu 分)\n", i + 1, t,
				st.top[i].play_count,
				(unsigned long long)(st.top[i].listen_sec /
						     60ULL));
			g_free(t);
		}
	}
	show_info_dialog(parent, "LumiGTK 本地听歌足迹", s->str);
	g_string_free(s, TRUE);
	meta_free_summary(&st);
}

static void on_sync_pull_done(bool ok, int na, int nc, int nl,
			      const char *msg, void *u)
{
	(void)na;
	(void)nc;
	(void)nl;
	(void)u;
	if (app.closing || !app.window)
		return;
	if (ok) {
		meta_reload_cache();
		covers_reload_cache();
		playlists_free(&app.playlists);
		playlists_load(&app.playlists);
		favorites_free(&app.favorites);
		favorites_load(&app.favorites);
		lumi_avatar_cache_clear();
		scan_library();
		rebuild_current_view();
	}
	set_status(msg ? msg : "局域网同步结束");
	show_info_dialog(GTK_WINDOW(app.window), "局域网同步", msg);
}

static void do_lan_pull_input_cb(const char *raw, void *u)
{
	gchar **parts;

	(void)u;
	if (!raw || !*raw)
		return;
	parts = g_strsplit(raw, " ", 2);
	if (g_strv_length(parts) == 2) {
		char *hp = g_strstrip(parts[0]);
		char *pin = g_strstrip(parts[1]);

		if (sync_pull_async(hp, pin, on_sync_pull_done, NULL))
			set_status("正在从局域网设备增量同步…");
		else
			set_status("格式无效（须为 局域网IP:端口 6位配对码）");
	} else {
		set_status("格式无效：请输入“IP:端口 6位配对码”（空格分隔）");
	}
	g_strfreev(parts);
}

static void cb_open_lan_sync(GtkWindow *parent, void *u)
{
	struct sync_server_info info;
	char msg[512];

	(void)u;
	sync_server_status(&info);
	if (info.running) {
		sync_server_stop();
		set_status("已停止局域网同步服务");
		show_info_dialog(parent, "局域网同步",
				 "已停止本机 LumiSync 局域网同步服务。");
		return;
	}
	if (sync_server_start(&info)) {
		struct sync_peer peers[SYNC_MAX_PEERS];
		int pcnt = sync_discover_peers(peers, SYNC_MAX_PEERS, 450);
		char init_val[160] = { 0 };

		if (pcnt > 0) {
			g_snprintf(init_val, sizeof(init_val), "%s ",
				   peers[0].endpoint);
			g_snprintf(
				msg, sizeof(msg),
				"本机 %s | PIN %s · 发现 %d 台设备(%s)，补全 6 位 PIN 即可拉取",
				info.endpoint, info.pin, pcnt, peers[0].name);
		} else {
			g_snprintf(
				msg, sizeof(msg),
				"本机已共享 %s | 配对码 %s — 输入“对方IP:端口 6位PIN”拉取",
				info.endpoint, info.pin);
		}
		set_status(msg);
		lumi_open_name_dialog(parent, "局域网同步（本机已开启共享）",
				      init_val, msg, "开始拉取",
				      do_lan_pull_input_cb, NULL, NULL);
	}
}

struct linux_bak_job {
	char	*path;
	bool	is_export;
	bool	include_audio;
	bool	ok;
	int	count;
	char	err[256];
};

static gboolean g_bak_inflight;

static gboolean linux_bak_done_idle(gpointer p)
{
	struct linux_bak_job *job = p;

	g_bak_inflight = FALSE;
	if (!app.closing && app.window) {
		if (job->ok && job->is_export) {
			char m[128];

			g_snprintf(m, sizeof(m),
				   "迁移包导出成功（共打包 %d 个文件）",
				   job->count);
			set_status(m);
		} else if (job->ok && !job->is_export) {
			char m[128];

			meta_reload_cache();
			covers_reload_cache();
			audio_fx_reload_cache();
			settings_free(&app.cfg);
			settings_load(&app.cfg);
			player_set_eq(app.cfg.eq_enabled, app.cfg.eq_bands);
			playlists_free(&app.playlists);
			playlists_load(&app.playlists);
			favorites_free(&app.favorites);
			favorites_load(&app.favorites);
			lumi_avatar_cache_clear();
			scan_library();
			apply_theme_and_backdrop();
			rebuild_current_view();
			g_snprintf(m, sizeof(m),
				   "迁移包恢复成功（共恢复 %d 个文件）",
				   job->count);
			set_status(m);
		} else {
			set_status(job->err[0] ? job->err
					       : (job->is_export
							  ? "导出迁移包失败"
							  : "恢复迁移包失败"));
		}
	}
	g_free(job->path);
	g_free(job);
	return G_SOURCE_REMOVE;
}

static gpointer linux_bak_worker(gpointer p)
{
	struct linux_bak_job *job = p;

	if (job->is_export)
		job->ok = backup_export(job->path, job->include_audio,
					&job->count, job->err,
					sizeof(job->err));
	else
		job->ok = backup_import(job->path, &job->count,
					job->err, sizeof(job->err));
	g_idle_add(linux_bak_done_idle, job);
	return NULL;
}

static void start_linux_bak_job(const char *path, bool is_export,
				bool include_audio)
{
	struct linux_bak_job *job;
	GThread *th;

	if (g_bak_inflight) {
		set_status("已有备份任务正在进行中，请稍候…");
		return;
	}
	job = g_new0(struct linux_bak_job, 1);
	job->path = g_strdup(path);
	job->is_export = is_export;
	job->include_audio = include_audio;
	g_bak_inflight = TRUE;
	th = g_thread_try_new("lumi-backup", linux_bak_worker, job, NULL);
	if (!th) {
		g_bak_inflight = FALSE;
		g_free(job->path);
		g_free(job);
		set_status("无法启动备份工作线程");
		return;
	}
	g_thread_unref(th);
	set_status(is_export ? "正在后台打包导出迁移包…"
			     : "正在后台校验并恢复迁移包…");
}

static void on_export_bak_chosen(GObject *src, GAsyncResult *res, gpointer u)
{
	GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);

	(void)u;
	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		return;
	}
	{
		char *p = g_file_get_path(f);

		if (p) {
			flush_listen_stats();
			settings_save(&app.cfg);
			start_linux_bak_job(p, true, true);
		}
		g_free(p);
	}
	g_object_unref(f);
}

static void cb_export_backup(GtkWindow *parent, void *u)
{
	GtkFileDialog *fd = gtk_file_dialog_new();

	(void)u;
	gtk_file_dialog_set_title(fd, "导出 LumiGTK 迁移备份包 (.lumibak)");
	gtk_file_dialog_set_initial_name(fd, "LumiGTK-backup.lumibak");
	gtk_file_dialog_save(fd, parent, app.win_cancel, on_export_bak_chosen,
			     NULL);
}

static void on_import_bak_chosen(GObject *src, GAsyncResult *res, gpointer u)
{
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);

	(void)u;
	g_object_unref(src);
	if (!f || app.closing || !app.window) {
		if (f)
			g_object_unref(f);
		return;
	}
	{
		char *p = g_file_get_path(f);

		if (p)
			start_linux_bak_job(p, false, false);
		g_free(p);
	}
	g_object_unref(f);
}

static void cb_import_backup(GtkWindow *parent, void *u)
{
	GtkFileDialog *fd = gtk_file_dialog_new();

	(void)u;
	gtk_file_dialog_set_title(fd, "恢复 LumiGTK 迁移备份包 (.lumibak)");
	gtk_file_dialog_open(fd, parent, app.win_cancel, on_import_bak_chosen,
			     NULL);
}

static void on_update_check_done_cb(bool ok, bool has_update,
				    const char *latest_ver,
				    const char *release_title,
				    const char *summary,
				    const char *release_notes,
				    const char *download_url, void *u)
{
	(void)ok;
	(void)u;
	if (app.closing || !app.window)
		return;
	set_status(summary ? summary : "检查更新完成");
	lumi_open_update_dialog(GTK_WINDOW(app.window), has_update, latest_ver,
				release_title, summary, release_notes,
				download_url);
}

static void cb_check_update(void *u)
{
	(void)u;
	if (update_check_async(on_update_check_done_cb, NULL))
		set_status("正在连接官方服务器检查更新…");
	else
		set_status("无法启动更新检查线程");
}

static void open_settings_dialog(void)
{
	static const struct settings_callbacks cbs = {
		.on_settings_changed = on_settings_changed_cb,
		.on_pick_wallpaper = cb_pick_wallpaper,
		.on_crop_wallpaper = cb_crop_wallpaper,
		.on_clear_wallpaper = cb_clear_wallpaper,
		.on_sleep_timer = cb_sleep_timer,
		.on_bitrate_changed = cb_bitrate_changed,
		.on_optimize_toggle = cb_opt_toggle,
		.on_import_local = cb_import_local,
		.on_import_folder = cb_import_folder,
		.on_open_audio_dir = cb_open_audio_dir,
		.on_clear_cache = cb_clear_cache,
		.on_import_cookies = cb_import_cookies,
		.on_clear_cookies = cb_clear_cookies,
		.on_update_ytdl = cb_update_ytdl,
		.on_replay_gain_toggle = cb_replay_gain_toggle,
		.on_eq_changed = cb_eq_changed,
		.on_audio_reactive_toggle = cb_audio_reactive_toggle,
		.on_crossfade_changed = cb_crossfade_changed,
		.on_desktop_lyrics_toggle = cb_desktop_lyrics_toggle,
		.on_toggle_mini_mode = cb_toggle_mini_mode,
		.on_open_stats = cb_open_stats,
		.on_export_stats_poster = cb_export_stats_poster,
		.on_open_lan_sync = cb_open_lan_sync,
		.on_export_backup = cb_export_backup,
		.on_import_backup = cb_import_backup,
		.on_check_update = cb_check_update,
		.on_query_info = cb_query_info,
	};

	trigger_stats_scan_async(true);
	lumi_settings_window_open(GTK_WINDOW(app.window), &app.cfg, &app.pal,
				  &cbs, NULL);
}

static void on_np_ab_a(GtkWidget *w, gpointer u)
{
	int64_t pos;

	(void)w;
	(void)u;
	if (!app.playing)
		return;
	pos = player_position();
	if (pos < 0)
		pos = 0;
	if (app.ab_a_ms >= 0 && app.ab_b_ms > app.ab_a_ms) {
		app.ab_a_ms = -1;
		app.ab_b_ms = -1;
		set_status("已清除 A-B 复读区间");
	} else {
		char msg[64];

		app.ab_a_ms = pos / 1000000LL;
		if (app.ab_b_ms >= 0 && app.ab_b_ms <= app.ab_a_ms + 300)
			app.ab_b_ms = -1;
		g_snprintf(msg, sizeof(msg), "已设定 A 点：%02d:%02d",
			   (int)(app.ab_a_ms / 60000LL),
			   (int)((app.ab_a_ms / 1000LL) % 60LL));
		set_status(msg);
	}
	refresh_ab_ui();
}

static void on_np_ab_b(GtkWidget *w, gpointer u)
{
	int64_t pos;
	int64_t ms;

	(void)w;
	(void)u;
	if (!app.playing)
		return;
	pos = player_position();
	ms = pos > 0 ? pos / 1000000LL : 0;
	if (app.ab_a_ms < 0)
		app.ab_a_ms = 0;
	if (ms <= app.ab_a_ms + 300) {
		set_status("B 点须晚于 A 点 0.3 秒以上");
		return;
	}
	app.ab_b_ms = ms;
	set_status("A-B 区间循环复读已生效");
	refresh_ab_ui();
}

static void on_np_ab_trim(GtkWidget *w, gpointer u)
{
	char *path;
	char *fn;
	double st, ed;

	(void)w;
	(void)u;
	if (!app.playing || app.ab_a_ms < 0 || app.ab_b_ms <= app.ab_a_ms + 500) {
		set_status("请先设定有效的 A/B 点后再一键裁剪");
		return;
	}
	path = g_strdup(app.playing);
	fn = fname_of_path(path);
	st = (double)app.ab_a_ms / 1000.0;
	ed = (double)app.ab_b_ms / 1000.0;
	player_stop();
	g_clear_pointer(&app.playing, g_free);
	app.ab_a_ms = -1;
	app.ab_b_ms = -1;
	refresh_ab_ui();
	update_play_buttons();
	if (audio_fx_trim_async(path, fn, st, ed, on_trim_done_cb, NULL))
		set_status("正在按 A-B 区间无损裁剪音频…");
	else
		set_status("无法启动无损裁剪线程");
	g_free(fn);
	g_free(path);
}

static void on_lrc_poster_save_chosen(GObject *src, GAsyncResult *res,
				      gpointer u)
{
	GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);

	(void)u;
	g_object_unref(src);
	if (!f || app.closing || !app.window || !app.playing) {
		if (f)
			g_object_unref(f);
		return;
	}
	{
		char *dst = g_file_get_path(f);
		char *title = title_of_path(app.playing);
		char *fn = fname_of_path(app.playing);
		char *cov = covers_get_path(fn, NULL);
		const char *lines[4] = { 0 };
		int lcnt = 0;

		if (app.lyrics.count > 0) {
			int64_t pos = player_position();
			int ai = lyrics_active_index(
				&app.lyrics, pos > 0 ? pos / 1000000LL : 0);
			int start = ai > 0 ? ai - 1 : 0;
			int i;

			for (i = start; i < app.lyrics.count && lcnt < 4; ++i)
				lines[lcnt++] = app.lyrics.lines[i].text;
		}
		if (lcnt == 0) {
			lines[0] = title;
			lcnt = 1;
		}
		if (dst && poster_export_lyrics(dst, title, cov, lines, lcnt,
						&app.np_pal))
			set_status("已导出 M3 莫奈歌词分享卡片 PNG");
		else
			set_status("导出歌词卡片 PNG 失败");
		g_free(cov);
		g_free(fn);
		g_free(title);
		g_free(dst);
	}
	g_object_unref(f);
}

static void on_np_poster_click(GtkWidget *w, gpointer u)
{
	GtkFileDialog *fd;
	char *title;
	char *def;

	(void)w;
	(void)u;
	if (!app.playing || app.closing || !app.window)
		return;
	title = title_of_path(app.playing);
	def = g_strdup_printf("%s-歌词卡片.png", title);
	fd = gtk_file_dialog_new();
	gtk_file_dialog_set_title(fd, "导出歌词分享卡片 PNG");
	gtk_file_dialog_set_initial_name(fd, def);
	gtk_file_dialog_save(fd, GTK_WINDOW(app.window), app.win_cancel,
			     on_lrc_poster_save_chosen, NULL);
	g_free(def);
	g_free(title);
}

static void on_lrc_editor_saved(const char *raw_lrc, void *p)
{
	char *track_path = p;
	char *fn;

	if (!track_path || app.closing || !app.window)
		return;
	fn = fname_of_path(track_path);
	if (lyrics_save_raw(fn, raw_lrc)) {
		if (app.playing && strcmp(app.playing, track_path) == 0) {
			lyrics_load(app.playing, fn, &app.lyrics);
			app.show_lyrics = true;
			rebuild_lyrics_clickable();
			sync_float_lyrics_now(player_position());
		}
		set_status("已保存应用内编辑的同步歌词");
	} else {
		set_status("保存歌词失败");
	}
	g_free(fn);
}

static void on_np_edit_lrc_click(GtkWidget *w, gpointer u)
{
	char *fn;
	char *title;
	char *raw;

	(void)w;
	(void)u;
	if (!app.playing || app.closing || !app.window)
		return;
	fn = fname_of_path(app.playing);
	title = title_of_path(app.playing);
	raw = lyrics_read_raw(app.playing, fn);
	lumi_open_lyrics_editor(GTK_WINDOW(app.window), title, raw,
				on_lrc_editor_saved, g_strdup(app.playing),
				g_free);
	g_free(raw);
	g_free(title);
	g_free(fn);
}

static void on_lib_smart_click(GtkWidget *w, gpointer u)
{
	(void)w;
	(void)u;
	app.smart_filter = (app.smart_filter + 1) % 5;
	set_status(smart_labels[app.smart_filter]);
	rebuild_library_list();
}

static void on_lib_multi_click(GtkWidget *w, gpointer u)
{
	(void)w;
	(void)u;
	app.multi_mode = !app.multi_mode;
	if (app.multi_sel)
		g_hash_table_remove_all(app.multi_sel);
	rebuild_library_list();
}

static void on_batch_add_pl_ok(const char *pl_name, void *u)
{
	int pidx = -1;
	int added = 0;
	guint i;
	GHashTableIter it;
	gpointer k;

	(void)u;
	if (!pl_name || !*pl_name || !app.multi_sel)
		return;
	for (i = 0; app.playlists.items && i < app.playlists.items->len; ++i) {
		struct playlist_item *pl = g_ptr_array_index(
			app.playlists.items, i);

		if (g_ascii_strcasecmp(pl->name, pl_name) == 0) {
			pidx = (int)i;
			break;
		}
	}
	if (pidx < 0)
		pidx = playlists_create(&app.playlists, pl_name);
	if (pidx < 0)
		return;
	g_hash_table_iter_init(&it, app.multi_sel);
	while (g_hash_table_iter_next(&it, &k, NULL)) {
		if (playlists_add_track(&app.playlists, pidx,
					(const char *)k) == 1)
			++added;
	}
	{
		char msg[128];

		g_snprintf(msg, sizeof(msg), "已批量将 %d 首曲目加入歌单", added);
		set_status(msg);
	}
}

static void on_batch_tags_ok(const char *tags_csv, void *u)
{
	GHashTableIter it;
	gpointer k;
	int cnt = 0;

	(void)u;
	if (!app.multi_sel)
		return;
	g_hash_table_iter_init(&it, app.multi_sel);
	while (g_hash_table_iter_next(&it, &k, NULL)) {
		meta_set_tags((const char *)k, tags_csv ? tags_csv : "");
		++cnt;
	}
	{
		char msg[96];

		g_snprintf(msg, sizeof(msg), "已批量更新 %d 首曲目标签", cnt);
		set_status(msg);
	}
	rebuild_library_list();
}

static void on_batch_del_ok(void *u)
{
	GHashTableIter it;
	gpointer k;
	int del = 0;

	(void)u;
	if (!app.multi_sel)
		return;
	g_hash_table_iter_init(&it, app.multi_sel);
	while (g_hash_table_iter_next(&it, &k, NULL)) {
		const char *fn = k;
		const char *p = find_track_by_fname(fn);

		if (!p)
			continue;
		if (app.playing && strcmp(app.playing, p) == 0) {
			player_stop();
			g_clear_pointer(&app.playing, g_free);
			update_play_buttons();
		}
		if (g_unlink(p) == 0) {
			audio_opt_remove_record(fn);
			audio_fx_on_delete(fn);
			meta_on_delete(fn);
			covers_on_delete(fn);
			lyrics_on_delete(fn);
			playlists_on_track_delete(&app.playlists, fn);
			favorites_on_track_delete(&app.favorites, fn);
			++del;
		}
	}
	g_hash_table_remove_all(app.multi_sel);
	app.multi_mode = false;
	lumi_avatar_cache_clear();
	scan_library();
	save_current_library_order();
	rebuild_library_list();
	{
		char msg[96];

		g_snprintf(msg, sizeof(msg), "已批量删除 %d 首曲目", del);
		set_status(msg);
	}
}

static void on_batch_btn_click(GtkWidget *w, gpointer p)
{
	int act = GPOINTER_TO_INT(p);
	guint scnt = app.multi_sel ? g_hash_table_size(app.multi_sel) : 0U;

	(void)w;
	if (act == 0) {
		/* 全选 / 取消全选 */
		guint i;

		if (scnt >= app.tracks->len) {
			g_hash_table_remove_all(app.multi_sel);
		} else {
			for (i = 0; i < app.tracks->len; ++i) {
				char *fn = fname_of_path(
					g_ptr_array_index(app.tracks, i));

				g_hash_table_add(app.multi_sel, fn);
			}
		}
		rebuild_library_list();
		return;
	}
	if (act == 5) {
		app.multi_mode = false;
		if (app.multi_sel)
			g_hash_table_remove_all(app.multi_sel);
		rebuild_library_list();
		return;
	}
	if (scnt == 0) {
		set_status("请先勾选至少一首曲目");
		return;
	}
	if (act == 1) {
		const char *def = (app.playlists.items &&
				   app.playlists.items->len > 0)
				  ? ((struct playlist_item *)g_ptr_array_index(
					     app.playlists.items, 0))->name
				  : "";

		lumi_open_name_dialog(GTK_WINDOW(app.window), "批量加入歌单",
				      def, "输入已有或新建歌单名", "加入",
				      on_batch_add_pl_ok, NULL, NULL);
	} else if (act == 2) {
		lumi_open_name_dialog(GTK_WINDOW(app.window), "批量编辑标签",
				      "", "逗号分隔，如：鸣潮,纯音乐", "应用",
				      on_batch_tags_ok, NULL, NULL);
	} else if (act == 3) {
		GHashTableIter it;
		gpointer k;

		if (!app.batch_lrc_queue)
			app.batch_lrc_queue = g_ptr_array_new_with_free_func(
				g_free);
		g_ptr_array_set_size(app.batch_lrc_queue, 0);
		g_hash_table_iter_init(&it, app.multi_sel);
		while (g_hash_table_iter_next(&it, &k, NULL)) {
			const char *tp = find_track_by_fname((const char *)k);

			if (tp)
				g_ptr_array_add(app.batch_lrc_queue,
						g_strdup(tp));
		}
		if (!app.fetching_lyrics)
			start_next_batch_lyrics();
	} else if (act == 4) {
		char msg[96];

		g_snprintf(msg, sizeof(msg), "确定永久删除所选 %u 首曲目吗？",
			   scnt);
		lumi_open_confirm_delete(GTK_WINDOW(app.window), "批量删除曲目",
					 msg, on_batch_del_ok, NULL, NULL);
	}
}

/* ---------- 播放页交互（封面更换 / 收藏 / 歌词菜单） ---------- */

static void on_np_cover_click(void *unused)
{
	if (app.playing)
		pick_track_cover(app.playing);
}

static void on_np_fav_click(GtkWidget *w, gpointer u)
{
	char *fn;

	if (!app.playing)
		return;
	fn = fname_of_path(app.playing);
	set_status(favorites_toggle(&app.favorites, fn)
		   ? "已添加到收藏" : "已取消收藏");
	g_free(fn);
	update_fav_button();
	if (app.page == PAGE_FAVORITES || app.page == PAGE_HOME)
		rebuild_current_view();
}

static gboolean on_np_lyrics_scroll(GtkEventControllerScroll *ctrl,
				    double dx, double dy, gpointer unused)
{
	(void)ctrl;
	(void)dx;
	(void)dy;
	(void)unused;
	app.lyric_manual_until_us = g_get_monotonic_time() + 4000000LL;
	if (app.lyric_resume_timer_id)
		g_source_remove(app.lyric_resume_timer_id);
	app.lyric_resume_timer_id = g_timeout_add(4050, on_lyric_manual_resume,
						  NULL);
	return FALSE;
}

static void on_np_lyrics_act(GtkWidget *btn, gpointer p)
{
	int act = GPOINTER_TO_INT(p);
	GtkWidget *pop = gtk_widget_get_ancestor(btn, GTK_TYPE_POPOVER);

	if (pop)
		gtk_popover_popdown(GTK_POPOVER(pop));
	if (!app.playing)
		return;
	if (act == 1) {
		app.show_lyrics = !app.show_lyrics;
		gtk_widget_set_visible(app.np_lyrics_scr,
				       app.lyrics.count > 0 && app.show_lyrics);
	} else if (act == 2) {
		pick_lrc_for_track(app.playing);
	} else if (act == 3) {
		fetch_online_lyrics_for(app.playing);
	} else if (act == 4) {
		char *fn = fname_of_path(app.playing);

		if (lyrics_clear(fn)) {
			lyrics_free(&app.lyrics);
			rebuild_lyrics_clickable();
			set_status("已清除托管歌词");
		}
		g_free(fn);
	} else if (act == 5 || act == 6 || act == 7) {
		int delta = act == 5 ? -500 : (act == 6 ? 500 : 0);
		int new_off = 0;
		char *fn = fname_of_path(app.playing);

		if (lyrics_shift_offset(app.playing, fn, delta, &new_off)) {
			char m[96];

			lyrics_load(app.playing, fn, &app.lyrics);
			rebuild_lyrics_clickable();
			g_snprintf(m, sizeof(m), "歌词时间偏移已设为 %+.1fs",
				   (double)new_off / 1000.0);
			set_status(m);
		}
		g_free(fn);
	} else if (act == 8) {
		cb_desktop_lyrics_toggle(!app.cfg.desktop_lyrics, NULL);
	}
}

static void open_lyrics_popover(GtkWidget *anchor, gpointer u)
{
	GtkWidget *pop = gtk_popover_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);

	if (app.lyrics.count > 0) {
		GtkWidget *b = gtk_button_new_with_label(
			app.show_lyrics ? "隐藏歌词" : "显示歌词");

		gtk_widget_add_css_class(b, "menu-item");
		g_signal_connect(b, "clicked", G_CALLBACK(on_np_lyrics_act),
				 GINT_TO_POINTER(1));
		gtk_box_append(GTK_BOX(box), b);
	}
	{
		GtkWidget *b2 = gtk_button_new_with_label("导入歌词 (.lrc)");
		GtkWidget *b3 = gtk_button_new_with_label("匹配/翻译双语歌词");

		gtk_widget_add_css_class(b2, "menu-item");
		gtk_widget_add_css_class(b3, "menu-item");
		g_signal_connect(b2, "clicked", G_CALLBACK(on_np_lyrics_act),
				 GINT_TO_POINTER(2));
		g_signal_connect(b3, "clicked", G_CALLBACK(on_np_lyrics_act),
				 GINT_TO_POINTER(3));
		gtk_box_append(GTK_BOX(box), b2);
		gtk_box_append(GTK_BOX(box), b3);
	}
	if (app.lyrics.count > 0) {
		char off_lbl[48];
		GtkWidget *bm = gtk_button_new_with_label("歌词延后 -0.5s");
		GtkWidget *bp = gtk_button_new_with_label("歌词提前 +0.5s");
		GtkWidget *br;
		GtkWidget *b4 = gtk_button_new_with_label("清除托管歌词");

		g_snprintf(off_lbl, sizeof(off_lbl), "归零偏移 (%+.1fs)",
			   (double)app.lyrics.offset_ms / 1000.0);
		br = gtk_button_new_with_label(off_lbl);
		gtk_widget_add_css_class(bm, "menu-item");
		gtk_widget_add_css_class(bp, "menu-item");
		gtk_widget_add_css_class(br, "menu-item");
		gtk_widget_add_css_class(b4, "menu-item");
		gtk_widget_add_css_class(b4, "danger");
		g_signal_connect(bm, "clicked", G_CALLBACK(on_np_lyrics_act),
				 GINT_TO_POINTER(5));
		g_signal_connect(bp, "clicked", G_CALLBACK(on_np_lyrics_act),
				 GINT_TO_POINTER(6));
		g_signal_connect(br, "clicked", G_CALLBACK(on_np_lyrics_act),
				 GINT_TO_POINTER(7));
		g_signal_connect(b4, "clicked", G_CALLBACK(on_np_lyrics_act),
				 GINT_TO_POINTER(4));
		gtk_box_append(GTK_BOX(box), bp);
		gtk_box_append(GTK_BOX(box), bm);
		gtk_box_append(GTK_BOX(box), br);
		gtk_box_append(GTK_BOX(box), b4);
	}
	{
		GtkWidget *bf = gtk_button_new_with_label(
			app.cfg.desktop_lyrics ? "隐藏桌面悬浮歌词"
					       : "开启桌面悬浮歌词");

		gtk_widget_add_css_class(bf, "menu-item");
		g_signal_connect(bf, "clicked", G_CALLBACK(on_np_lyrics_act),
				 GINT_TO_POINTER(8));
		gtk_box_append(GTK_BOX(box), bf);
	}
	gtk_popover_set_child(GTK_POPOVER(pop), box);
	gtk_widget_set_parent(pop, anchor);
	g_signal_connect(pop, "closed", G_CALLBACK(gtk_widget_unparent), NULL);
	gtk_popover_popup(GTK_POPOVER(pop));
}

/* ---------- 窗内快捷键（Space / Ctrl+F / Ctrl+←→ / Esc） ---------- */

static gboolean on_key_pressed(GtkEventControllerKey *c, guint keyval,
			       guint keycode, GdkModifierType state,
			       gpointer unused)
{
	GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(app.window));
	bool in_entry = focus && GTK_IS_EDITABLE(focus);

	if (keyval == GDK_KEY_Escape) {
		if (app.np_open) {
			close_now_playing();
			return TRUE;
		}
		if (app.page == PAGE_PLAYLIST_DETAIL) {
			navigate_to(PAGE_PLAYLISTS, NULL);
			return TRUE;
		}
		if (app.page != PAGE_HOME) {
			navigate_to(PAGE_HOME, NULL);
			return TRUE;
		}
	}
	if ((state & GDK_CONTROL_MASK) &&
	    (keyval == GDK_KEY_f || keyval == GDK_KEY_F)) {
		if (app.np_open)
			close_now_playing();
		if (app.page != PAGE_LIBRARY && app.page != PAGE_FAVORITES)
			navigate_to(PAGE_LIBRARY, NULL);
		gtk_widget_grab_focus(app.page == PAGE_FAVORITES
				      ? app.fav_search_entry
				      : app.search_entry);
		return TRUE;
	}
	if ((state & GDK_CONTROL_MASK) && keyval == GDK_KEY_Left) {
		on_prev_clicked(NULL, NULL);
		return TRUE;
	}
	if ((state & GDK_CONTROL_MASK) && keyval == GDK_KEY_Right) {
		on_next_clicked(NULL, NULL);
		return TRUE;
	}
	if (!in_entry && keyval == GDK_KEY_space) {
		on_play_toggle(NULL, NULL);
		return TRUE;
	}
	return FALSE;
}

/* ---------- UI 构建 ---------- */

static GtkWidget *build_searchable_page(const char *heading,
					const char *placeholder,
					GtkWidget **out_entry)
{
	GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget *title = gtk_label_new(heading);
	GtkWidget *entry = gtk_entry_new();
	GtkWidget *scr = gtk_scrolled_window_new();
	GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);

	gtk_widget_add_css_class(title, "page-title");
	gtk_label_set_xalign(GTK_LABEL(title), 0.0);
	gtk_widget_set_hexpand(title, TRUE);
	gtk_entry_set_placeholder_text(GTK_ENTRY(entry), placeholder);
	gtk_widget_add_css_class(entry, "m3-search");
	gtk_widget_set_size_request(entry, 240, -1);

	gtk_box_append(GTK_BOX(hdr), title);
	gtk_box_append(GTK_BOX(hdr), entry);
	gtk_box_append(GTK_BOX(root), hdr);

	gtk_widget_add_css_class(scr, "frameless-scroll");
	gtk_widget_set_vexpand(scr, TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scr), list);
	gtk_box_append(GTK_BOX(root), scr);

	g_object_set_data(G_OBJECT(root), "title-lbl", title);
	g_object_set_data(G_OBJECT(root), "list-box", list);
	*out_entry = entry;
	return root;
}

static GtkWidget *build_main_shell(void)
{
	GtkWidget *ov = gtk_overlay_new();
	GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	GtkWidget *info_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget *txt_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
	GtkWidget *ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget *prev_btn = gtk_button_new();
	GtkWidget *next_btn = gtk_button_new();
	GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *vol_ic = lumi_vector_icon_new(LUMI_ICON_VOL, 18);
	GtkWidget *set_btn = gtk_button_new_with_label("设置");
	GtkGesture *open_np_clk = gtk_gesture_click_new();

	gtk_button_set_child(GTK_BUTTON(prev_btn),
			     lumi_vector_icon_new(LUMI_ICON_PREV, 18));
	gtk_button_set_child(GTK_BUTTON(next_btn),
			     lumi_vector_icon_new(LUMI_ICON_NEXT, 18));

	app.wp_backdrop = lumi_backdrop_new();
	gtk_overlay_set_child(GTK_OVERLAY(ov), app.wp_backdrop);

	/* 页面堆叠（首页 / 歌单 / 歌单详情 / 收藏 / 曲库） */
	app.page_stack = gtk_stack_new();
	gtk_stack_set_transition_duration(GTK_STACK(app.page_stack), 240);
	gtk_widget_set_vexpand(app.page_stack, TRUE);
	gtk_widget_set_margin_top(app.page_stack, 10);
	gtk_widget_set_margin_start(app.page_stack, 16);
	gtk_widget_set_margin_end(app.page_stack, 16);

	app.home_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	app.playlists_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	app.pl_detail_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	app.favorites_box = build_searchable_page("我的收藏", "搜索收藏歌曲…",
						  &app.fav_search_entry);
	app.library_box = build_searchable_page("本地曲库", "搜索曲库歌曲… (Ctrl+F)",
						&app.search_entry);
	/* 为曲库页追加智能动态合集按钮、多选切换按钮与批量工具栏 */
	{
		GtkWidget *hdr = gtk_widget_get_first_child(app.library_box);
		static const char *const blbls[6] = {
			"全选", "+歌单", "+标签", "匹词", "删除", "完成"
		};
		int bi;

		app.lib_smart_btn = gtk_button_new_with_label("全部曲目");
		app.lib_multi_btn = gtk_button_new_with_label("多选");
		gtk_widget_add_css_class(app.lib_smart_btn, "m3-pill-outlined");
		gtk_widget_add_css_class(app.lib_multi_btn, "m3-pill-outlined");
		g_signal_connect(app.lib_smart_btn, "clicked",
				 G_CALLBACK(on_lib_smart_click), NULL);
		g_signal_connect(app.lib_multi_btn, "clicked",
				 G_CALLBACK(on_lib_multi_click), NULL);
		if (hdr && GTK_IS_BOX(hdr)) {
			gtk_box_append(GTK_BOX(hdr), app.lib_smart_btn);
			gtk_box_append(GTK_BOX(hdr), app.lib_multi_btn);
		}
		app.lib_batch_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		for (bi = 0; bi < 6; ++bi) {
			GtkWidget *b = gtk_button_new_with_label(blbls[bi]);

			gtk_widget_add_css_class(
				b, bi == 4 ? "m3-pill-danger"
					   : (bi == 5 ? "m3-pill-primary"
						      : "m3-pill-tonal"));
			gtk_widget_set_hexpand(b, TRUE);
			g_signal_connect(b, "clicked",
					 G_CALLBACK(on_batch_btn_click),
					 GINT_TO_POINTER(bi));
			gtk_box_append(GTK_BOX(app.lib_batch_bar), b);
		}
		gtk_widget_set_visible(app.lib_batch_bar, FALSE);
		gtk_box_insert_child_after(GTK_BOX(app.library_box),
					   app.lib_batch_bar, hdr);
	}

	g_signal_connect_swapped(app.fav_search_entry, "changed",
				 G_CALLBACK(rebuild_favorites_list), NULL);
	g_signal_connect_swapped(app.search_entry, "changed",
				 G_CALLBACK(rebuild_library_list), NULL);

	gtk_stack_add_named(GTK_STACK(app.page_stack), app.home_box, "home");
	gtk_stack_add_named(GTK_STACK(app.page_stack), app.playlists_box,
			    "playlists");
	gtk_stack_add_named(GTK_STACK(app.page_stack), app.pl_detail_box,
			    "pl_detail");
	gtk_stack_add_named(GTK_STACK(app.page_stack), app.favorites_box,
			    "favorites");
	gtk_stack_add_named(GTK_STACK(app.page_stack), app.library_box,
			    "library");

	/* 无框通透底栏 */
	gtk_widget_add_css_class(bottom, "frameless-bottom");
	app.bot_avatar = lumi_circle_avatar_new(NULL, 42, &app.pal);
	app.bot_title = gtk_label_new("未播放");
	app.bot_sub = gtk_label_new("就绪");
	app.bot_time = gtk_label_new("00:00 / 00:00");
	gtk_widget_add_css_class(app.bot_title, "now-title");
	gtk_widget_add_css_class(app.bot_sub, "now-lyric");
	gtk_widget_add_css_class(app.bot_time, "mono");
	gtk_label_set_xalign(GTK_LABEL(app.bot_title), 0.0);
	gtk_label_set_xalign(GTK_LABEL(app.bot_sub), 0.0);
	gtk_label_set_ellipsize(GTK_LABEL(app.bot_title), PANGO_ELLIPSIZE_END);
	gtk_label_set_ellipsize(GTK_LABEL(app.bot_sub), PANGO_ELLIPSIZE_END);
	gtk_widget_set_hexpand(txt_col, TRUE);
	gtk_box_append(GTK_BOX(txt_col), app.bot_title);
	gtk_box_append(GTK_BOX(txt_col), app.bot_sub);
	gtk_box_append(GTK_BOX(info_row), app.bot_avatar);
	gtk_box_append(GTK_BOX(info_row), txt_col);
	gtk_box_append(GTK_BOX(info_row), app.bot_time);
	gtk_widget_set_cursor_from_name(info_row, "pointer");
	gtk_event_controller_set_propagation_phase(
		GTK_EVENT_CONTROLLER(open_np_clk), GTK_PHASE_CAPTURE);
	g_signal_connect_swapped(open_np_clk, "pressed",
				 G_CALLBACK(open_now_playing), NULL);
	gtk_widget_add_controller(info_row, GTK_EVENT_CONTROLLER(open_np_clk));

	app.bot_scrubber = lumi_wavy_scrubber_new(on_scrubber_drag,
						  on_scrubber_seek, NULL);

	app.bot_play_btn = gtk_button_new();
	app.bot_play_ic = lumi_vector_icon_new(LUMI_ICON_PLAY, 22);
	gtk_button_set_child(GTK_BUTTON(app.bot_play_btn), app.bot_play_ic);
	app.bot_mode_btn = gtk_button_new_with_label(mode_labels[0]);
	app.bot_vol_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,
						     0.0, 1.0, 0.02);
	gtk_scale_set_draw_value(GTK_SCALE(app.bot_vol_scale), FALSE);
	gtk_widget_set_size_request(app.bot_vol_scale, 100, -1);

	gtk_widget_add_css_class(prev_btn, "m3-circle");
	gtk_widget_add_css_class(app.bot_play_btn, "m3-play");
	gtk_widget_add_css_class(next_btn, "m3-circle");
	gtk_widget_add_css_class(app.bot_mode_btn, "m3-pill-outlined");
	gtk_widget_add_css_class(set_btn, "m3-pill-outlined");
	gtk_widget_set_hexpand(spacer, TRUE);

	gtk_box_append(GTK_BOX(ctrl), prev_btn);
	gtk_box_append(GTK_BOX(ctrl), app.bot_play_btn);
	gtk_box_append(GTK_BOX(ctrl), next_btn);
	gtk_box_append(GTK_BOX(ctrl), app.bot_mode_btn);
	gtk_box_append(GTK_BOX(ctrl), spacer);
	gtk_box_append(GTK_BOX(ctrl), vol_ic);
	gtk_box_append(GTK_BOX(ctrl), app.bot_vol_scale);
	gtk_box_append(GTK_BOX(ctrl), set_btn);

	app.bot_imp_bar = gtk_progress_bar_new();
	gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(app.bot_imp_bar), TRUE);
	gtk_widget_set_visible(app.bot_imp_bar, FALSE);

	gtk_box_append(GTK_BOX(bottom), info_row);
	gtk_box_append(GTK_BOX(bottom), app.bot_scrubber);
	gtk_box_append(GTK_BOX(bottom), ctrl);
	gtk_box_append(GTK_BOX(bottom), app.bot_imp_bar);

	gtk_box_append(GTK_BOX(vbox), app.page_stack);
	gtk_box_append(GTK_BOX(vbox), bottom);
	gtk_overlay_add_overlay(GTK_OVERLAY(ov), vbox);

	g_signal_connect(prev_btn, "clicked", G_CALLBACK(on_prev_clicked), NULL);
	g_signal_connect(app.bot_play_btn, "clicked",
			 G_CALLBACK(on_play_toggle), NULL);
	g_signal_connect(next_btn, "clicked", G_CALLBACK(on_next_clicked), NULL);
	g_signal_connect(app.bot_mode_btn, "clicked",
			 G_CALLBACK(open_mode_popover), NULL);
	g_signal_connect(app.bot_vol_scale, "value-changed",
			 G_CALLBACK(on_volume_changed), NULL);
	g_signal_connect_swapped(set_btn, "clicked",
				 G_CALLBACK(open_settings_dialog), NULL);
	return ov;
}

static GtkWidget *build_now_playing_shell(void)
{
	GtkWidget *ov = gtk_overlay_new();
	GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	GtkWidget *set_btn = gtk_button_new_with_label("设置");
	GtkWidget *deck = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	GtkWidget *trow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *time_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *time_sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	GtkWidget *sp_l = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *sp_r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *prev_btn = gtk_button_new();
	GtkWidget *next_btn = gtk_button_new();
	GtkWidget *vol_ic = lumi_vector_icon_new(LUMI_ICON_VOL, 18);

	gtk_button_set_child(GTK_BUTTON(prev_btn),
			     lumi_vector_icon_new(LUMI_ICON_PREV, 18));
	gtk_button_set_child(GTK_BUTTON(next_btn),
			     lumi_vector_icon_new(LUMI_ICON_NEXT, 18));

	gtk_widget_add_css_class(ov, "np-root");
	app.np_backdrop = lumi_backdrop_new();
	gtk_overlay_set_child(GTK_OVERLAY(ov), app.np_backdrop);

	gtk_widget_set_margin_top(vbox, 12);
	gtk_widget_set_margin_bottom(vbox, 16);
	gtk_widget_set_margin_start(vbox, 24);
	gtk_widget_set_margin_end(vbox, 24);

	gtk_widget_add_css_class(set_btn, "np-pill");
	g_signal_connect_swapped(set_btn, "clicked",
				 G_CALLBACK(open_settings_dialog), NULL);

	/* 中央舞台：左侧大圆形封面 + 极坐标波浪环，右侧无框居中滚动歌词（纯音乐时自动居中大封面） */
	app.np_stage_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 28);
	gtk_widget_set_vexpand(app.np_stage_box, TRUE);
	gtk_widget_set_halign(app.np_stage_box, GTK_ALIGN_FILL);
	gtk_widget_set_valign(app.np_stage_box, GTK_ALIGN_FILL);

	app.np_polar = lumi_polar_ring_new(on_np_cover_click, on_scrubber_drag,
					   on_scrubber_seek, NULL);
	gtk_widget_set_hexpand(app.np_polar, TRUE);
	gtk_widget_set_vexpand(app.np_polar, TRUE);
	gtk_widget_set_halign(app.np_polar, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(app.np_polar, GTK_ALIGN_CENTER);

	app.np_lyrics_scr = gtk_scrolled_window_new();
	app.np_lyrics_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_widget_add_css_class(app.np_lyrics_scr, "frameless-scroll");
	gtk_widget_set_hexpand(app.np_lyrics_scr, TRUE);
	gtk_widget_set_vexpand(app.np_lyrics_scr, TRUE);
	gtk_widget_set_margin_top(app.np_lyrics_box, 40);
	gtk_widget_set_margin_bottom(app.np_lyrics_box, 40);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(app.np_lyrics_scr),
				      app.np_lyrics_box);
	{
		GtkEventController *sc = gtk_event_controller_scroll_new(
			GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);

		gtk_event_controller_set_propagation_phase(
			sc, GTK_PHASE_CAPTURE);
		g_signal_connect(sc, "scroll",
				 G_CALLBACK(on_np_lyrics_scroll), NULL);
		gtk_widget_add_controller(app.np_lyrics_scr, sc);
	}
	gtk_widget_set_visible(app.np_lyrics_scr, FALSE);

	gtk_box_append(GTK_BOX(app.np_stage_box), app.np_polar);
	gtk_box_append(GTK_BOX(app.np_stage_box), app.np_lyrics_scr);

	/* 无框底部播放控制区（标题 + 收藏心形 + 内置倍速 + 歌词菜单 + 波浪条 + 播放键） */
	app.np_title = gtk_label_new("未播放");
	gtk_widget_add_css_class(app.np_title, "np-title");
	gtk_label_set_xalign(GTK_LABEL(app.np_title), 0.0);
	gtk_label_set_ellipsize(GTK_LABEL(app.np_title), PANGO_ELLIPSIZE_END);
	gtk_widget_set_hexpand(app.np_title, TRUE);

	app.np_fav_btn = gtk_button_new_with_label("♡");
	app.np_speed_btn = gtk_button_new_with_label("倍速 1x");
	app.np_lyrics_btn = gtk_button_new_with_label("歌词");
	gtk_widget_add_css_class(app.np_fav_btn, "np-fav");
	gtk_widget_add_css_class(app.np_speed_btn, "np-pill");
	gtk_widget_add_css_class(app.np_lyrics_btn, "np-pill");
	g_signal_connect(app.np_fav_btn, "clicked",
			 G_CALLBACK(on_np_fav_click), NULL);
	g_signal_connect(app.np_speed_btn, "clicked",
			 G_CALLBACK(open_speed_popover), NULL);
	g_signal_connect(app.np_lyrics_btn, "clicked",
			 G_CALLBACK(open_lyrics_popover), NULL);

	gtk_box_append(GTK_BOX(trow), app.np_title);
	gtk_box_append(GTK_BOX(trow), app.np_fav_btn);
	gtk_box_append(GTK_BOX(trow), app.np_speed_btn);
	gtk_box_append(GTK_BOX(trow), app.np_lyrics_btn);

	app.np_scrubber = lumi_wavy_scrubber_new(on_scrubber_drag,
						 on_scrubber_seek, NULL);

	app.np_pos_lbl = gtk_label_new("00:00");
	app.np_dur_lbl = gtk_label_new("00:00");
	gtk_widget_add_css_class(app.np_pos_lbl, "np-mono");
	gtk_widget_add_css_class(app.np_dur_lbl, "np-mono");
	gtk_widget_set_hexpand(time_sp, TRUE);
	gtk_box_append(GTK_BOX(time_row), app.np_pos_lbl);
	gtk_box_append(GTK_BOX(time_row), time_sp);
	gtk_box_append(GTK_BOX(time_row), app.np_dur_lbl);

	app.np_mode_btn = gtk_button_new_with_label(mode_labels[0]);
	app.np_play_btn = gtk_button_new();
	app.np_play_ic = lumi_vector_icon_new(LUMI_ICON_PLAY, 24);
	gtk_button_set_child(GTK_BUTTON(app.np_play_btn), app.np_play_ic);
	app.np_vol_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,
						    0.0, 1.0, 0.02);
	gtk_scale_set_draw_value(GTK_SCALE(app.np_vol_scale), FALSE);
	gtk_widget_set_size_request(app.np_vol_scale, 100, -1);

	gtk_widget_add_css_class(app.np_mode_btn, "np-pill");
	gtk_widget_add_css_class(prev_btn, "np-circle");
	gtk_widget_add_css_class(app.np_play_btn, "np-play");
	gtk_widget_add_css_class(next_btn, "np-circle");
	gtk_widget_set_hexpand(sp_l, TRUE);
	gtk_widget_set_hexpand(sp_r, TRUE);

	gtk_box_append(GTK_BOX(ctrl), app.np_mode_btn);
	gtk_box_append(GTK_BOX(ctrl), sp_l);
	gtk_box_append(GTK_BOX(ctrl), prev_btn);
	gtk_box_append(GTK_BOX(ctrl), app.np_play_btn);
	gtk_box_append(GTK_BOX(ctrl), next_btn);
	gtk_box_append(GTK_BOX(ctrl), sp_r);
	gtk_box_append(GTK_BOX(ctrl), vol_ic);
	gtk_box_append(GTK_BOX(ctrl), app.np_vol_scale);
	gtk_box_append(GTK_BOX(ctrl), set_btn);

	gtk_box_append(GTK_BOX(deck), trow);
	gtk_box_append(GTK_BOX(deck), app.np_scrubber);
	gtk_box_append(GTK_BOX(deck), time_row);
	gtk_box_append(GTK_BOX(deck), ctrl);
	{
		GtkWidget *urow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

		gtk_widget_set_halign(urow, GTK_ALIGN_CENTER);
		app.np_ab_a_btn = gtk_button_new_with_label("设 A 点");
		app.np_ab_b_btn = gtk_button_new_with_label("设 B 点");
		app.np_ab_trim_btn = gtk_button_new_with_label("裁剪 AB");
		app.np_poster_btn = gtk_button_new_with_label("歌词海报");
		app.np_edit_lrc_btn = gtk_button_new_with_label("编辑歌词");
		gtk_widget_add_css_class(app.np_ab_a_btn, "np-pill");
		gtk_widget_add_css_class(app.np_ab_b_btn, "np-pill");
		gtk_widget_add_css_class(app.np_ab_trim_btn, "np-pill");
		gtk_widget_add_css_class(app.np_poster_btn, "np-pill");
		gtk_widget_add_css_class(app.np_edit_lrc_btn, "np-pill");
		gtk_widget_set_sensitive(app.np_ab_trim_btn, FALSE);
		g_signal_connect(app.np_ab_a_btn, "clicked",
				 G_CALLBACK(on_np_ab_a), NULL);
		g_signal_connect(app.np_ab_b_btn, "clicked",
				 G_CALLBACK(on_np_ab_b), NULL);
		g_signal_connect(app.np_ab_trim_btn, "clicked",
				 G_CALLBACK(on_np_ab_trim), NULL);
		g_signal_connect(app.np_poster_btn, "clicked",
				 G_CALLBACK(on_np_poster_click), NULL);
		g_signal_connect(app.np_edit_lrc_btn, "clicked",
				 G_CALLBACK(on_np_edit_lrc_click), NULL);
		gtk_box_append(GTK_BOX(urow), app.np_ab_a_btn);
		gtk_box_append(GTK_BOX(urow), app.np_ab_b_btn);
		gtk_box_append(GTK_BOX(urow), app.np_ab_trim_btn);
		gtk_box_append(GTK_BOX(urow), app.np_poster_btn);
		gtk_box_append(GTK_BOX(urow), app.np_edit_lrc_btn);
		gtk_box_append(GTK_BOX(deck), urow);
	}

	gtk_box_append(GTK_BOX(vbox), app.np_stage_box);
	gtk_box_append(GTK_BOX(vbox), deck);
	gtk_overlay_add_overlay(GTK_OVERLAY(ov), vbox);

	g_signal_connect(prev_btn, "clicked", G_CALLBACK(on_prev_clicked), NULL);
	g_signal_connect(app.np_play_btn, "clicked",
			 G_CALLBACK(on_play_toggle), NULL);
	g_signal_connect(next_btn, "clicked", G_CALLBACK(on_next_clicked), NULL);
	g_signal_connect(app.np_mode_btn, "clicked",
			 G_CALLBACK(open_mode_popover), NULL);
	g_signal_connect(app.np_vol_scale, "value-changed",
			 G_CALLBACK(on_volume_changed), NULL);
	return ov;
}

static int import_dropped_path(const char *src, int depth)
{
	int added = 0;

	if (!src || depth > 3)
		return 0;
	if (g_file_test(src, G_FILE_TEST_IS_DIR)) {
		GDir *d = g_dir_open(src, 0, NULL);
		const char *name;

		if (!d)
			return 0;
		while ((name = g_dir_read_name(d)) != NULL) {
			char *child = g_build_filename(src, name, NULL);

			added += import_dropped_path(child, depth + 1);
			g_free(child);
		}
		g_dir_close(d);
		return added;
	}
	if (g_file_test(src, G_FILE_TEST_IS_REGULAR)) {
		char *base = g_path_get_basename(src);

		if (is_supported_audio(base)) {
			char *adir = audio_dir();
			char *dst = g_build_filename(adir, base, NULL);
			GFile *gf_s = g_file_new_for_path(src);
			GFile *gf_d = g_file_new_for_path(dst);

			if (!g_file_test(dst, G_FILE_TEST_EXISTS) &&
			    g_file_copy(gf_s, gf_d, G_FILE_COPY_NONE, NULL,
					NULL, NULL, NULL)) {
				covers_extract_embedded(dst, base);
				++added;
			}
			g_object_unref(gf_s);
			g_object_unref(gf_d);
			g_free(dst);
			g_free(adir);
		}
		g_free(base);
	}
	return added;
}

static gboolean on_files_dropped(GtkDropTarget *t, const GValue *val,
				 double x, double y, gpointer u)
{
	GdkFileList *fl;
	GSList *list;
	GSList *it;
	int added = 0;

	(void)t;
	(void)x;
	(void)y;
	(void)u;
	if (!G_VALUE_HOLDS(val, GDK_TYPE_FILE_LIST))
		return FALSE;
	fl = g_value_get_boxed(val);
	list = gdk_file_list_get_files(fl);
	for (it = list; it; it = it->next) {
		char *p = g_file_get_path(G_FILE(it->data));

		if (p) {
			added += import_dropped_path(p, 0);
			g_free(p);
		}
	}
	g_slist_free(list);
	if (added > 0) {
		char msg[96];

		scan_library();
		rebuild_current_view();
		trigger_library_opt();
		g_snprintf(msg, sizeof(msg), "拖拽导入完成：新增 %d 首本地音频",
			   added);
		set_status(msg);
	}
	return TRUE;
}

static void on_window_destroy(GtkWidget *w, gpointer u)
{
	int64_t pos = player_position();

	app.closing = true;
	flush_listen_stats();
	clear_batch_queue();
	mpris_shutdown();
	float_lyrics_shutdown();
	sync_server_stop();
	audio_fx_shutdown();
	g_clear_pointer(&app.stat_track_fname, g_free);
	if (app.win_cancel) {
		g_cancellable_cancel(app.win_cancel);
		g_clear_object(&app.win_cancel);
	}
	if (app.progress_timer_id) {
		g_source_remove(app.progress_timer_id);
		app.progress_timer_id = 0;
	}
	if (app.sleep_timer_id) {
		g_source_remove(app.sleep_timer_id);
		app.sleep_timer_id = 0;
	}
	if (app.lyric_resume_timer_id) {
		g_source_remove(app.lyric_resume_timer_id);
		app.lyric_resume_timer_id = 0;
	}
	if (pos > 0)
		persist_last_playback((double)pos / 1e9);
	player_stop();
	lumi_settings_window_close();
	importer_cancel();
	audio_opt_request_stop();
	app.window = NULL;
}

static void act_play_pause(GSimpleAction *a, GVariant *v, gpointer u)
{
	on_play_toggle(NULL, NULL);
}

static void act_next(GSimpleAction *a, GVariant *v, gpointer u)
{
	on_next_clicked(NULL, NULL);
}

static void act_prev(GSimpleAction *a, GVariant *v, gpointer u)
{
	on_prev_clicked(NULL, NULL);
}

static void act_open_home(GSimpleAction *a, GVariant *v, gpointer u)
{
	close_now_playing();
	navigate_to(PAGE_HOME, NULL);
}

static void act_open_playlists(GSimpleAction *a, GVariant *v, gpointer u)
{
	close_now_playing();
	navigate_to(PAGE_PLAYLISTS, NULL);
}

static void act_open_favorites(GSimpleAction *a, GVariant *v, gpointer u)
{
	close_now_playing();
	navigate_to(PAGE_FAVORITES, NULL);
}

static void act_open_library(GSimpleAction *a, GVariant *v, gpointer u)
{
	close_now_playing();
	navigate_to(PAGE_LIBRARY, NULL);
}

static void act_open_now_playing(GSimpleAction *a, GVariant *v, gpointer u)
{
	open_now_playing();
}

static void act_open_settings(GSimpleAction *a, GVariant *v, gpointer u)
{
	open_settings_dialog();
}

static const GActionEntry app_actions[] = {
	{ "play-pause", act_play_pause, NULL, NULL, NULL, { 0 } },
	{ "next", act_next, NULL, NULL, NULL, { 0 } },
	{ "prev", act_prev, NULL, NULL, NULL, { 0 } },
	{ "open-home", act_open_home, NULL, NULL, NULL, { 0 } },
	{ "open-playlists", act_open_playlists, NULL, NULL, NULL, { 0 } },
	{ "open-favorites", act_open_favorites, NULL, NULL, NULL, { 0 } },
	{ "open-library", act_open_library, NULL, NULL, NULL, { 0 } },
	{ "open-now-playing", act_open_now_playing, NULL, NULL, NULL, { 0 } },
	{ "open-settings", act_open_settings, NULL, NULL, NULL, { 0 } },
};

static void mpris_cb_play(void *u)
{
	(void)u;
	if (app.playing) {
		player_play();
		update_play_buttons();
	} else if (app.tracks->len > 0) {
		on_play_toggle(NULL, NULL);
	}
}

static void mpris_cb_pause(void *u)
{
	(void)u;
	player_pause();
	update_play_buttons();
}

static void mpris_cb_toggle(void *u) { (void)u; on_play_toggle(NULL, NULL); }
static void mpris_cb_stop(void *u) { (void)u; player_stop(); update_play_buttons(); }
static void mpris_cb_next(void *u) { (void)u; on_next_clicked(NULL, NULL); }
static void mpris_cb_prev(void *u) { (void)u; on_prev_clicked(NULL, NULL); }

static void mpris_cb_seek(int64_t off_us, void *u)
{
	int64_t pos = player_position();

	(void)u;
	if (pos >= 0 && app.playing) {
		int64_t max_off = (INT64_MAX - pos) / 1000LL;
		int64_t min_off = -(pos / 1000LL);
		int64_t target;

		if (off_us > max_off)
			off_us = max_off;
		else if (off_us < min_off)
			off_us = min_off;
		target = pos + off_us * 1000LL;
		if (target < 0)
			target = 0;
		player_seek(target);
	}
}

static void mpris_cb_raise(void *u)
{
	(void)u;
	if (app.window)
		gtk_window_present(GTK_WINDOW(app.window));
}

static void mpris_cb_quit(void *u)
{
	(void)u;
	if (app.gapp)
		g_application_quit(G_APPLICATION(app.gapp));
}

static void on_activate(GtkApplication *gapp, gpointer unused)
{
	GtkWidget *header;
	GtkEventController *kctrl;

	if (app.window) {
		gtk_window_present(GTK_WINDOW(app.window));
		return;
	}
	app.closing = false;
	g_clear_object(&app.win_cancel);
	app.win_cancel = g_cancellable_new();
	g_action_map_add_action_entries(G_ACTION_MAP(gapp), app_actions,
					G_N_ELEMENTS(app_actions), NULL);
	settings_init_css();
	app.window = gtk_application_window_new(gapp);
	gtk_window_set_title(GTK_WINDOW(app.window), "LumiGTK");
	gtk_window_set_default_size(GTK_WINDOW(app.window), 1020, 700);
	gtk_widget_add_css_class(app.window, "lumigtk");
	g_signal_connect(app.window, "destroy",
			 G_CALLBACK(on_window_destroy), NULL);

	header = gtk_header_bar_new();
	gtk_widget_add_css_class(header, "lumi-header");
	gtk_header_bar_set_show_title_buttons(GTK_HEADER_BAR(header), TRUE);
	gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header),
					gtk_label_new(""));

	app.btn_left = gtk_button_new_with_label("♪  LumiGTK");
	gtk_widget_add_css_class(app.btn_left, "m3-ghost");
	gtk_header_bar_pack_start(GTK_HEADER_BAR(header), app.btn_left);
	g_signal_connect(app.btn_left, "clicked",
			 G_CALLBACK(on_left_header_clicked), NULL);

	app.btn_import = gtk_button_new_with_label("导入");
	gtk_widget_add_css_class(app.btn_import, "m3-pill-primary");
	gtk_header_bar_pack_end(GTK_HEADER_BAR(header), app.btn_import);
	g_signal_connect(app.btn_import, "clicked",
			 G_CALLBACK(on_open_import_clicked), NULL);

	gtk_window_set_titlebar(GTK_WINDOW(app.window), header);

	app.root_stack = gtk_stack_new();
	gtk_stack_set_transition_duration(GTK_STACK(app.root_stack), 280);
	gtk_stack_add_named(GTK_STACK(app.root_stack), build_main_shell(),
			    "main");
	app.np_overlay = build_now_playing_shell();
	gtk_stack_add_named(GTK_STACK(app.root_stack), app.np_overlay,
			    "now_playing");
	gtk_window_set_child(GTK_WINDOW(app.window), app.root_stack);

	app.gapp = gapp;
	kctrl = gtk_event_controller_key_new();
	g_signal_connect(kctrl, "key-pressed", G_CALLBACK(on_key_pressed), NULL);
	gtk_widget_add_controller(app.window, kctrl);

	{
		GtkDropTarget *dt = gtk_drop_target_new(GDK_TYPE_FILE_LIST,
							GDK_ACTION_COPY);

		g_signal_connect(dt, "drop", G_CALLBACK(on_files_dropped),
				 NULL);
		gtk_widget_add_controller(app.window, GTK_EVENT_CONTROLLER(dt));
	}
	if (app.cfg.desktop_lyrics)
		float_lyrics_show(app.gapp, true);

	/* 应用持久化配置 */
	app.show_lyrics = true;
	app.ab_a_ms = -1;
	app.ab_b_ms = -1;
	app.last_elrc_split = -1;
	if (!app.multi_sel)
		app.multi_sel = g_hash_table_new_full(g_str_hash, g_str_equal,
						      g_free, NULL);
	queue_set_mode(&app.queue, (enum play_mode)app.cfg.play_mode);
	player_set_volume(app.cfg.volume);
	player_set_mute(app.cfg.muted);
	player_set_speed(app.cfg.playback_speed);
	player_set_eq(app.cfg.eq_enabled, app.cfg.eq_bands);
	{
		static const struct mpris_callbacks mcbs = {
			.on_play = mpris_cb_play,
			.on_pause = mpris_cb_pause,
			.on_toggle = mpris_cb_toggle,
			.on_stop = mpris_cb_stop,
			.on_next = mpris_cb_next,
			.on_prev = mpris_cb_prev,
			.on_seek_delta_us = mpris_cb_seek,
			.on_raise = mpris_cb_raise,
			.on_quit = mpris_cb_quit,
		};

		mpris_init(&mcbs, NULL);
	}
	app.vol_updating = true;
	gtk_range_set_value(GTK_RANGE(app.bot_vol_scale), app.cfg.volume);
	gtk_range_set_value(GTK_RANGE(app.np_vol_scale), app.cfg.volume);
	app.vol_updating = false;
	update_mode_buttons();
	update_speed_button();

	scan_library();
	sync_queue_to_library();
	apply_theme_and_backdrop();
	navigate_to(PAGE_HOME, NULL);

	/* 启动时静默恢复上次播放位置 */
	if (app.cfg.remember_playback && app.cfg.last_track) {
		const char *last_p = find_track_by_fname(app.cfg.last_track);

		if (last_p)
			play_track_path(
				last_p,
				(int64_t)(app.cfg.last_position_sec * 1e9),
				true);
	} else if (app.tracks->len == 0) {
		set_status("曲库为空：复制视频链接后点击右上角“导入”");
	} else {
		char sb[64];

		g_snprintf(sb, sizeof(sb), "共 %u 首曲目", app.tracks->len);
		set_status(sb);
	}

	sync_progress_timer();
	trigger_stats_scan_async(true);
	trigger_library_opt();
	gtk_window_present(GTK_WINDOW(app.window));
}

int main(int argc, char **argv)
{
	GtkApplication *gapp;
	int status;

	player_preinit(&argc, &argv);
	settings_load(&app.cfg);
	queue_init(&app.queue);
	playlists_load(&app.playlists);
	favorites_load(&app.favorites);
	app.tracks = g_ptr_array_new_with_free_func(g_free);

	if (!player_init(on_player_eos, NULL)) {
		g_printerr("音频播放器初始化失败\n");
		return 1;
	}

	gapp = gtk_application_new("dev.lumigtk.app",
				   G_APPLICATION_DEFAULT_FLAGS);
	g_signal_connect(gapp, "activate", G_CALLBACK(on_activate), NULL);
	status = g_application_run(G_APPLICATION(gapp), argc, argv);

	g_object_unref(gapp);
	player_shutdown();
	lyrics_free(&app.lyrics);
	lumi_avatar_cache_clear();
	queue_free(&app.queue);
	playlists_free(&app.playlists);
	favorites_free(&app.favorites);
	settings_free(&app.cfg);
	g_clear_pointer(&app.multi_sel, g_hash_table_unref);
	g_clear_pointer(&app.batch_lrc_queue, g_ptr_array_unref);
	g_ptr_array_unref(app.tracks);
	g_free(app.playing);
	g_free(app.active_pl_id);
	g_free(app.status_text);
	return status;
}
