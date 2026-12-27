/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 客户端持久化设置与 Material Design 3 无框通透 CSS 生成器。
 * 全局界面使用主色板（settings_apply），全屏播放页使用独立 .np-root 命名空间
 * （settings_apply_now_playing），严格隔离封面取色不串染主页/曲库。
 */
#include <gtk/gtk.h>
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>
#include "common.h"
#include "covers.h"
#include "monet.h"
#include "settings.h"

static GtkCssProvider *main_css_provider;
static GtkCssProvider *np_css_provider;

static void set_default_colors(struct app_settings *s)
{
	monet_preset_rgb(0, s->colors[0]);
	monet_preset_rgb(1, s->colors[1]);
	monet_preset_rgb(2, s->colors[2]);
}

static char *settings_path(void)
{
	char *dir = config_dir();
	char *path = g_build_filename(dir, "settings.ini", NULL);

	g_free(dir);
	return path;
}

static char *track_order_path(void)
{
	char *dir = config_dir();
	char *path = g_build_filename(dir, "track_order.txt", NULL);

	g_free(dir);
	return path;
}

static int normalize_bitrate(int kbps)
{
	if (kbps == 192 || kbps == 256)
		return kbps;
	return 128;
}

void settings_eq_preset_gains(int preset, int out_bands[5])
{
	static const int presets[6][5] = {
		{  0,  0,  0,  0,  0 },	/* 原声 */
		{  2,  1,  0,  2,  3 },	/* 流行 */
		{ -2,  1,  4,  3,  0 },	/* 人声 */
		{  6,  4,  0, -1,  1 },	/* 重低音 */
		{  3,  1,  2,  4,  4 },	/* ACG */
		{ -3,  0,  2,  1, -4 },	/* 深夜 */
	};
	int idx = (preset >= 0 && preset < 6) ? preset : 0;
	int i;

	for (i = 0; i < 5; ++i)
		out_bands[i] = presets[idx][i];
}

