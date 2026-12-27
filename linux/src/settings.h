/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_SETTINGS_H
#define LUMIGTK_SETTINGS_H

#include <glib.h>
#include <stdbool.h>

#include "monet.h"

enum theme_mode {
	THEME_LIGHT = 0,
	THEME_DARK = 1,
};

/*
 * struct app_settings - Linux 客户端持久化配置（向后兼容旧版 settings.ini）
 */
struct app_settings {
	enum theme_mode	mode;
	char		*wallpaper;
	double		panel_alpha;
	int		play_mode;
	bool		autoplay_import;
	double		playback_speed;
	bool		optimize_audio;
	int		audio_bitrate_kbps;
	double		volume;
	bool		muted;
	bool		now_playing_blur_bg;
	bool		cover_dynamic_color;
	bool		cover_vinyl_spin;
	bool		wavy_ring_enabled;
	bool		remember_playback;
	bool		replay_gain;
	bool		eq_enabled;
	int		eq_preset;
	int		eq_bands[5];
	bool		audio_reactive;
	int		crossfade_ms;
	bool		desktop_lyrics;
	char		*last_track;
	double		last_position_sec;
	int		colors[3][3];
};

void settings_load(struct app_settings *s);
void settings_save(const struct app_settings *s);
void settings_free(struct app_settings *s);
void settings_eq_preset_gains(int preset, int out_bands[5]);

void settings_set_wallpaper(struct app_settings *s, const char *path);
bool settings_set_wallpaper_cropped(struct app_settings *s, const char *src,
				    float cx, float cy, float cw, float ch);
void settings_clear_wallpaper(struct app_settings *s);

/* 曲目自定义排序（~/.config/lumigtk/track_order.txt） */
GPtrArray *track_order_load(void);
void track_order_save(GPtrArray *file_names);

/* GTK4 CSS 提供者（主界面与全屏播放页各自隔离，绝不串色） */
void settings_init_css(void);
void settings_apply(const struct app_settings *s,
		    struct monet_palette *out_pal);
void settings_apply_now_playing(const struct app_settings *s,
				const int *cover_seed_rgb,
				struct monet_palette *out_np_pal);

#endif /* LUMIGTK_SETTINGS_H */
