/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_DIALOGS_GTK_H
#define LUMIGTK_DIALOGS_GTK_H

#include <gtk/gtk.h>
#include <stdbool.h>
#include <stdint.h>

#include "monet.h"
#include "playlists.h"
#include "settings.h"

/* ---------- 通用名称输入弹窗 / 删除确认弹窗 / 导入音乐弹窗 / 歌单多选加歌 ---------- */

typedef void (*name_dialog_cb)(const char *text, void *data);
typedef void (*confirm_dialog_cb)(void *data);
typedef void (*import_dialog_cb)(const char *url_text, double start_sec,
				 double end_sec, void *data);
typedef void (*add_tracks_cb)(GPtrArray *selected_fnames, void *data);
typedef void (*crop_dialog_cb)(float cx, float cy, float cw, float ch,
			       void *data);

void lumi_open_crop_dialog(GtkWindow *parent, const char *title,
			   const char *img_path, float target_aspect,
			   bool circle_guide, crop_dialog_cb on_ok,
			   void *data, GDestroyNotify destroy_data);

void lumi_open_update_dialog(GtkWindow *parent, bool has_update,
			     const char *latest_ver, const char *release_title,
			     const char *summary, const char *release_notes,
			     const char *download_url);

void lumi_open_name_dialog(GtkWindow *parent, const char *title,
			   const char *initial, const char *placeholder,
			   const char *confirm_label, name_dialog_cb on_ok,
			   void *data, GDestroyNotify destroy_data);

void lumi_open_lyrics_editor(GtkWindow *parent, const char *track_title,
			     const char *init_text, name_dialog_cb on_save,
			     void *data, GDestroyNotify destroy_data);

void lumi_open_confirm_delete(GtkWindow *parent, const char *title,
			      const char *message, confirm_dialog_cb on_ok,
			      void *data, GDestroyNotify destroy_data);

void lumi_open_import_dialog(GtkWindow *parent, import_dialog_cb on_url,
			     confirm_dialog_cb on_pick_local, void *data);

void lumi_open_add_tracks_dialog(GtkWindow *parent,
				 const struct playlist_item *pl,
				 GPtrArray *all_track_paths,
				 const struct monet_palette *pal,
				 add_tracks_cb on_add, void *data,
				 GDestroyNotify destroy_data);

/* ---------- 5 卡片可滚动 M3 设置窗口 ---------- */

struct settings_view_info {
	int		track_count;
	uint64_t	library_bytes;
	uint64_t	cache_bytes;
	bool		has_cookies;
	bool		updating_ytdl;
	int		sleep_remaining_sec;
	int		sleep_selected_min;
	bool		opt_running;
	int		opt_done;
	int		opt_total;
	uint64_t	opt_bytes_saved;
};

struct settings_callbacks {
	void (*on_settings_changed)(void *data);
	void (*on_pick_wallpaper)(GtkWindow *win, void *data);
	void (*on_crop_wallpaper)(GtkWindow *win, void *data);
	void (*on_clear_wallpaper)(void *data);
	void (*on_sleep_timer)(int minutes, void *data);
	void (*on_bitrate_changed)(int kbps, void *data);
	void (*on_optimize_toggle)(bool enabled, void *data);
	void (*on_import_local)(GtkWindow *win, void *data);
	void (*on_import_folder)(GtkWindow *win, void *data);
	void (*on_open_audio_dir)(void *data);
	void (*on_clear_cache)(void *data);
	void (*on_import_cookies)(GtkWindow *win, void *data);
	void (*on_clear_cookies)(void *data);
	void (*on_update_ytdl)(void *data);
	void (*on_replay_gain_toggle)(bool enabled, void *data);
	void (*on_eq_changed)(bool enabled, int preset, const int bands[5],
			      void *data);
	void (*on_audio_reactive_toggle)(bool enabled, void *data);
	void (*on_crossfade_changed)(int ms, void *data);
	void (*on_desktop_lyrics_toggle)(bool enabled, void *data);
	void (*on_toggle_mini_mode)(void *data);
	void (*on_open_stats)(GtkWindow *win, void *data);
	void (*on_export_stats_poster)(GtkWindow *win, void *data);
	void (*on_open_lan_sync)(GtkWindow *win, void *data);
	void (*on_export_backup)(GtkWindow *win, void *data);
	void (*on_import_backup)(GtkWindow *win, void *data);
	void (*on_check_update)(void *data);
	void (*on_query_info)(struct settings_view_info *out, void *data);
};

void lumi_settings_window_open(GtkWindow *parent, struct app_settings *cfg,
			       const struct monet_palette *pal,
			       const struct settings_callbacks *cbs,
			       void *data);
void lumi_settings_window_refresh(const struct app_settings *cfg,
				  const struct monet_palette *pal);
void lumi_settings_window_close(void);

#endif /* LUMIGTK_DIALOGS_GTK_H */