void settings_load(struct app_settings *s)
{
	GKeyFile *kf = g_key_file_new();
	char *path = settings_path();
	char *str;
	int i;

	memset(s, 0, sizeof(*s));
	s->mode = THEME_DARK;
	s->panel_alpha = 0.88;
	s->play_mode = 0;
	s->autoplay_import = false;
	s->playback_speed = 1.0;
	s->optimize_audio = true;
	s->audio_bitrate_kbps = 128;
	s->volume = 1.0;
	s->muted = false;
	s->now_playing_blur_bg = true;
	s->cover_dynamic_color = true;
	s->cover_vinyl_spin = true;
	s->wavy_ring_enabled = true;
	s->remember_playback = true;
	s->replay_gain = true;
	s->eq_enabled = false;
	s->eq_preset = 0;
	settings_eq_preset_gains(0, s->eq_bands);
	s->audio_reactive = true;
	s->crossfade_ms = 600;
	s->desktop_lyrics = false;
	s->last_position_sec = 0.0;
	set_default_colors(s);

	if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
		str = g_key_file_get_string(kf, "ui", "mode", NULL);
		if (str) {
			s->mode = strcmp(str, "light") == 0
				  ? THEME_LIGHT : THEME_DARK;
			g_free(str);
		}
		str = g_key_file_get_string(kf, "ui", "wallpaper", NULL);
		if (str && g_file_test(str, G_FILE_TEST_IS_REGULAR))
			s->wallpaper = str;
		else
			g_free(str);

		if (g_key_file_has_key(kf, "ui", "panel_alpha", NULL))
			s->panel_alpha = g_key_file_get_double(
				kf, "ui", "panel_alpha", NULL);
		if (s->panel_alpha < 0.3)
			s->panel_alpha = 0.3;
		if (s->panel_alpha > 1.0)
			s->panel_alpha = 1.0;

		if (g_key_file_has_key(kf, "ui", "now_playing_blur_bg", NULL))
			s->now_playing_blur_bg = g_key_file_get_boolean(
				kf, "ui", "now_playing_blur_bg", NULL);
		if (g_key_file_has_key(kf, "ui", "cover_dynamic_color", NULL))
			s->cover_dynamic_color = g_key_file_get_boolean(
				kf, "ui", "cover_dynamic_color", NULL);
		if (g_key_file_has_key(kf, "ui", "cover_vinyl_spin", NULL))
			s->cover_vinyl_spin = g_key_file_get_boolean(
				kf, "ui", "cover_vinyl_spin", NULL);
		if (g_key_file_has_key(kf, "ui", "wavy_ring_enabled", NULL))
			s->wavy_ring_enabled = g_key_file_get_boolean(
				kf, "ui", "wavy_ring_enabled", NULL);
		if (g_key_file_has_key(kf, "ui", "audio_reactive", NULL))
			s->audio_reactive = g_key_file_get_boolean(
				kf, "ui", "audio_reactive", NULL);
		if (g_key_file_has_key(kf, "ui", "desktop_lyrics", NULL))
			s->desktop_lyrics = g_key_file_get_boolean(
				kf, "ui", "desktop_lyrics", NULL);

		if (g_key_file_has_key(kf, "player", "play_mode", NULL))
			s->play_mode = g_key_file_get_integer(
				kf, "player", "play_mode", NULL);
		if (s->play_mode < 0 || s->play_mode > 3)
			s->play_mode = 0;

		if (g_key_file_has_key(kf, "player", "autoplay_import", NULL))
			s->autoplay_import = g_key_file_get_boolean(
				kf, "player", "autoplay_import", NULL);
		if (g_key_file_has_key(kf, "player", "playback_speed", NULL))
			s->playback_speed = g_key_file_get_double(
				kf, "player", "playback_speed", NULL);
		if (s->playback_speed < 0.5 || s->playback_speed > 2.0)
			s->playback_speed = 1.0;

		if (g_key_file_has_key(kf, "player", "optimize_audio", NULL))
			s->optimize_audio = g_key_file_get_boolean(
				kf, "player", "optimize_audio", NULL);
		if (g_key_file_has_key(kf, "player", "audio_bitrate_kbps", NULL))
			s->audio_bitrate_kbps = normalize_bitrate(
				g_key_file_get_integer(
					kf, "player", "audio_bitrate_kbps", NULL));
		if (g_key_file_has_key(kf, "player", "volume", NULL))
			s->volume = g_key_file_get_double(
				kf, "player", "volume", NULL);
		if (s->volume < 0.0)
			s->volume = 0.0;
		if (s->volume > 1.0)
			s->volume = 1.0;
		if (g_key_file_has_key(kf, "player", "muted", NULL))
			s->muted = g_key_file_get_boolean(
				kf, "player", "muted", NULL);
		if (g_key_file_has_key(kf, "player", "remember_playback", NULL))
			s->remember_playback = g_key_file_get_boolean(
				kf, "player", "remember_playback", NULL);
		if (g_key_file_has_key(kf, "player", "replay_gain", NULL))
			s->replay_gain = g_key_file_get_boolean(
				kf, "player", "replay_gain", NULL);
		if (g_key_file_has_key(kf, "player", "eq_enabled", NULL))
			s->eq_enabled = g_key_file_get_boolean(
				kf, "player", "eq_enabled", NULL);
		if (g_key_file_has_key(kf, "player", "eq_preset", NULL)) {
			int ep = g_key_file_get_integer(
				kf, "player", "eq_preset", NULL);

			if (ep < 0 || ep > 5)
				ep = 0;
			s->eq_preset = ep;
			settings_eq_preset_gains(ep, s->eq_bands);
		}
		for (i = 0; i < 5; ++i) {
			char ek[16];

			g_snprintf(ek, sizeof(ek), "eq_band%d", i);
			if (g_key_file_has_key(kf, "player", ek, NULL)) {
				int v = g_key_file_get_integer(
					kf, "player", ek, NULL);

				if (v < -12)
					v = -12;
				if (v > 12)
					v = 12;
				s->eq_bands[i] = v;
			}
		}
		if (g_key_file_has_key(kf, "player", "crossfade_ms", NULL)) {
			int cf = g_key_file_get_integer(
				kf, "player", "crossfade_ms", NULL);

			if (cf < 0)
				cf = 0;
			if (cf > 3000)
				cf = 3000;
			s->crossfade_ms = cf;
		}
		str = g_key_file_get_string(kf, "player", "last_track", NULL);
		if (str && *str)
			s->last_track = str;
		else
			g_free(str);
		if (g_key_file_has_key(kf, "player", "last_position_sec", NULL))
			s->last_position_sec = g_key_file_get_double(
				kf, "player", "last_position_sec", NULL);
		if (s->last_position_sec < 0.0)
			s->last_position_sec = 0.0;

		for (i = 0; i < 3; ++i) {
			char key[16];
			unsigned int ur, ug, ub;

			g_snprintf(key, sizeof(key), "color%d", i + 1);
			str = g_key_file_get_string(kf, "palette", key, NULL);
			if (str && sscanf(str, "#%2x%2x%2x", &ur, &ug, &ub) == 3) {
				s->colors[i][0] = (int)ur;
				s->colors[i][1] = (int)ug;
				s->colors[i][2] = (int)ub;
			}
			g_free(str);
		}
	}
	g_key_file_free(kf);
	g_free(path);
}

