/* SPDX-License-Identifier: GPL-3.0-only */
#define COBJMACROS
#define CINTERFACE

#include <wincodec.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_covers.h"
#include "win_settings.h"

#define HUE_BINS	12	/* 每 30 度一个色相区间 */
#define SAMPLE_SIZE	64
#define MIN_SAT		0.25
#define MIN_VAL		0.20

static const int default_colors[3][3] = {
	{ 251, 114, 153 },	/* 粉 */
	{ 95, 201, 160 },	/* 绿 */
	{ 255, 209, 102 },	/* 黄 */
};

void win_eq_preset_gains(int preset, int out_bands[5])
{
	static const int presets[6][5] = {
		{ 0, 0, 0, 0, 0 },	/* 0: 原声 */
		{ -1, 2, 4, 2, -1 },	/* 1: 流行 */
		{ -2, 0, 4, 3, 1 },	/* 2: 清晰人声 */
		{ 6, 4, 0, 1, 2 },	/* 3: 重低音 */
		{ 3, 1, 2, 4, 5 },	/* 4: ACG 动漫 */
		{ -3, -1, 1, 0, -2 },	/* 5: 深夜轻听 */
	};
	int idx = (preset >= 0 && preset < 6) ? preset : 0;

	memcpy(out_bands, presets[idx], sizeof(presets[0]));
}

static void set_default_colors(struct win_settings *s)
{
	memcpy(s->colors, default_colors, sizeof(default_colors));
}

static bool settings_path(wchar_t *out, size_t cap)
{
	wchar_t dir[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(dir, WIN_PATH_CAP))
		return false;
	n = win_swprintf(out, cap, L"%ls\\settings.ini", dir);
	return n > 0 && (size_t)n < cap;
}

/* 解析 GLib GKeyFile 转义字符串（如 "\\" -> "\"） */
static void unescape_keyfile_value(const char *src, char *dst, size_t cap)
{
	size_t o = 0;
	size_t i;

	for (i = 0; src[i] && o + 1 < cap; ++i) {
		if (src[i] == '\\' && src[i + 1]) {
			char nxt = src[++i];

			switch (nxt) {
			case '\\':
				dst[o++] = '\\';
				break;
			case 's':
				dst[o++] = ' ';
				break;
			case 'n':
				dst[o++] = '\n';
				break;
			case 't':
				dst[o++] = '\t';
				break;
			case 'r':
				dst[o++] = '\r';
				break;
			default:
				dst[o++] = nxt;
				break;
			}
		} else {
			dst[o++] = src[i];
		}
	}
	dst[o] = '\0';
}

static void write_escaped_keyfile(FILE *fp, const char *s)
{
	for (; *s; ++s) {
		if (*s == '\\')
			fputs("\\\\", fp);
		else if (*s == '\n')
			fputs("\\n", fp);
		else if (*s == '\r')
			fputs("\\r", fp);
		else
			fputc(*s, fp);
	}
}

static char *trim_inplace(char *s)
{
	size_t len;

	while (*s && isspace((unsigned char)*s))
		++s;
	len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1]))
		s[--len] = '\0';
	return s;
}

/* 禁止 UNC 网络路径（\\host\share 或 //host/share），防止 SMB NTLM 凭证泄露 */
static bool is_safe_local_wp_path(const wchar_t *p)
{
	if (!p || !*p)
		return false;
	if ((p[0] == L'\\' && p[1] == L'\\') ||
	    (p[0] == L'/' && p[1] == L'/'))
		return false;
	return true;
}