void settings_save(const struct app_settings *s)
{
	GKeyFile *kf = g_key_file_new();
	char *path = settings_path();
	gchar *data;
	gsize len = 0;
	int i;

	g_key_file_set_string(kf, "ui", "mode",
			      s->mode == THEME_DARK ? "dark" : "light");
	if (s->wallpaper && *s->wallpaper)
		g_key_file_set_string(kf, "ui", "wallpaper", s->wallpaper);
	g_key_file_set_double(kf, "ui", "panel_alpha", s->panel_alpha);
	g_key_file_set_boolean(kf, "ui", "now_playing_blur_bg",
			       s->now_playing_blur_bg);
	g_key_file_set_boolean(kf, "ui", "cover_dynamic_color",
			       s->cover_dynamic_color);
	g_key_file_set_boolean(kf, "ui", "cover_vinyl_spin",
			       s->cover_vinyl_spin);
	g_key_file_set_boolean(kf, "ui", "wavy_ring_enabled",
			       s->wavy_ring_enabled);
	g_key_file_set_boolean(kf, "ui", "audio_reactive", s->audio_reactive);
	g_key_file_set_boolean(kf, "ui", "desktop_lyrics", s->desktop_lyrics);

	g_key_file_set_integer(kf, "player", "play_mode", s->play_mode);
	g_key_file_set_boolean(kf, "player", "autoplay_import",
			       s->autoplay_import);
	g_key_file_set_double(kf, "player", "playback_speed",
			      s->playback_speed);
	g_key_file_set_boolean(kf, "player", "optimize_audio",
			       s->optimize_audio);
	g_key_file_set_integer(kf, "player", "audio_bitrate_kbps",
			       normalize_bitrate(s->audio_bitrate_kbps));
	g_key_file_set_double(kf, "player", "volume", s->volume);
	g_key_file_set_boolean(kf, "player", "muted", s->muted);
	g_key_file_set_boolean(kf, "player", "remember_playback",
			       s->remember_playback);
	g_key_file_set_boolean(kf, "player", "replay_gain", s->replay_gain);
	g_key_file_set_boolean(kf, "player", "eq_enabled", s->eq_enabled);
	g_key_file_set_integer(kf, "player", "eq_preset", s->eq_preset);
	for (i = 0; i < 5; ++i) {
		char ek[16];

		g_snprintf(ek, sizeof(ek), "eq_band%d", i);
		g_key_file_set_integer(kf, "player", ek, s->eq_bands[i]);
	}
	g_key_file_set_integer(kf, "player", "crossfade_ms", s->crossfade_ms);
	if (s->last_track && *s->last_track)
		g_key_file_set_string(kf, "player", "last_track",
				      s->last_track);
	g_key_file_set_double(kf, "player", "last_position_sec",
			      s->last_position_sec);

	for (i = 0; i < 3; ++i) {
		char key[16];
		char *hex;

		g_snprintf(key, sizeof(key), "color%d", i + 1);
		hex = g_strdup_printf("#%02x%02x%02x", s->colors[i][0],
				      s->colors[i][1], s->colors[i][2]);
		g_key_file_set_string(kf, "palette", key, hex);
		g_free(hex);
	}

	data = g_key_file_to_data(kf, &len, NULL);
	if (data) {
		atomic_write_file(path, data, len);
		g_free(data);
	}
	g_key_file_free(kf);
	g_free(path);
}

void settings_free(struct app_settings *s)
{
	g_clear_pointer(&s->wallpaper, g_free);
	g_clear_pointer(&s->last_track, g_free);
}

void settings_set_wallpaper(struct app_settings *s, const char *path)
{
	int colors[3][3];

	g_free(s->wallpaper);
	s->wallpaper = g_strdup(path);
	if (monet_extract_palette_from_image(path, colors))
		memcpy(s->colors, colors, sizeof(colors));
}