static void apply_ini_kv(struct win_settings *s, const char *sec,
			 const char *k, const char *v)
{
	if (strcmp(sec, "ui") == 0) {
		if (strcmp(k, "mode") == 0) {
			s->mode = strcmp(v, "dark") == 0 ? WIN_THEME_DARK
							 : WIN_THEME_LIGHT;
		} else if (strcmp(k, "wallpaper") == 0) {
			char unesc[WIN_PATH_CAP * 3];
			wchar_t *wp;

			unescape_keyfile_value(v, unesc, sizeof(unesc));
			wp = win_utf8_to_wide(unesc);
			if (wp && is_safe_local_wp_path(wp) &&
			    win_is_regular_file(wp)) {
				win_swprintf(s->wallpaper, WIN_PATH_CAP,
					   L"%ls", wp);
				s->wallpaper[WIN_PATH_CAP - 1] = L'\0';
			}
			free(wp);
		} else if (strcmp(k, "panel_alpha") == 0) {
			s->panel_alpha = strtod(v, NULL);
			if (s->panel_alpha < 0.3)
				s->panel_alpha = 0.3;
			if (s->panel_alpha > 1.0)
				s->panel_alpha = 1.0;
		} else if (strcmp(k, "now_playing_blur_bg") == 0) {
			s->now_playing_blur_bg = strcmp(v, "true") == 0 ||
						 strcmp(v, "1") == 0;
		} else if (strcmp(k, "cover_dynamic_color") == 0) {
			s->cover_dynamic_color = strcmp(v, "true") == 0 ||
						 strcmp(v, "1") == 0;
		} else if (strcmp(k, "cover_vinyl_spin") == 0) {
			s->cover_vinyl_spin = strcmp(v, "true") == 0 ||
					      strcmp(v, "1") == 0;
		} else if (strcmp(k, "wavy_ring_enabled") == 0) {
			s->wavy_ring_enabled = strcmp(v, "true") == 0 ||
					       strcmp(v, "1") == 0;
		} else if (strcmp(k, "minimize_to_tray") == 0) {
			s->minimize_to_tray = strcmp(v, "true") == 0 ||
					      strcmp(v, "1") == 0;
		} else if (strcmp(k, "global_hotkeys") == 0) {
			s->global_hotkeys = strcmp(v, "true") == 0 ||
					    strcmp(v, "1") == 0;
		} else if (strcmp(k, "always_on_top") == 0) {
			s->always_on_top = strcmp(v, "true") == 0 ||
					   strcmp(v, "1") == 0;
		} else if (strcmp(k, "desktop_lyrics") == 0) {
			s->desktop_lyrics = strcmp(v, "true") == 0 ||
					    strcmp(v, "1") == 0;
		} else if (strcmp(k, "desktop_lyrics_locked") == 0) {
			s->desktop_lyrics_locked = strcmp(v, "true") == 0 ||
						   strcmp(v, "1") == 0;
		} else if (strcmp(k, "audio_reactive") == 0) {
			s->audio_reactive = strcmp(v, "true") == 0 ||
					    strcmp(v, "1") == 0;
		}
		return;
	}
	if (strcmp(sec, "player") == 0) {
		if (strcmp(k, "play_mode") == 0) {
			s->play_mode = atoi(v);
			if (s->play_mode < 0 || s->play_mode > 3)
				s->play_mode = 0;
		} else if (strcmp(k, "autoplay_import") == 0) {
			s->autoplay_import = strcmp(v, "true") == 0 ||
					     strcmp(v, "1") == 0;
		} else if (strcmp(k, "playback_speed") == 0) {
			s->playback_speed = strtod(v, NULL);
			if (s->playback_speed < 0.5)
				s->playback_speed = 0.5;
			if (s->playback_speed > 2.0)
				s->playback_speed = 2.0;
		} else if (strcmp(k, "keep_screen_on") == 0) {
			s->keep_screen_on = strcmp(v, "true") == 0 ||
					    strcmp(v, "1") == 0;
		} else if (strcmp(k, "optimize_audio") == 0) {
			s->optimize_audio = strcmp(v, "true") == 0 ||
					    strcmp(v, "1") == 0;
		} else if (strcmp(k, "audio_bitrate_kbps") == 0) {
			int br = atoi(v);

			if (br == 128 || br == 192 || br == 256)
				s->audio_bitrate_kbps = br;
		} else if (strcmp(k, "volume") == 0) {
			s->volume = strtod(v, NULL);
			if (s->volume < 0.0)
				s->volume = 0.0;
			if (s->volume > 1.0)
				s->volume = 1.0;
		} else if (strcmp(k, "muted") == 0) {
			s->muted = strcmp(v, "true") == 0 ||
				   strcmp(v, "1") == 0;
		} else if (strcmp(k, "remember_playback") == 0) {
			s->remember_playback = strcmp(v, "true") == 0 ||
					       strcmp(v, "1") == 0;
		} else if (strcmp(k, "replay_gain") == 0) {
			s->replay_gain = strcmp(v, "true") == 0 ||
					 strcmp(v, "1") == 0;
		} else if (strcmp(k, "crossfade_ms") == 0) {
			int cf = atoi(v);

			if (cf < 0)
				cf = 0;
			if (cf > 3000)
				cf = 3000;
			s->crossfade_ms = cf;
		} else if (strcmp(k, "eq_enabled") == 0) {
			s->eq_enabled = strcmp(v, "true") == 0 ||
					strcmp(v, "1") == 0;
		} else if (strcmp(k, "eq_preset") == 0) {
			int pr = atoi(v);

			if (pr >= 0 && pr <= 6)
				s->eq_preset = pr;
		} else if (strcmp(k, "eq_bands") == 0) {
			int b[5] = { 0, 0, 0, 0, 0 };

			if (sscanf(v, "%d,%d,%d,%d,%d", &b[0], &b[1], &b[2],
				   &b[3], &b[4]) == 5) {
				int j;

				for (j = 0; j < 5; ++j) {
					if (b[j] < -12)
						b[j] = -12;
					if (b[j] > 12)
						b[j] = 12;
					s->eq_bands[j] = b[j];
				}
			}
		} else if (strcmp(k, "last_track") == 0) {
			char unesc[WIN_PATH_CAP * 3];
			wchar_t *wt;

			unescape_keyfile_value(v, unesc, sizeof(unesc));
			wt = win_utf8_to_wide(unesc);
			if (wt) {
				win_swprintf(s->last_track, WIN_PATH_CAP,
					   L"%ls", wt);
				s->last_track[WIN_PATH_CAP - 1] = L'\0';
				free(wt);
			}
		} else if (strcmp(k, "last_position_sec") == 0) {
			s->last_position_sec = strtod(v, NULL);
			if (s->last_position_sec < 0.0)
				s->last_position_sec = 0.0;
		}
		return;
	}
	if (strcmp(sec, "palette") == 0 && strncmp(k, "color", 5) == 0 &&
	    k[5] >= '1' && k[5] <= '3' && k[6] == '\0') {
		int idx = k[5] - '1';
		unsigned int ur = 0;
		unsigned int ug = 0;
		unsigned int ub = 0;

		if (sscanf(v, "#%2x%2x%2x", &ur, &ug, &ub) == 3) {
			s->colors[idx][0] = (int)ur;
			s->colors[idx][1] = (int)ug;
			s->colors[idx][2] = (int)ub;
		}
	}
}

void win_settings_load(struct win_settings *s)
{
	wchar_t path[WIN_PATH_CAP];
	char line[4096];
	char section[64] = "";
	FILE *fp;

	memset(s, 0, sizeof(*s));
	s->panel_alpha = 0.88;
	s->play_mode = 0;
	s->playback_speed = 1.0;
	s->keep_screen_on = false;
	s->optimize_audio = true;
	s->audio_bitrate_kbps = 128;
	s->volume = 1.0;
	s->muted = false;
	s->now_playing_blur_bg = true;
	s->cover_dynamic_color = true;
	s->cover_vinyl_spin = true;
	s->wavy_ring_enabled = true;
	s->minimize_to_tray = false;
	s->global_hotkeys = false;
	s->remember_playback = true;
	s->always_on_top = false;
	s->replay_gain = true;
	s->audio_reactive = true;
	s->crossfade_ms = 600;
	s->desktop_lyrics = false;
	s->desktop_lyrics_locked = false;
	set_default_colors(s);

	if (!settings_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;

	while (fgets(line, sizeof(line), fp)) {
		char *p = trim_inplace(line);
		char *eq;

		if (!*p || *p == '#' || *p == ';')
			continue;
		if (*p == '[') {
			char *end = strchr(p, ']');

			if (end) {
				*end = '\0';
				snprintf(section, sizeof(section), "%s", p + 1);
			}
			continue;
		}
		eq = strchr(p, '=');
		if (!eq)
			continue;
		*eq = '\0';
		apply_ini_kv(s, section, trim_inplace(p), trim_inplace(eq + 1));
	}
	fclose(fp);
}

void win_settings_save(const struct win_settings *s)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	double speed;
	FILE *fp;
	int i;

	if (!settings_path(path, WIN_PATH_CAP))
		return;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return;

	speed = s->playback_speed;
	if (speed < 0.5)
		speed = 0.5;
	if (speed > 2.0)
		speed = 2.0;

	fprintf(fp, "[ui]\nmode=%s\n",
		s->mode == WIN_THEME_DARK ? "dark" : "light");
	if (s->wallpaper[0]) {
		char *u8 = win_wide_to_utf8(s->wallpaper);

		if (u8) {
			fputs("wallpaper=", fp);
			write_escaped_keyfile(fp, u8);
			fputc('\n', fp);
			free(u8);
		}
	}
	fprintf(fp, "panel_alpha=%.6f\n"
		"now_playing_blur_bg=%s\n"
		"cover_dynamic_color=%s\n"
		"cover_vinyl_spin=%s\n"
		"wavy_ring_enabled=%s\n"
		"minimize_to_tray=%s\n"
		"global_hotkeys=%s\n"
		"always_on_top=%s\n"
		"desktop_lyrics=%s\n"
		"desktop_lyrics_locked=%s\n"
		"audio_reactive=%s\n\n",
		s->panel_alpha,
		s->now_playing_blur_bg ? "true" : "false",
		s->cover_dynamic_color ? "true" : "false",
		s->cover_vinyl_spin ? "true" : "false",
		s->wavy_ring_enabled ? "true" : "false",
		s->minimize_to_tray ? "true" : "false",
		s->global_hotkeys ? "true" : "false",
		s->always_on_top ? "true" : "false",
		s->desktop_lyrics ? "true" : "false",
		s->desktop_lyrics_locked ? "true" : "false",
		s->audio_reactive ? "true" : "false");
	fprintf(fp, "[player]\nplay_mode=%d\nautoplay_import=%s\n"
		"playback_speed=%.2f\nkeep_screen_on=%s\noptimize_audio=%s\n"
		"audio_bitrate_kbps=%d\nvolume=%.3f\nmuted=%s\n"
		"remember_playback=%s\nreplay_gain=%s\ncrossfade_ms=%d\n"
		"eq_enabled=%s\neq_preset=%d\neq_bands=%d,%d,%d,%d,%d\n"
		"last_position_sec=%.2f\n",
		s->play_mode, s->autoplay_import ? "true" : "false",
		speed, s->keep_screen_on ? "true" : "false",
		s->optimize_audio ? "true" : "false",
		(s->audio_bitrate_kbps == 192 || s->audio_bitrate_kbps == 256)
			? s->audio_bitrate_kbps : 128,
		s->volume < 0.0 ? 0.0 : (s->volume > 1.0 ? 1.0 : s->volume),
		s->muted ? "true" : "false",
		s->remember_playback ? "true" : "false",
		s->replay_gain ? "true" : "false",
		s->crossfade_ms,
		s->eq_enabled ? "true" : "false",
		s->eq_preset,
		s->eq_bands[0], s->eq_bands[1], s->eq_bands[2],
		s->eq_bands[3], s->eq_bands[4],
		s->last_position_sec > 0.0 ? s->last_position_sec : 0.0);
	if (s->last_track[0]) {
		char *u8 = win_wide_to_utf8(s->last_track);

		if (u8) {
			fputs("last_track=", fp);
			write_escaped_keyfile(fp, u8);
			fputc('\n', fp);
			free(u8);
		}
	}
	fputc('\n', fp);
	fputs("[palette]\n", fp);
	for (i = 0; i < 3; ++i)
		fprintf(fp, "color%d=#%02x%02x%02x\n", i + 1,
			s->colors[i][0], s->colors[i][1], s->colors[i][2]);
	win_atomic_fclose_replace(fp, tmp, path);
}