bool settings_set_wallpaper_cropped(struct app_settings *s, const char *src,
				    float cx, float cy, float cw, float ch)
{
	char *dir;
	char *dst;
	char *tmp;

	if (!s || !src || !*src)
		return false;
	dir = config_dir();
	dst = g_build_filename(dir, "wallpaper_custom.jpg", NULL);
	tmp = g_build_filename(dir, "wallpaper_custom.tmp", NULL);
	g_free(dir);
	if (!covers_save_cropped_jpeg(src, tmp, cx, cy, cw, ch, 2560)) {
		g_unlink(tmp);
		g_free(tmp);
		g_free(dst);
		return false;
	}
	if (!move_or_copy_replace(tmp, dst)) {
		g_unlink(tmp);
		g_free(tmp);
		g_free(dst);
		return false;
	}
	settings_set_wallpaper(s, dst);
	g_free(tmp);
	g_free(dst);
	return true;
}

void settings_clear_wallpaper(struct app_settings *s)
{
	g_clear_pointer(&s->wallpaper, g_free);
}

GPtrArray *track_order_load(void)
{
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	char *path = track_order_path();
	char *content = NULL;

	if (g_file_get_contents(path, &content, NULL, NULL) && content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		guint i;

		for (i = 0; lines[i]; ++i) {
			char *t = g_strstrip(lines[i]);

			if (*t)
				g_ptr_array_add(out, g_strdup(t));
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(path);
	return out;
}

void track_order_save(GPtrArray *file_names)
{
	GString *buf = g_string_new(NULL);
	char *path = track_order_path();
	guint i;

	for (i = 0; file_names && i < file_names->len; ++i) {
		const char *name = g_ptr_array_index(file_names, i);

		if (name && *name) {
			g_string_append(buf, name);
			g_string_append_c(buf, '\n');
		}
	}
	atomic_write_file(path, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(path);
}

/* ---------- GTK4 CSS（M3 Expressive 无框通透 + 独立播放页配色隔离） ---------- */

static void append_rgba(GString *out, const char *name,
			struct monet_rgba c, double alpha_override)
{
	char abuf[G_ASCII_DTOSTR_BUF_SIZE];
	int r = (int)(c.r * 255.0 + 0.5);
	int g = (int)(c.g * 255.0 + 0.5);
	int b = (int)(c.b * 255.0 + 0.5);
	double a = alpha_override >= 0.0 ? alpha_override : c.a;

	r = r < 0 ? 0 : (r > 255 ? 255 : r);
	g = g < 0 ? 0 : (g > 255 ? 255 : g);
	b = b < 0 ? 0 : (b > 255 ? 255 : b);
	g_ascii_formatd(abuf, sizeof(abuf), "%.3f", a);
	g_string_append_printf(out, "@define-color %s rgba(%d,%d,%d,%s);\n",
			       name, r, g, b, abuf);
}

static const char *const main_css_rules_a =
	"window.lumigtk { background-color: @m3_surface; color: @m3_on_surface; }\n"
	"window.lumigtk-dlg { background-color: @m3_surface_con; color: @m3_on_surface; }\n"
	".wallpaper-scrim { background-color: @m3_scrim; }\n"
	"headerbar.lumi-header, headerbar.lumi-header:backdrop {"
	" background-image: none; background-color: @m3_header_bg;"
	" color: @m3_on_surface; box-shadow: none; border: none;"
	" padding: 4px 10px; }\n"
	"headerbar.lumi-header windowcontrols button,"
	" headerbar.lumi-header windowcontrols image { color: @m3_on_surface; }\n"
	"headerbar.lumi-header windowcontrols button:hover {"
	" background-color: alpha(@m3_on_surface, 0.10); border-radius: 999px; }\n"
	/* 取消多余外框模版：列表与底栏直接通透悬浮在壁纸之上 */
	".frameless-scroll, .frameless-scroll > viewport {"
	" background-color: transparent; background-image: none; border: none; }\n"
	".frameless-bottom { background-color: transparent; border: none;"
	" padding: 8px 16px 10px 16px; }\n"
	/* M3 纯圆按钮与全胶囊按钮 */
	"button.m3-circle { border-radius: 999px; padding: 0;"
	" min-width: 42px; min-height: 42px; background-image: none;"
	" background-color: @m3_sec_con; color: @m3_on_sec_con; border: none; }\n"
	"button.m3-circle:hover { background-color: shade(@m3_sec_con, 1.08); }\n"
	"button.m3-play { border-radius: 999px; padding: 0;"
	" min-width: 50px; min-height: 50px; background-image: none;"
	" background-color: @m3_pri; color: @m3_on_pri; border: none; }\n"
	"button.m3-play:hover { background-color: shade(@m3_pri, 1.08); }\n"
	"button.m3-pill-primary { border-radius: 999px; padding: 6px 16px;"
	" background-image: none; background-color: @m3_pri; color: @m3_on_pri;"
	" border: none; font-weight: 600; }\n"
	"button.m3-pill-primary:hover { background-color: shade(@m3_pri, 1.08); }\n"
	"button.m3-pill-tonal { border-radius: 999px; padding: 6px 14px;"
	" background-image: none; background-color: @m3_sec_con;"
	" color: @m3_on_sec_con; border: none; font-weight: 500; }\n"
	"button.m3-pill-tonal:hover { background-color: shade(@m3_sec_con, 1.08); }\n"
	"button.m3-pill-outlined { border-radius: 999px; padding: 6px 14px;"
	" background-image: none; background-color: @m3_chip_bg;"
	" color: @m3_on_surface; border: 1px solid @m3_outline_var; }\n"
	"button.m3-pill-outlined:hover { background-color: @m3_sec_con;"
	" color: @m3_on_sec_con; }\n"
	"button.m3-pill-outlined.active { background-color: @m3_sec_con;"
	" color: @m3_on_sec_con; border-color: @m3_pri; font-weight: 600; }\n"
	"button.m3-pill-danger { border-radius: 999px; padding: 6px 16px;"
	" background-image: none; background-color: @m3_error; color: @m3_on_error;"
	" border: none; font-weight: 600; }\n"
	"button.m3-ghost { border-radius: 999px; padding: 6px 10px;"
	" background-image: none; background-color: transparent;"
	" color: @m3_on_surface; border: none; }\n"
	"button.m3-ghost:hover { background-color: alpha(@m3_on_surface, 0.10); }\n";

static const char *const main_css_rules_b =
	/* 首页三大封面入口卡片 */
	".home-card { border-radius: 24px; background-color: @m3_card_bg;"
	" border: 1px solid @m3_outline_var; padding: 0; }\n"
	".home-card-title { color: #ffffff; font-size: 22px; font-weight: 700; }\n"
	".home-card-sub { color: rgba(255,255,255,0.86); font-size: 13px; }\n"
	/* 曲目行与歌单行（无外框，悬停/激活柔和胶囊高亮） */
	".track-row { padding: 6px 10px; border-radius: 999px;"
	" background-color: transparent; }\n"
	".track-row:hover { background-color: alpha(@m3_on_surface, 0.08); }\n"
	".track-row.selected { background-color: alpha(@m3_sec_con, 0.80);"
	" color: @m3_on_sec_con; }\n"
	".pl-row { padding: 8px 12px; border-radius: 18px;"
	" background-color: transparent; }\n"
	".pl-row:hover { background-color: alpha(@m3_on_surface, 0.08); }\n"
	/* 文本与搜索框（壁纸上方附带柔和投影，避免亮色/花哨壁纸吞字） */
	".page-title { font-size: 20px; font-weight: 700; color: @m3_on_surface;"
	" text-shadow: 0 1px 3px @m3_txt_shadow; }\n"
	".now-title { font-size: 15px; font-weight: 600; color: @m3_on_surface;"
	" text-shadow: 0 1px 3px @m3_txt_shadow; }\n"
	".now-lyric { font-size: 13px; font-weight: 600; color: @m3_pri;"
	" text-shadow: 0 1px 4px @m3_txt_shadow; }\n"
	".muted { color: @m3_on_surface_var; font-size: 12.5px; font-weight: 500;"
	" text-shadow: 0 1px 3px @m3_txt_shadow; }\n"
	".mono { font-family: monospace; font-size: 12.5px; font-weight: 500;"
	" color: @m3_on_surface_var; text-shadow: 0 1px 3px @m3_txt_shadow; }\n"
	".track-row label, .pl-row label {"
	" text-shadow: 0 1px 3px @m3_txt_shadow; }\n"
	"entry.m3-search { border-radius: 999px; background-color: @m3_chip_bg;"
	" color: @m3_on_surface; border: 1px solid @m3_outline_var;"
	" padding: 6px 14px; }\n"
	"entry.m3-search:focus-within { border-color: @m3_pri; }\n"
	/* 设置页 M3 卡片 */
	".settings-card { background-color: @m3_surface_low; border-radius: 20px;"
	" border: 1px solid @m3_outline_var; padding: 16px; }\n"
	".settings-card-title { color: @m3_pri; font-size: 14px; font-weight: 700; }\n"
	".settings-sub { color: @m3_on_surface_var; font-size: 12px; }\n"
	/* 进度条与滑块 */
	"progressbar trough { background-color: alpha(@m3_on_surface, 0.16);"
	" border-radius: 999px; min-height: 6px; }\n"
	"progressbar progress { background-color: @m3_pri; border-radius: 999px;"
	" min-height: 6px; }\n"
	"scale trough { background-color: alpha(@m3_on_surface, 0.18);"
	" border-radius: 999px; min-height: 6px; }\n"
	"scale highlight { background-color: @m3_pri; border-radius: 999px; }\n"
	"scale slider { background-color: @m3_pri; border-radius: 999px;"
	" min-width: 14px; min-height: 14px; margin: -4px; }\n"
	"popover.background > contents { background-color: @m3_surface_high;"
	" color: @m3_on_surface; border-radius: 18px;"
	" border: 1px solid @m3_outline_var; padding: 6px; }\n"
	"button.menu-item { border-radius: 999px; padding: 7px 14px;"
	" background-image: none; background-color: transparent;"
	" color: @m3_on_surface; border: none; }\n"
	"button.menu-item:hover { background-color: @m3_sec_con;"
	" color: @m3_on_sec_con; }\n"
	"button.menu-item.danger { color: @m3_error; }\n";

static const char *const np_css_rules =
	".np-root { color: @np_on_surface; }\n"
	".np-root .np-title { font-size: 20px; font-weight: 700;"
	" color: @np_on_surface; }\n"
	".np-root .np-mono { font-family: monospace; font-size: 12px;"
	" color: @np_on_surface_var; }\n"
	".np-root .np-lyric-line { font-size: 15px;"
	" color: alpha(@np_on_surface, 0.65); padding: 4px 10px;"
	" border-radius: 10px; }\n"
	".np-root .np-lyric-line.active { font-size: 19px; font-weight: 700;"
	" color: @np_pri; }\n"
	".np-root button.np-play { border-radius: 999px; padding: 0;"
	" min-width: 56px; min-height: 56px; background-image: none;"
	" background-color: @np_pri; color: @np_on_pri; border: none; }\n"
	".np-root button.np-circle { border-radius: 999px; padding: 0;"
	" min-width: 44px; min-height: 44px; background-image: none;"
	" background-color: alpha(@np_sec_con, 0.88);"
	" color: @np_on_sec_con; border: none; }\n"
	".np-root button.np-pill { border-radius: 999px; padding: 6px 13px;"
	" background-image: none; background-color: alpha(@np_surface_con, 0.56);"
	" color: @np_on_surface; border: 1px solid alpha(@np_outline_var, 0.65); }\n"
	".np-root button.np-pill:hover { background-color: @np_sec_con;"
	" color: @np_on_sec_con; }\n"
	".np-root button.np-pill.active { background-color: @np_sec_con;"
	" color: @np_on_sec_con; border-color: @np_pri; }\n"
	".np-root button.np-fav { border-radius: 999px; padding: 0;"
	" min-width: 38px; min-height: 38px; background-image: none;"
	" background-color: transparent; color: @np_on_surface_var; border: none; }\n"
	".np-root button.np-fav.liked { color: @np_pri; }\n"
	".np-root scale highlight { background-color: @np_pri; }\n"
	".np-root scale slider { background-color: @np_pri; }\n";

void settings_init_css(void)
{
	GdkDisplay *disp = gdk_display_get_default();

	main_css_provider = gtk_css_provider_new();
	np_css_provider = gtk_css_provider_new();
	gtk_style_context_add_provider_for_display(
		disp, GTK_STYLE_PROVIDER(main_css_provider),
		GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	gtk_style_context_add_provider_for_display(
		disp, GTK_STYLE_PROVIDER(np_css_provider),
		GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

void settings_apply(const struct app_settings *s,
		    struct monet_palette *out_pal)
{
	bool dark = s->mode == THEME_DARK;
	struct monet_palette pal;
	GString *css = g_string_new(NULL);
	double scrim_a;

	monet_compute_palette(s->colors[0], dark, &pal);
	if (out_pal)
		*out_pal = pal;
	if (!main_css_provider) {
		g_string_free(css, TRUE);
		return;
	}

	scrim_a = 0.58 - (1.0 - s->panel_alpha) * 0.40;
	if (scrim_a < 0.24)
		scrim_a = 0.24;
	if (scrim_a > 0.68)
		scrim_a = 0.68;

	append_rgba(css, "m3_pri", pal.primary, 1.0);
	append_rgba(css, "m3_on_pri", pal.on_primary, 1.0);
	append_rgba(css, "m3_pri_con", pal.primary_container, 1.0);
	append_rgba(css, "m3_on_pri_con", pal.on_primary_container, 1.0);
	append_rgba(css, "m3_sec_con", pal.secondary_container, 1.0);
	append_rgba(css, "m3_on_sec_con", pal.on_secondary_container, 1.0);
	append_rgba(css, "m3_error", pal.error, 1.0);
	append_rgba(css, "m3_on_error", pal.on_error, 1.0);
	append_rgba(css, "m3_surface", pal.surface, 1.0);
	append_rgba(css, "m3_surface_low", pal.surface_low, 1.0);
	append_rgba(css, "m3_surface_con", pal.surface_container, 1.0);
	append_rgba(css, "m3_surface_high", pal.surface_high, 1.0);
	append_rgba(css, "m3_on_surface", pal.on_surface, 1.0);
	append_rgba(css, "m3_on_surface_var", pal.on_surface_variant, 1.0);
	append_rgba(css, "m3_outline_var", pal.outline_variant, 0.52);
	append_rgba(css, "m3_header_bg", pal.surface_container,
		    s->panel_alpha * 0.78);
	append_rgba(css, "m3_chip_bg", pal.surface_highest, 0.66);
	append_rgba(css, "m3_card_bg", pal.surface_container, 0.78);
	append_rgba(css, "m3_scrim", pal.surface, scrim_a);
	g_string_append(css, dark
		? "@define-color m3_txt_shadow rgba(0,0,0,0.62);\n"
		: "@define-color m3_txt_shadow rgba(255,255,255,0.74);\n");

	g_string_append(css, main_css_rules_a);
	g_string_append(css, main_css_rules_b);
	gtk_css_provider_load_from_string(main_css_provider, css->str);

#if GTK_CHECK_VERSION(4, 20, 0)
	g_object_set(gtk_settings_get_default(),
		     "gtk-interface-color-scheme",
		     dark ? GTK_INTERFACE_COLOR_SCHEME_DARK
			  : GTK_INTERFACE_COLOR_SCHEME_LIGHT,
		     NULL);
#else
	g_object_set(gtk_settings_get_default(),
		     "gtk-application-prefer-dark-theme", dark, NULL);
#endif
	g_string_free(css, TRUE);
}

void settings_apply_now_playing(const struct app_settings *s,
				const int *cover_seed_rgb,
				struct monet_palette *out_np_pal)
{
	bool dark = s->mode == THEME_DARK;
	const int *seed = (s->cover_dynamic_color && cover_seed_rgb)
			  ? cover_seed_rgb : s->colors[0];
	struct monet_palette pal;
	GString *css = g_string_new(NULL);

	monet_compute_palette(seed, dark, &pal);
	if (out_np_pal)
		*out_np_pal = pal;
	if (!np_css_provider) {
		g_string_free(css, TRUE);
		return;
	}

	append_rgba(css, "np_pri", pal.primary, 1.0);
	append_rgba(css, "np_on_pri", pal.on_primary, 1.0);
	append_rgba(css, "np_sec_con", pal.secondary_container, 1.0);
	append_rgba(css, "np_on_sec_con", pal.on_secondary_container, 1.0);
	append_rgba(css, "np_surface", pal.surface, 1.0);
	append_rgba(css, "np_surface_con", pal.surface_container, 1.0);
	append_rgba(css, "np_on_surface", pal.on_surface, 1.0);
	append_rgba(css, "np_on_surface_var", pal.on_surface_variant, 1.0);
	append_rgba(css, "np_outline_var", pal.outline_variant, 0.55);

	g_string_append(css, np_css_rules);
	gtk_css_provider_load_from_string(np_css_provider, css->str);
	g_string_free(css, TRUE);
}