/* ---------- 自定义曲目顺序持久化 ---------- */

static bool track_order_path(wchar_t *out, size_t cap)
{
	wchar_t dir[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(dir, WIN_PATH_CAP))
		return false;
	n = win_swprintf(out, cap, L"%ls\\track_order.txt", dir);
	return n > 0 && (size_t)n < cap;
}

void win_track_order_load(wchar_t ***out_names, int *out_count)
{
	wchar_t path[WIN_PATH_CAP];
	char line[WIN_PATH_CAP * 4];
	wchar_t **arr = NULL;
	int count = 0;
	int cap = 0;
	FILE *fp;

	if (!out_names || !out_count)
		return;
	*out_names = NULL;
	*out_count = 0;
	if (!track_order_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *p = trim_inplace(line);
		wchar_t *w;

		if (!*p)
			continue;
		w = win_utf8_to_wide(p);
		if (!w)
			continue;
		if (count >= cap) {
			int ncap = cap ? cap * 2 : 64;
			wchar_t **na = realloc(arr, (size_t)ncap * sizeof(*na));

			if (!na) {
				free(w);
				break;
			}
			arr = na;
			cap = ncap;
		}
		arr[count++] = w;
	}
	fclose(fp);
	*out_names = arr;
	*out_count = count;
}

void win_track_order_save(const wchar_t *const *names, int count)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!track_order_path(path, WIN_PATH_CAP))
		return;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return;
	for (i = 0; i < count; ++i) {
		char *u8;

		if (!names || !names[i] || !*names[i])
			continue;
		u8 = win_wide_to_utf8(names[i]);
		if (u8) {
			fprintf(fp, "%s\n", u8);
			free(u8);
		}
	}
	win_atomic_fclose_replace(fp, tmp, path);
}

void win_track_order_free(wchar_t **names, int count)
{
	int i;

	if (!names)
		return;
	for (i = 0; i < count; ++i)
		free(names[i]);
	free(names);
}

/* ---------- HSV 与色相分箱 ---------- */

static void rgb_to_hsv(double r, double g, double b, double *h, double *s,
		       double *v)
{
	double mx = r > g ? r : g;
	double mn = r < g ? r : g;
	double d;

	mx = mx > b ? mx : b;
	mn = mn < b ? mn : b;
	d = mx - mn;
	*v = mx;
	*s = mx > 0.0 ? d / mx : 0.0;
	if (d <= 0.0) {
		*h = 0.0;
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

static void hsv_to_rgb(double h, double s, double v, int out[3])
{
	double sector = h / 60.0;
	int i = (int)sector;
	double f = sector - i;
	double p = v * (1.0 - s);
	double q = v * (1.0 - s * f);
	double t = v * (1.0 - s * (1.0 - f));
	double r, g, b;

	if (i < 0)
		i = 0;
	if (i > 5)
		i = 5;
	switch (i) {
	case 0:
		r = v; g = t; b = p;
		break;
	case 1:
		r = q; g = v; b = p;
		break;
	case 2:
		r = p; g = v; b = t;
		break;
	case 3:
		r = p; g = q; b = v;
		break;
	case 4:
		r = t; g = p; b = v;
		break;
	default:
		r = v; g = p; b = q;
		break;
	}
	out[0] = (int)(r * 255.0 + 0.5);
	out[1] = (int)(g * 255.0 + 0.5);
	out[2] = (int)(b * 255.0 + 0.5);
}

static int hue_bin(double h)
{
	int bin = (int)(h / 30.0);

	return bin >= HUE_BINS ? HUE_BINS - 1 : bin;
}

static int bin_distance(int a, int b)
{
	int d = a > b ? a - b : b - a;

	return d > HUE_BINS / 2 ? HUE_BINS - d : d;
}

static bool far_enough(int bin, const int *chosen, int n)
{
	int i;

	for (i = 0; i < n; ++i) {
		if (bin_distance(bin, chosen[i]) < 2)
			return false;
	}
	return true;
}

static bool pick_palette(const double acc[HUE_BINS][4], int out[3][3])
{
	int order[HUE_BINS];
	int chosen[3];
	double hue[3], sat[3], val[3];
	double total = 0.0;
	int n = 0;
	int i, j;

	for (i = 0; i < HUE_BINS; ++i) {
		order[i] = i;
		total += acc[i][3];
	}
	if (total <= 0.0)
		return false;

	for (i = 0; i < HUE_BINS; ++i) {
		for (j = i + 1; j < HUE_BINS; ++j) {
			if (acc[order[j]][3] > acc[order[i]][3]) {
				int tmp = order[i];

				order[i] = order[j];
				order[j] = tmp;
			}
		}
	}

	for (i = 0; i < HUE_BINS && n < 3; ++i) {
		int b = order[i];
		double w = acc[b][3];

		if (w < total * 0.03)
			break;
		if (n > 0 && !far_enough(b, chosen, n))
			continue;
		chosen[n] = b;
		rgb_to_hsv(acc[b][0] / w, acc[b][1] / w, acc[b][2] / w,
			   &hue[n], &sat[n], &val[n]);
		++n;
	}
	if (n == 0)
		return false;

	for (i = n; i < 3; ++i) {
		hue[i] = hue[0] + 120.0 * i;
		if (hue[i] >= 360.0)
			hue[i] -= 360.0;
		sat[i] = sat[0];
		val[i] = val[0];
	}

	for (i = 0; i < 3; ++i) {
		if (sat[i] < 0.55)
			sat[i] = 0.55;
		if (val[i] < 0.60)
			val[i] = 0.60;
		if (val[i] > 0.95)
			val[i] = 0.95;
		hsv_to_rgb(hue[i], sat[i], val[i], out[i]);
	}
	return true;
}

/* ---------- WIC 图片解码与缩略缩放 ---------- */

bool win_decode_wallpaper(const wchar_t *path, uint32_t max_dim,
			  struct win_image_buf *out)
{
	IWICImagingFactory *wic = NULL;
	IWICBitmapDecoder *dec = NULL;
	IWICBitmapFrameDecode *frame = NULL;
	IWICBitmapScaler *scaler = NULL;
	IWICFormatConverter *conv = NULL;
	IWICBitmapSource *src = NULL;
	UINT w = 0;
	UINT h = 0;
	uint8_t *buf = NULL;
	size_t bytes;
	HRESULT hr;
	bool ok = false;

	if (!path || !*path || !out)
		return false;
	memset(out, 0, sizeof(*out));

	hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL,
			      CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
			      (void **)&wic);
	if (FAILED(hr) || !wic)
		return false;

	hr = IWICImagingFactory_CreateDecoderFromFilename(
		wic, path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
		&dec);
	if (FAILED(hr) || !dec) {
		/* 打开图片失败：释放 WIC 工厂 */
		goto out_wic;
	}

	hr = IWICBitmapDecoder_GetFrame(dec, 0, &frame);
	if (FAILED(hr) || !frame) {
		/* 取帧失败：释放解码器 */
		goto out_dec;
	}

	hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
	if (FAILED(hr) || w == 0 || h == 0 || w > 16384 || h > 16384) {
		/* 尺寸非法或过大：防御图片解压炸弹 OOM */
		goto out_frame;
	}

	src = (IWICBitmapSource *)frame;
	if (max_dim > 0 && (w > max_dim || h > max_dim)) {
		UINT nw = w;
		UINT nh = h;

		if (w >= h) {
			nw = max_dim;
			nh = (UINT)((uint64_t)h * max_dim / w);
		} else {
			nh = max_dim;
			nw = (UINT)((uint64_t)w * max_dim / h);
		}
		if (nw == 0)
			nw = 1;
		if (nh == 0)
			nh = 1;
		hr = IWICImagingFactory_CreateBitmapScaler(wic, &scaler);
		if (FAILED(hr) || !scaler) {
			/* 创建缩放器失败 */
			goto out_frame;
		}
		hr = IWICBitmapScaler_Initialize(
			scaler, src, nw, nh, WICBitmapInterpolationModeFant);
		if (FAILED(hr)) {
			/* 缩放初始化失败 */
			goto out_scaler;
		}
		src = (IWICBitmapSource *)scaler;
		w = nw;
		h = nh;
	}

	hr = IWICImagingFactory_CreateFormatConverter(wic, &conv);
	if (FAILED(hr) || !conv) {
		/* 创建像素格式转换器失败 */
		goto out_scaler;
	}
	hr = IWICFormatConverter_Initialize(
		conv, src, &GUID_WICPixelFormat32bppPBGRA,
		WICBitmapDitherTypeNone, NULL, 0.0,
		WICBitmapPaletteTypeCustom);
	if (FAILED(hr)) {
		/* 格式转换初始化失败 */
		goto out_conv;
	}

	if ((uint64_t)w * (uint64_t)h > (uint64_t)64 * 1024 * 1024) {
		/* 防御异常超大尺寸溢出 */
		goto out_conv;
	}
	bytes = (size_t)w * (size_t)h * 4;
	buf = malloc(bytes);
	if (!buf) {
		/* 像素内存分配失败 */
		goto out_conv;
	}

	hr = IWICFormatConverter_CopyPixels(conv, NULL, w * 4, (UINT)bytes,
					    buf);
	if (FAILED(hr)) {
		free(buf);
		/* 读取像素失败 */
		goto out_conv;
	}

	out->pixels = buf;
	out->width = w;
	out->height = h;
	out->stride = w * 4;
	ok = true;

out_conv:
	/* 释放格式转换器 */
	if (conv)
		IWICFormatConverter_Release(conv);
out_scaler:
	/* 释放缩放器 */
	if (scaler)
		IWICBitmapScaler_Release(scaler);
out_frame:
	/* 释放图像帧 */
	IWICBitmapFrameDecode_Release(frame);
out_dec:
	/* 释放解码器 */
	IWICBitmapDecoder_Release(dec);
out_wic:
	/* 释放 WIC 工厂并返回结果 */
	IWICImagingFactory_Release(wic);
	return ok;
}

void win_image_free(struct win_image_buf *img)
{
	if (!img)
		return;
	free(img->pixels);
	memset(img, 0, sizeof(*img));
}

bool win_palette_from_image(const wchar_t *path, int out[3][3])
{
	struct win_image_buf img;
	double acc[HUE_BINS][4];
	uint32_t x, y;
	bool ok;

	if (!win_decode_wallpaper(path, SAMPLE_SIZE, &img))
		return false;
	memset(acc, 0, sizeof(acc));

	for (y = 0; y < img.height; ++y) {
		const uint8_t *row = img.pixels + y * img.stride;

		for (x = 0; x < img.width; ++x) {
			/* PBGRA 顺序：B, G, R, A */
			const uint8_t *p = row + x * 4;
			double r = p[2] / 255.0;
			double g = p[1] / 255.0;
			double b = p[0] / 255.0;
			double hue, sat, val, wgt;
			int k;

			rgb_to_hsv(r, g, b, &hue, &sat, &val);
			if (sat < MIN_SAT || val < MIN_VAL)
				continue;
			wgt = sat * val;
			k = hue_bin(hue);
			acc[k][0] += r * wgt;
			acc[k][1] += g * wgt;
			acc[k][2] += b * wgt;
			acc[k][3] += wgt;
		}
	}
	win_image_free(&img);
	ok = pick_palette((const double (*)[4])acc, out);
	return ok;
}

void win_settings_set_wallpaper(struct win_settings *s, const wchar_t *path)
{
	int colors[3][3];

	if (!path || !is_safe_local_wp_path(path)) {
		s->wallpaper[0] = L'\0';
		set_default_colors(s);
		return;
	}
	win_swprintf(s->wallpaper, WIN_PATH_CAP, L"%ls", path);
	s->wallpaper[WIN_PATH_CAP - 1] = L'\0';
	if (win_palette_from_image(s->wallpaper, colors))
		memcpy(s->colors, colors, sizeof(colors));
	else
		set_default_colors(s);
}

bool win_settings_set_wallpaper_cropped(struct win_settings *s,
					const wchar_t *src_path,
					float cx, float cy, float cw, float ch)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t dst[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];

	if (!s || !src_path || !is_safe_local_wp_path(src_path))
		return false;
	if (!win_config_dir(dir, WIN_PATH_CAP))
		return false;
	win_swprintf(dst, WIN_PATH_CAP, L"%ls\\wallpaper_custom.jpg", dir);
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls\\wallpaper_custom.tmp", dir);
	if (!win_covers_save_cropped_image(src_path, tmp, cx, cy, cw, ch, 2560)) {
		DeleteFileW(tmp);
		return false;
	}
	if (!MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING)) {
		DeleteFileW(tmp);
		return false;
	}
	win_settings_set_wallpaper(s, dst);
	return true;
}

void win_settings_clear_wallpaper(struct win_settings *s)
{
	s->wallpaper[0] = L'\0';
}
