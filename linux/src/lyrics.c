/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 轻量灵活同步歌词引擎（免本地模型，纯音乐友好）：
 * - 标准 .lrc 解析（支持多时间戳与 UTF-8 BOM）
 * - 持久化曲目来源链接（sources.tsv），支持 B 站 CC / YouTube 视频字幕抓取
 * - 兼容 1.3.0 旧版导入曲目：无来源记录时自动检索 B 站字幕 + 网易云音乐 + LRCLIB
 * - 多行 SRT/VTT 字幕与 B 站 JSON 字幕转换为标准 .lrc
 */
#include <ctype.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "lyrics.h"

#define MAX_LYRICS_FILE_BYTES	(4U * 1024U * 1024U)
#define LYRICS_UA		"Mozilla/5.0 (X11; Linux x86_64) " \
				"AppleWebKit/537.36 (KHTML, like Gecko) " \
				"Chrome/131.0.0.0 Safari/537.36"

static GMutex src_lock;

static char *sources_file_path(void)
{
	char *dir = config_dir();
	char *p = g_build_filename(dir, "sources.tsv", NULL);

	g_free(dir);
	return p;
}

static char *managed_lrc_path(const char *track_fname)
{
	char *dir;
	char *base;
	char *stem;
	char *dot;
	char *clean;
	char *fname;
	char *path;

	if (!track_fname || !*track_fname)
		return NULL;
	base = g_path_get_basename(track_fname);
	stem = g_strdup(base);
	g_free(base);
	dot = strrchr(stem, '.');
	if (dot && dot > stem)
		*dot = '\0';
	clean = sanitize_filename(stem);
	g_free(stem);
	if (!is_safe_basename(clean)) {
		g_free(clean);
		return NULL;
	}
	dir = lyrics_dir();
	fname = g_strdup_printf("%s.lrc", clean);
	path = g_build_filename(dir, fname, NULL);
	g_free(fname);
	g_free(dir);
	g_free(clean);
	return path;
}

/* ---------- 曲目来源链接持久化（sources.tsv） ---------- */

static GHashTable *load_sources_locked(void)
{
	GHashTable *map = g_hash_table_new_full(g_str_hash, g_str_equal,
						g_free, g_free);
	char *p = sources_file_path();
	char *content = NULL;

	if (read_file_bounded(p, MAX_LYRICS_FILE_BYTES, &content, NULL) &&
	    content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		guint i;

		for (i = 0; lines[i]; ++i) {
			gchar **cols;

			if (!lines[i][0] || lines[i][0] == '#')
				continue;
			cols = g_strsplit(lines[i], "\t", 2);
			if (g_strv_length(cols) == 2 && cols[0][0] &&
			    cols[1][0]) {
				g_hash_table_replace(
					map, g_strdup(cols[0]),
					g_strdup(g_strstrip(cols[1])));
			}
			g_strfreev(cols);
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
	return map;
}

static bool save_sources_locked(GHashTable *map)
{
	GString *buf = g_string_new("# lumigtk-sources v1\n");
	GHashTableIter it;
	gpointer k, v;
	char *p = sources_file_path();
	bool ok;

	g_hash_table_iter_init(&it, map);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		if (k && *(const char *)k && v && *(const char *)v)
			g_string_append_printf(buf, "%s\t%s\n",
					       (const char *)k,
					       (const char *)v);
	}
	ok = atomic_write_file(p, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(p);
	return ok;
}

bool lyrics_set_source(const char *track_fname, const char *source_url)
{
	GHashTable *map;
	bool ok;

	if (!track_fname || !*track_fname || !source_url || !*source_url)
		return false;
	if (g_ascii_strncasecmp(source_url, "https://", 8) != 0 &&
	    g_ascii_strncasecmp(source_url, "http://", 7) != 0)
		return false;
	g_mutex_lock(&src_lock);
	map = load_sources_locked();
	g_hash_table_replace(map, g_strdup(track_fname), g_strdup(source_url));
	ok = save_sources_locked(map);
	g_hash_table_unref(map);
	g_mutex_unlock(&src_lock);
	return ok;
}

char *lyrics_get_source(const char *track_fname)
{
	GHashTable *map;
	const char *val;
	char *res = NULL;

	if (!track_fname || !*track_fname)
		return NULL;
	g_mutex_lock(&src_lock);
	map = load_sources_locked();
	val = g_hash_table_lookup(map, track_fname);
	if (val && *val)
		res = g_strdup(val);
	g_hash_table_unref(map);
	g_mutex_unlock(&src_lock);
	return res;
}

static void sources_on_rename(const char *old_fname, const char *new_fname)
{
	GHashTable *map;
	const char *val;

	if (!old_fname || !new_fname || strcmp(old_fname, new_fname) == 0)
		return;
	g_mutex_lock(&src_lock);
	map = load_sources_locked();
	val = g_hash_table_lookup(map, old_fname);
	if (val) {
		char *cp = g_strdup(val);

		g_hash_table_remove(map, old_fname);
		g_hash_table_replace(map, g_strdup(new_fname), cp);
		save_sources_locked(map);
	}
	g_hash_table_unref(map);
	g_mutex_unlock(&src_lock);
}

static void sources_on_delete(const char *track_fname)
{
	GHashTable *map;

	if (!track_fname || !*track_fname)
		return;
	g_mutex_lock(&src_lock);
	map = load_sources_locked();
	if (g_hash_table_remove(map, track_fname))
		save_sources_locked(map);
	g_hash_table_unref(map);
	g_mutex_unlock(&src_lock);
}

/* ---------- LRC 解析与管理 ---------- */

void lyrics_free(struct lyrics_doc *doc)
{
	int i;

	if (!doc)
		return;
	for (i = 0; i < doc->count; ++i) {
		g_free(doc->lines[i].text);
		g_free(doc->lines[i].trans);
	}
	g_free(doc->lines);
	doc->lines = NULL;
	doc->count = 0;
	doc->cap = 0;
	doc->offset_ms = 0;
}

static bool parse_angle_tag(const char *s, int64_t *out_ms,
			    const char **out_end)
{
	int min = 0, sec = 0, frac = 0, fd = 0;
	const char *p = s;

	if (*p != '<')
		return false;
	++p;
	if (!isdigit((unsigned char)*p))
		return false;
	while (isdigit((unsigned char)*p)) {
		if (min > 99999)
			return false;
		min = min * 10 + (*p++ - '0');
	}
	if (*p != ':')
		return false;
	++p;
	if (!isdigit((unsigned char)*p))
		return false;
	while (isdigit((unsigned char)*p)) {
		if (sec > 999)
			return false;
		sec = sec * 10 + (*p++ - '0');
	}
	if (*p == '.' || *p == ':') {
		++p;
		while (isdigit((unsigned char)*p)) {
			if (fd < 3) {
				frac = frac * 10 + (*p - '0');
				++fd;
			}
			++p;
		}
	}
	if (*p != '>')
		return false;
	++p;
	if (fd == 1)
		frac *= 100;
	else if (fd == 2)
		frac *= 10;
	*out_ms = (int64_t)min * 60000LL + (int64_t)sec * 1000LL + frac;
	*out_end = p;
	return true;
}

static char *strip_elrc_tags(const char *raw, int *out_cnt, int64_t *w_ms,
			     int *w_pos)
{
	GString *clean = g_string_new(NULL);
	const char *p = raw;
	int cnt = 0;

	while (*p) {
		int64_t ms = 0;
		const char *next = NULL;

		if (*p == '<' && parse_angle_tag(p, &ms, &next)) {
			if (cnt < LYRIC_MAX_WORDS) {
				w_ms[cnt] = ms;
				w_pos[cnt] = (int)clean->len;
				++cnt;
			}
			p = next;
			continue;
		}
		g_string_append_c(clean, *p++);
	}
	*out_cnt = cnt;
	return g_string_free(clean, FALSE);
}

static void doc_push(struct lyrics_doc *doc, int64_t ms, const char *text)
{
	const char *sep;
	struct lyric_line *ln;

	if (!text || !*text)
		return;
	if (doc->count >= doc->cap) {
		int ncap = doc->cap ? doc->cap * 2 : 64;
		struct lyric_line *nl = g_realloc(
			doc->lines, (size_t)ncap * sizeof(*nl));

		doc->lines = nl;
		doc->cap = ncap;
	}
	ln = &doc->lines[doc->count];
	memset(ln, 0, sizeof(*ln));
	ln->time_ms = ms;
	sep = strstr(text, " // ");
	if (sep && sep > text && sep[4]) {
		char *main_raw = g_strndup(text, (gsize)(sep - text));

		ln->text = strip_elrc_tags(main_raw, &ln->word_count,
					   ln->word_ms, ln->word_pos);
		g_free(main_raw);
		ln->trans = g_strdup(sep + 4);
	} else {
		ln->text = strip_elrc_tags(text, &ln->word_count,
					   ln->word_ms, ln->word_pos);
		ln->trans = NULL;
	}
	++doc->count;
}

static int cmp_lines(const void *a, const void *b)
{
	const struct lyric_line *la = a;
	const struct lyric_line *lb = b;

	if (la->time_ms < lb->time_ms)
		return -1;
	if (la->time_ms > lb->time_ms)
		return 1;
	return 0;
}

static bool parse_lrc_tag(const char *s, int64_t *out_ms, const char **out_end)
{
	int min = 0, sec = 0, frac = 0, fd = 0;
	const char *p = s;

	if (*p != '[')
		return false;
	++p;
	if (!isdigit((unsigned char)*p))
		return false;
	while (isdigit((unsigned char)*p)) {
		if (min > 99999)
			return false;
		min = min * 10 + (*p++ - '0');
	}
	if (*p != ':')
		return false;
	++p;
	if (!isdigit((unsigned char)*p))
		return false;
	while (isdigit((unsigned char)*p)) {
		if (sec > 999)
			return false;
		sec = sec * 10 + (*p++ - '0');
	}
	if (*p == '.' || *p == ':') {
		++p;
		while (isdigit((unsigned char)*p)) {
			if (fd < 3) {
				frac = frac * 10 + (*p - '0');
				++fd;
			}
			++p;
		}
	}
	if (*p != ']')
		return false;
	++p;
	if (fd == 1)
		frac *= 100;
	else if (fd == 2)
		frac *= 10;
	*out_ms = (int64_t)min * 60000LL + (int64_t)sec * 1000LL + frac;
	*out_end = p;
	return true;
}

static bool parse_lrc_text(const char *content, struct lyrics_doc *out)
{
	const char *src = content;
	gchar **lines;
	int offset_ms = 0;
	guint i;
	int k;

	if (!src)
		return false;
	out->offset_ms = 0;
	if ((unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB &&
	    (unsigned char)src[2] == 0xBF)
		src += 3;
	lines = g_strsplit(src, "\n", -1);
	for (i = 0; lines[i]; ++i) {
		char *p = g_strstrip(lines[i]);
		int64_t tags[16];
		int ntags = 0;

		if (g_ascii_strncasecmp(p, "[offset:", 8) == 0) {
			long v = strtol(p + 8, NULL, 10);

			if (v < -60000)
				v = -60000;
			if (v > 60000)
				v = 60000;
			offset_ms = (int)v;
			continue;
		}
		while (*p == '[' && ntags < 16) {
			int64_t ms = 0;
			const char *next = NULL;

			if (!parse_lrc_tag(p, &ms, &next))
				break;
			tags[ntags++] = ms;
			p = (char *)next;
		}
		if (ntags == 0)
			continue;
		p = g_strstrip(p);
		if (!*p)
			continue;
		for (k = 0; k < ntags; ++k)
			doc_push(out, tags[k], p);
	}
	g_strfreev(lines);
	if (out->count < 2) {
		lyrics_free(out);
		return false;
	}
	out->offset_ms = offset_ms;
	for (k = 0; k < out->count; ++k) {
		int64_t adj = out->lines[k].time_ms - (int64_t)offset_ms;
		int w;

		out->lines[k].time_ms = adj < 0 ? 0 : adj;
		for (w = 0; w < out->lines[k].word_count; ++w) {
			int64_t wadj = out->lines[k].word_ms[w] -
				       (int64_t)offset_ms;

			out->lines[k].word_ms[w] = wadj < 0 ? 0 : wadj;
		}
	}
	/* 稳定插入排序保留同时间戳原文在前、译文在后的顺序 */
	for (k = 1; k < out->count; ++k) {
		struct lyric_line key = out->lines[k];
		int j = k - 1;

		while (j >= 0 && out->lines[j].time_ms > key.time_ms) {
			out->lines[j + 1] = out->lines[j];
			--j;
		}
		out->lines[j + 1] = key;
	}
	/* 合并同时间戳（<= 20ms）双语行 */
	{
		int dst = 0;

		for (k = 0; k < out->count; ++k) {
			if (dst > 0 && !out->lines[dst - 1].trans &&
			    !out->lines[k].trans &&
			    llabs(out->lines[k].time_ms -
				  out->lines[dst - 1].time_ms) <= 20 &&
			    strcmp(out->lines[k].text,
				   out->lines[dst - 1].text) != 0) {
				out->lines[dst - 1].trans = out->lines[k].text;
				out->lines[k].text = NULL;
				continue;
			}
			if (dst != k)
				out->lines[dst] = out->lines[k];
			++dst;
		}
		out->count = dst;
	}
	(void)cmp_lines;
	return out->count >= 1;
}

bool lyrics_shift_offset(const char *audio_path, const char *track_fname,
			 int delta_ms, int *out_offset_ms)
{
	char *dst = managed_lrc_path(track_fname);
	char *src = NULL;
	char *content = NULL;
	GString *out;
	gchar **lines;
	int cur_off = 0;
	int new_off;
	guint i;
	bool ok = false;

	if (!dst)
		return false;
	if (g_file_test(dst, G_FILE_TEST_IS_REGULAR)) {
		src = g_strdup(dst);
	} else if (audio_path && *audio_path) {
		const char *dot = strrchr(audio_path, '.');

		if (dot && dot > audio_path) {
			char *stem = g_strndup(audio_path,
					       (gsize)(dot - audio_path));

			src = g_strdup_printf("%s.lrc", stem);
			g_free(stem);
		}
	}
	if (!src || !read_file_bounded(src, MAX_LYRICS_FILE_BYTES,
				       &content, NULL))
		goto cleanup;

	lines = g_strsplit(content, "\n", -1);
	for (i = 0; lines[i]; ++i) {
		const char *p = lines[i];

		if (i == 0 && (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
			p += 3;
		if (g_ascii_strncasecmp(p, "[offset:", 8) == 0) {
			cur_off = (int)strtol(p + 8, NULL, 10);
			break;
		}
	}
	new_off = delta_ms == 0 ? 0 : (cur_off + delta_ms);
	if (new_off < -60000)
		new_off = -60000;
	if (new_off > 60000)
		new_off = 60000;

	out = g_string_new("");
	if (new_off != 0)
		g_string_append_printf(out, "[offset:%d]\n", new_off);
	for (i = 0; lines[i]; ++i) {
		const char *p = lines[i];

		if (i == 0 && (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
			p += 3;
		if (g_ascii_strncasecmp(p, "[offset:", 8) != 0) {
			g_string_append(out, p);
			g_string_append_c(out, '\n');
		}
	}
	g_strfreev(lines);
	ok = atomic_write_file(dst, out->str, out->len);
	g_string_free(out, TRUE);
	if (ok && out_offset_ms)
		*out_offset_ms = new_off;

cleanup:
	g_free(content);
	g_free(src);
	g_free(dst);
	return ok;
}

static bool parse_lrc_file(const char *path, struct lyrics_doc *out)
{
	char *content = NULL;
	bool ok;

	if (!path || !read_file_bounded(path, MAX_LYRICS_FILE_BYTES,
					&content, NULL))
		return false;
	ok = parse_lrc_text(content, out);
	g_free(content);
	return ok;
}

bool lyrics_load(const char *audio_path, const char *track_fname,
		 struct lyrics_doc *out)
{
	char *lrc;

	if (!out)
		return false;
	lyrics_free(out);

	lrc = managed_lrc_path(track_fname);
	if (lrc) {
		bool ok = g_file_test(lrc, G_FILE_TEST_IS_REGULAR) &&
			  parse_lrc_file(lrc, out);

		g_free(lrc);
		if (ok)
			return true;
	}
	if (audio_path && *audio_path) {
		char *cand = g_strdup(audio_path);
		char *dot = strrchr(cand, '.');

		if (dot) {
			char *side;

			*dot = '\0';
			side = g_strdup_printf("%s.lrc", cand);
			g_free(cand);
			if (g_file_test(side, G_FILE_TEST_IS_REGULAR) &&
			    parse_lrc_file(side, out)) {
				g_free(side);
				return true;
			}
			g_free(side);
		} else {
			g_free(cand);
		}
	}
	return false;
}

int lyrics_active_index(const struct lyrics_doc *doc, int64_t pos_ms)
{
	int lo = 0, hi, ans = -1;

	if (!doc || doc->count <= 0 || pos_ms < 0)
		return -1;
	hi = doc->count - 1;
	while (lo <= hi) {
		int mid = lo + (hi - lo) / 2;

		if (doc->lines[mid].time_ms <= pos_ms) {
			ans = mid;
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	return ans;
}

double lyrics_line_progress(const struct lyrics_doc *doc, int idx,
			    int64_t pos_ms)
{
	const struct lyric_line *ln;
	int64_t end_ms;

	if (!doc || idx < 0 || idx >= doc->count)
		return 0.0;
	ln = &doc->lines[idx];
	end_ms = (idx + 1 < doc->count) ? doc->lines[idx + 1].time_ms
					: (ln->time_ms + 4000LL);
	if (end_ms <= ln->time_ms + 100LL)
		end_ms = ln->time_ms + 3000LL;
	if (pos_ms <= ln->time_ms)
		return 0.0;
	if (pos_ms >= end_ms)
		return 1.0;

	if (ln->word_count > 0 && ln->text && ln->text[0]) {
		size_t tlen = strlen(ln->text);
		int k;

		if (tlen == 0)
			return 0.0;
		for (k = 0; k < ln->word_count; ++k) {
			int64_t t0 = ln->word_ms[k];
			int64_t t1 = (k + 1 < ln->word_count)
				     ? ln->word_ms[k + 1] : end_ms;
			int p0 = ln->word_pos[k];
			int p1 = (k + 1 < ln->word_count)
				 ? ln->word_pos[k + 1] : (int)tlen;

			if (pos_ms < t0)
				return (double)p0 / (double)tlen;
			if (pos_ms <= t1) {
				double frac = t1 > t0
					      ? (double)(pos_ms - t0) /
						(double)(t1 - t0)
					      : 1.0;
				double pos = (double)p0 +
					     (double)(p1 - p0) * frac;

				return pos / (double)tlen;
			}
		}
		return 1.0;
	}
	return (double)(pos_ms - ln->time_ms) / (double)(end_ms - ln->time_ms);
}

char *lyrics_read_raw(const char *audio_path, const char *track_fname)
{
	char *p = managed_lrc_path(track_fname);
	char *content = NULL;

	if (p && g_file_test(p, G_FILE_TEST_IS_REGULAR) &&
	    read_file_bounded(p, MAX_LYRICS_FILE_BYTES, &content, NULL)) {
		g_free(p);
		return content;
	}
	g_free(p);
	if (audio_path && *audio_path) {
		const char *dot = strrchr(audio_path, '.');

		if (dot && dot > audio_path) {
			char *stem = g_strndup(audio_path,
					       (gsize)(dot - audio_path));
			char *side = g_strdup_printf("%s.lrc", stem);

			g_free(stem);
			if (g_file_test(side, G_FILE_TEST_IS_REGULAR) &&
			    read_file_bounded(side, MAX_LYRICS_FILE_BYTES,
					      &content, NULL)) {
				g_free(side);
				return content;
			}
			g_free(side);
		}
	}
	return g_strdup("");
}

bool lyrics_save_raw(const char *track_fname, const char *raw_lrc)
{
	char *dst;
	size_t len;
	bool ok;

	if (!is_safe_basename(track_fname))
		return false;
	len = raw_lrc ? strlen(raw_lrc) : 0;
	if (len > MAX_LYRICS_FILE_BYTES)
		return false;
	dst = managed_lrc_path(track_fname);
	if (!dst)
		return false;
	ok = atomic_write_file(dst, raw_lrc ? raw_lrc : "", len);
	g_free(dst);
	return ok;
}

bool lyrics_import_lrc(const char *track_fname, const char *src_lrc_path)
{
	struct lyrics_doc check = { 0 };
	char *content = NULL;
	size_t len = 0;
	char *dst;
	bool ok;

	if (!src_lrc_path ||
	    !read_file_bounded(src_lrc_path, MAX_LYRICS_FILE_BYTES,
			       &content, &len))
		return false;
	if (!parse_lrc_text(content, &check)) {
		g_free(content);
		return false;
	}
	lyrics_free(&check);
	dst = managed_lrc_path(track_fname);
	ok = dst && atomic_write_file(dst, content, len);
	g_free(dst);
	g_free(content);
	return ok;
}

bool lyrics_clear(const char *track_fname)
{
	char *dst = managed_lrc_path(track_fname);
	bool ok = dst && g_unlink(dst) == 0;

	g_free(dst);
	return ok;
}

void lyrics_on_rename(const char *old_fname, const char *new_fname)
{
	char *old_p;
	char *new_p;

	sources_on_rename(old_fname, new_fname);
	old_p = managed_lrc_path(old_fname);
	new_p = managed_lrc_path(new_fname);
	if (old_p && new_p && strcmp(old_p, new_p) != 0 &&
	    g_file_test(old_p, G_FILE_TEST_IS_REGULAR))
		g_rename(old_p, new_p);
	g_free(old_p);
	g_free(new_p);
}

void lyrics_on_delete(const char *track_fname)
{
	sources_on_delete(track_fname);
	lyrics_clear(track_fname);
}

/* ---------- SRT / VTT 视频字幕转 LRC（完整保留多行字幕） ---------- */

static bool parse_frac_ms(const char *p, int *out_ms)
{
	int scale = 100;
	int ms = 0;
	int digits = 0;

	while (g_ascii_isdigit(*p)) {
		if (scale > 0) {
			ms += (*p - '0') * scale;
			scale /= 10;
		}
		++digits;
		++p;
	}
	if (digits == 0)
		return false;
	*out_ms = ms;
	return true;
}

static bool parse_srt_ts(const char *s, int64_t *out_ms)
{
	int a = 0, b = 0, c = 0, ms = 0;
	int consumed = 0;

	if ((sscanf(s, "%d:%d:%d,%n", &a, &b, &c, &consumed) == 3 &&
	     consumed > 0) ||
	    (sscanf(s, "%d:%d:%d.%n", &a, &b, &c, &consumed) == 3 &&
	     consumed > 0)) {
		if (a < 0 || b < 0 || c < 0 || a > 999 || b > 59 || c > 59 ||
		    !parse_frac_ms(s + consumed, &ms))
			return false;
		*out_ms = ((int64_t)a * 3600LL + b * 60LL + c) * 1000LL + ms;
		return true;
	}
	consumed = 0;
	if ((sscanf(s, "%d:%d.%n", &b, &c, &consumed) == 2 && consumed > 0) ||
	    (sscanf(s, "%d:%d,%n", &b, &c, &consumed) == 2 && consumed > 0)) {
		if (b < 0 || c < 0 || b > 999 || c > 59 ||
		    !parse_frac_ms(s + consumed, &ms))
			return false;
		*out_ms = ((int64_t)b * 60LL + c) * 1000LL + ms;
		return true;
	}
	return false;
}

static void strip_tags(const char *src, char *dst, size_t cap)
{
	size_t o = 0;
	bool in_a = false, in_b = false;

	while (*src && o + 1 < cap) {
		if (*src == '<')
			in_a = true;
		else if (*src == '>' && in_a)
			in_a = false;
		else if (*src == '{')
			in_b = true;
		else if (*src == '}' && in_b)
			in_b = false;
		else if (!in_a && !in_b)
			dst[o++] = (*src == '\r' || *src == '\n') ? ' ' : *src;
		++src;
	}
	dst[o] = '\0';
}

static void flush_cue(GString *out, int64_t cur_ms, GString *cue, int *written)
{
	if (cur_ms < 0 || cue->len == 0) {
		g_string_truncate(cue, 0);
		return;
	}
	g_strstrip(cue->str);
	cue->len = strlen(cue->str);
	if (cue->len > 0 && cue->len <= 220) {
		g_string_append_printf(out, "[%02d:%02d.%02d]%s\n",
				       (int)(cur_ms / 60000LL),
				       (int)((cur_ms % 60000LL) / 1000LL),
				       (int)((cur_ms % 1000LL) / 10LL),
				       cue->str);
		++(*written);
	}
	g_string_truncate(cue, 0);
}

bool lyrics_convert_srt_to_lrc_ex(const char *srt_path, const char *track_fname,
				  bool overwrite)
{
	char *dst = managed_lrc_path(track_fname);
	char *content = NULL;
	gchar **lines;
	GString *out;
	GString *cue;
	int64_t cur_ms = -1;
	int written = 0;
	guint i;
	bool ok = false;

	if (!dst || (!overwrite && g_file_test(dst, G_FILE_TEST_IS_REGULAR)) ||
	    !srt_path ||
	    !read_file_bounded(srt_path, MAX_LYRICS_FILE_BYTES,
			       &content, NULL)) {
		g_free(dst);
		g_free(content);
		return false;
	}
	out = g_string_new(NULL);
	cue = g_string_new(NULL);
	lines = g_strsplit(content, "\n", -1);
	for (i = 0; lines[i]; ++i) {
		char *p = lines[i];

		if (i == 0 && (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB &&
		    (unsigned char)p[2] == 0xBF)
			p += 3;
		p = g_strstrip(p);
		if (strstr(p, "-->")) {
			flush_cue(out, cur_ms, cue, &written);
			if (!parse_srt_ts(p, &cur_ms))
				cur_ms = -1;
			continue;
		}
		if (!*p) {
			flush_cue(out, cur_ms, cue, &written);
			cur_ms = -1;
			continue;
		}
		if (cur_ms >= 0) {
			char clean[512];
			char *s;

			strip_tags(p, clean, sizeof(clean));
			s = g_strstrip(clean);
			if (*s) {
				if (cue->len > 0)
					g_string_append_c(cue, ' ');
				g_string_append(cue, s);
			}
		}
	}
	flush_cue(out, cur_ms, cue, &written);
	g_strfreev(lines);
	g_free(content);
	if (written >= 3)
		ok = atomic_write_file(dst, out->str, out->len);
	g_string_free(cue, TRUE);
	g_string_free(out, TRUE);
	g_free(dst);
	return ok;
}

bool lyrics_convert_srt_to_lrc(const char *srt_path, const char *track_fname)
{
	return lyrics_convert_srt_to_lrc_ex(srt_path, track_fname, false);
}

/* ---------- 轻量 JSON 提取与 B 站字幕 JSON 转 LRC ---------- */

static int hex_val(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static const char *decode_json_str_dyn(const char *q, char **out_buf)
{
	const char *p = q;
	GString *g;

	*out_buf = NULL;
	if (!p || *p != '"')
		return NULL;
	g = g_string_new(NULL);
	++p;
	while (*p && *p != '"') {
		if (g->len > 512 * 1024) {
			g_string_free(g, TRUE);
			return NULL;
		}
		if (*p != '\\') {
			g_string_append_c(g, *p++);
			continue;
		}
		++p;
		if (!*p) {
			g_string_free(g, TRUE);
			return NULL;
		}
		if (*p == 'n') {
			g_string_append_c(g, '\n');
			++p;
		} else if (*p == 'r') {
			++p;
		} else if (*p == 't') {
			g_string_append_c(g, '\t');
			++p;
		} else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
			int a = hex_val(p[1]), b = hex_val(p[2]);
			int c = hex_val(p[3]), d = hex_val(p[4]);

			if (a >= 0 && b >= 0 && c >= 0 && d >= 0) {
				gunichar cp = (gunichar)((a << 12) | (b << 8) |
							 (c << 4) | d);

				if (cp >= 0xD800 && cp <= 0xDBFF &&
				    p[5] == '\\' && p[6] == 'u' &&
				    p[7] && p[8] && p[9] && p[10]) {
					int a2 = hex_val(p[7]);
					int b2 = hex_val(p[8]);
					int c2 = hex_val(p[9]);
					int d2 = hex_val(p[10]);

					if (a2 >= 0 && b2 >= 0 &&
					    c2 >= 0 && d2 >= 0) {
						gunichar lo = (gunichar)(
							(a2 << 12) | (b2 << 8) |
							(c2 << 4) | d2);

						if (lo >= 0xDC00 &&
						    lo <= 0xDFFF) {
							cp = 0x10000U +
							     (((cp - 0xD800U)
							       << 10) |
							      (lo - 0xDC00U));
							p += 6;
						}
					}
				}
				if (g_unichar_validate(cp))
					g_string_append_unichar(g, cp);
			}
			p += 5;
		} else {
			g_string_append_c(g, *p++);
		}
	}
	if (*p != '"') {
		g_string_free(g, TRUE);
		return NULL;
	}
	*out_buf = g_string_free(g, FALSE);
	return p + 1;
}

static bool json_find_str_in(const char *s, const char *end, const char *key,
			     char *out, size_t cap)
{
	char needle[64];
	size_t nlen;
	const char *p = s;

	g_snprintf(needle, sizeof(needle), "\"%s\"", key);
	nlen = strlen(needle);
	while (p && p < end) {
		const char *hit = strstr(p, needle);

		if (!hit || hit >= end)
			return false;
		p = hit + nlen;
		while (p < end && g_ascii_isspace(*p))
			++p;
		if (p >= end || *p != ':')
			continue;
		++p;
		while (p < end && g_ascii_isspace(*p))
			++p;
		if (p < end && *p == '"') {
			char *dec = NULL;
			const char *next = decode_json_str_dyn(p, &dec);

			if (!next || !dec)
				return false;
			g_strlcpy(out, dec, cap);
			g_free(dec);
			return true;
		}
	}
	return false;
}

static bool json_find_num_in(const char *s, const char *end, const char *key,
			     double *out)
{
	char needle[64];
	size_t nlen;
	const char *p = s;

	g_snprintf(needle, sizeof(needle), "\"%s\"", key);
	nlen = strlen(needle);
	while (p && p < end) {
		const char *hit = strstr(p, needle);
		char *ep = NULL;

		if (!hit || hit >= end)
			return false;
		p = hit + nlen;
		while (p < end && g_ascii_isspace(*p))
			++p;
		if (p >= end || *p != ':')
			continue;
		++p;
		while (p < end && g_ascii_isspace(*p))
			++p;
		if (p < end && (*p == '-' || g_ascii_isdigit(*p))) {
			double v = g_ascii_strtod(p, &ep);

			if (ep && ep > p) {
				*out = v;
				return true;
			}
		}
	}
	return false;
}

static const char *match_bracket(const char *open_pos, char oc, char cc)
{
	const char *p = open_pos;
	int depth = 0;
	bool in_str = false;

	while (p && *p) {
		if (in_str) {
			if (*p == '\\' && p[1]) {
				p += 2;
				continue;
			}
			if (*p == '"')
				in_str = false;
		} else {
			if (*p == '"')
				in_str = true;
			else if (*p == oc)
				++depth;
			else if (*p == cc && --depth == 0)
				return p;
		}
		++p;
	}
	return NULL;
}

bool lyrics_convert_bili_json_to_lrc(const char *json_text,
				     const char *track_fname, bool overwrite)
{
	const char *bkey;
	const char *arr;
	const char *aend;
	const char *p;
	char *dst;
	GString *out;
	int written = 0;
	bool ok = false;

	if (!json_text || !*json_text || !track_fname)
		return false;
	dst = managed_lrc_path(track_fname);
	if (!dst || (!overwrite && g_file_test(dst, G_FILE_TEST_IS_REGULAR))) {
		g_free(dst);
		return false;
	}
	bkey = strstr(json_text, "\"body\"");
	arr = bkey ? strchr(bkey, '[') : NULL;
	aend = arr ? match_bracket(arr, '[', ']') : NULL;
	if (!aend) {
		g_free(dst);
		return false;
	}

	out = g_string_new(NULL);
	p = arr + 1;
	while (p < aend) {
		const char *obj = strchr(p, '{');
		const char *oend;
		double from_sec = -1.0;
		char content[512] = { 0 };
		char *c;

		if (!obj || obj >= aend)
			break;
		oend = match_bracket(obj, '{', '}');
		if (!oend || oend > aend)
			break;
		if (json_find_num_in(obj, oend, "from", &from_sec) &&
		    from_sec >= 0.0 &&
		    json_find_str_in(obj, oend, "content", content,
				     sizeof(content))) {
			for (c = content; *c; ++c) {
				if (*c == '\n' || *c == '\r')
					*c = ' ';
			}
			c = g_strstrip(content);
			if (*c && strlen(c) <= 220) {
				int64_t ms = (int64_t)(from_sec * 1000.0 + 0.5);

				g_string_append_printf(
					out, "[%02d:%02d.%02d]%s\n",
					(int)(ms / 60000LL),
					(int)((ms % 60000LL) / 1000LL),
					(int)((ms % 1000LL) / 10LL), c);
				++written;
			}
		}
		p = oend + 1;
	}
	if (written >= 3)
		ok = atomic_write_file(dst, out->str, out->len);
	g_string_free(out, TRUE);
	g_free(dst);
	return ok;
}

/* ---------- 异步多源同步歌词查询（B站字幕 / YouTube字幕 / 网易云 / LRCLIB） ---------- */

struct fetch_ctx {
	char			*track_fname;
	char			*title;
	lyrics_fetch_done_fn	done;
	void			*data;
	bool			ok;
	char			*message;
};

static char *clean_title_query(const char *raw)
{
	GString *out = g_string_new(NULL);
	char *valid = raw ? g_utf8_make_valid(raw, -1) : g_strdup("");
	const char *p = valid;
	int depth = 0;

	while (p && *p) {
		gunichar ch = g_utf8_get_char(p);
		const char *next = g_utf8_next_char(p);

		if (ch == '(' || ch == '[' || ch == 0x3010 || ch == 0xFF08 ||
		    ch == 0x300C || ch == 0x300E) {
			++depth;
		} else if (ch == ')' || ch == ']' || ch == 0x3011 ||
			   ch == 0xFF09 || ch == 0x300D || ch == 0x300F) {
			if (depth > 0)
				--depth;
		} else if (depth == 0) {
			if (ch == '|' || ch == '_')
				g_string_append_c(out, ' ');
			else
				g_string_append_len(out, p, next - p);
		}
		p = next;
	}
	g_strstrip(out->str);
	if (!out->str[0] && *valid)
		g_string_assign(out, valid);
	g_free(valid);
	return g_string_free(out, FALSE);
}

static bool is_safe_public_https(const char *url)
{
	return is_public_https_url(url, true, NULL, 0);
}

static char *curl_https_get(const char *url, const char *referer,
			    const char *cookies)
{
	struct http_opts opts = {
		.ua = LYRICS_UA,
		.referer = referer,
		.cookies = cookies,
		.cookie_domain = "bilibili.com",
		.max_bytes = 2U * 1024U * 1024U,
		.max_hops = 4,
		.timeout_sec = 12,
		.cancelable = false,
		.show_progress = false,
		.compressed = true,
	};
	char *out = NULL;

	if (!http_fetch_text(url, &opts, &out))
		return NULL;
	return out;
}

static bool extract_bvid_from_url(const char *url, char bvid[16], int *page_out)
{
	const char *v;
	const char *pq;
	int i;

	if (!url || !*url)
		return false;
	v = strstr(url, "/video/BV");
	if (!v)
		return false;
	v += 7;
	for (i = 0; i < 12; ++i) {
		if (!g_ascii_isalnum(v[i]))
			return false;
		bvid[i] = v[i];
	}
	bvid[12] = '\0';
	*page_out = 1;
	pq = strstr(v, "?p=");
	if (!pq)
		pq = strstr(v, "&p=");
	if (pq) {
		int p = atoi(pq + 3);

		if (p > 1)
			*page_out = p;
	}
	return true;
}

static int bili_lang_priority(const char *lan)
{
	if (!lan)
		return 100;
	if (strstr(lan, "zh-Hans") || strstr(lan, "zh-CN") ||
	    strcmp(lan, "zh") == 0)
		return 1;
	if (strstr(lan, "zh"))
		return 2;
	if (strstr(lan, "ja"))
		return 3;
	if (strstr(lan, "en"))
		return 4;
	if (strstr(lan, "ko"))
		return 5;
	return 10;
}

static bool pick_bili_subtitle_url(const char *json, char *out_url, size_t cap,
				   bool *has_locked_sub)
{
	const char *skey = strstr(json, "\"subtitles\"");
	const char *arr;
	const char *aend;
	const char *p;
	int best_prio = 999;
	char best_u[1024] = { 0 };

	if (!skey)
		skey = strstr(json, "\"subtitle\"");
	arr = skey ? strchr(skey, '[') : NULL;
	aend = arr ? match_bracket(arr, '[', ']') : NULL;
	if (!aend)
		return false;
	p = arr + 1;
	while (p < aend) {
		const char *obj = strchr(p, '{');
		const char *oend;
		char lan[64] = { 0 };
		char surl[1024] = { 0 };

		if (!obj || obj >= aend)
			break;
		oend = match_bracket(obj, '{', '}');
		if (!oend || oend > aend)
			break;
		json_find_str_in(obj, oend, "lan", lan, sizeof(lan));
		if (json_find_str_in(obj, oend, "subtitle_url", surl,
				     sizeof(surl))) {
			if (surl[0]) {
				int pr = bili_lang_priority(lan);

				if (pr < best_prio) {
					best_prio = pr;
					g_strlcpy(best_u, surl, sizeof(best_u));
				}
			} else if (has_locked_sub) {
				*has_locked_sub = true;
			}
		}
		p = oend + 1;
	}
	if (!best_u[0])
		return false;
	if (strncmp(best_u, "//", 2) == 0)
		g_snprintf(out_url, cap, "https:%s", best_u);
	else if (g_ascii_strncasecmp(best_u, "http://", 7) == 0)
		g_snprintf(out_url, cap, "https://%s", best_u + 7);
	else
		g_strlcpy(out_url, best_u, cap);
	return is_safe_public_https(out_url);
}

static bool try_fetch_bili_sub_by_bvid(const char *bvid, int page,
				       const char *track_fname,
				       bool *out_needs_cookie)
{
	char *cookies = cookies_path();
	char url[1024];
	char sub_url[1024] = { 0 };
	char *view_json = NULL;
	char *p2_json = NULL;
	char *sub_json = NULL;
	double cid_d = 0.0;
	int64_t cid = 0;
	bool ok = false;

	g_snprintf(url, sizeof(url),
		   "https://api.bilibili.com/x/web-interface/view?bvid=%s",
		   bvid);
	view_json = curl_https_get(url, "https://www.bilibili.com/", cookies);
	if (!view_json)
		goto out;

	if (!pick_bili_subtitle_url(view_json, sub_url, sizeof(sub_url),
				    out_needs_cookie)) {
		const char *vend = view_json + strlen(view_json);

		if (page > 1) {
			const char *pages = strstr(view_json, "\"pages\"");
			const char *arr = pages ? strchr(pages, '[') : NULL;
			const char *aend = arr ? match_bracket(arr, '[', ']')
					       : NULL;
			const char *p = arr ? arr + 1 : NULL;

			while (p && aend && p < aend) {
				const char *obj = strchr(p, '{');
				const char *oend;
				double pnum = 0.0;

				if (!obj || obj >= aend)
					break;
				oend = match_bracket(obj, '{', '}');
				if (!oend || oend > aend)
					break;
				if (json_find_num_in(obj, oend, "page", &pnum) &&
				    (int)pnum == page &&
				    json_find_num_in(obj, oend, "cid", &cid_d)) {
					cid = (int64_t)cid_d;
					break;
				}
				p = oend + 1;
			}
		}
		if (cid <= 0 &&
		    json_find_num_in(view_json, vend, "cid", &cid_d))
			cid = (int64_t)cid_d;
		if (cid > 0) {
			g_snprintf(url, sizeof(url),
				   "https://api.bilibili.com/x/player/v2"
				   "?bvid=%s&cid=%lld",
				   bvid, (long long)cid);
			p2_json = curl_https_get(url,
						 "https://www.bilibili.com/",
						 cookies);
			if (p2_json)
				pick_bili_subtitle_url(p2_json, sub_url,
						       sizeof(sub_url),
						       out_needs_cookie);
		}
	}
	if (sub_url[0]) {
		sub_json = curl_https_get(sub_url, "https://www.bilibili.com/",
					  NULL);
		if (sub_json)
			ok = lyrics_convert_bili_json_to_lrc(
				sub_json, track_fname, true);
	}
out:
	g_free(sub_json);
	g_free(p2_json);
	g_free(view_json);
	g_free(cookies);
	return ok;
}

static bool try_fetch_bili_sub_by_search(const char *query,
					 const char *track_fname,
					 bool *out_needs_cookie)
{
	char *esc = g_uri_escape_string(query, NULL, FALSE);
	char *url = g_strdup_printf(
		"https://api.bilibili.com/x/web-interface/search/type"
		"?search_type=video&keyword=%s", esc);
	char *cookies = cookies_path();
	char *sjson = curl_https_get(url, "https://www.bilibili.com/", cookies);
	const char *p = sjson;
	int tried = 0;
	bool ok = false;

	while (p && tried < 3 && (p = strstr(p, "\"bvid\"")) != NULL) {
		char bvid[24] = { 0 };

		if (json_find_str_in(p, p + 64, "bvid", bvid, sizeof(bvid)) &&
		    strncmp(bvid, "BV", 2) == 0 && strlen(bvid) == 12) {
			++tried;
			if (try_fetch_bili_sub_by_bvid(bvid, 1, track_fname,
						       out_needs_cookie)) {
				char *su = g_strdup_printf(
					"https://www.bilibili.com/video/%s",
					bvid);

				lyrics_set_source(track_fname, su);
				g_free(su);
				ok = true;
				break;
			}
		}
		p += 6;
	}
	g_free(sjson);
	g_free(cookies);
	g_free(url);
	g_free(esc);
	return ok;
}

static bool try_fetch_yt_sub_by_url(const char *src_url,
				    const char *track_fname)
{
	char *wdir;
	char *tmpl_dir;
	char *sub_dir;
	char *out_tmpl;
	char *cookies;
	const char *argv[32];
	char *so = NULL, *se = NULL;
	GDir *d;
	const char *name;
	int n = 0;
	bool ok = false;

	char host[256];

	if (!src_url || !is_public_https_url(src_url, true, host, sizeof(host)) ||
	    (!host_matches_domain(host, "youtube.com") &&
	     !host_matches_domain(host, "youtu.be")))
		return false;
	wdir = tmp_work_dir();
	tmpl_dir = g_build_filename(wdir, "sub_XXXXXX", NULL);
	sub_dir = g_mkdtemp_full(tmpl_dir, 0700);
	g_free(wdir);
	if (!sub_dir) {
		g_free(tmpl_dir);
		return false;
	}
	out_tmpl = g_build_filename(sub_dir, "sub.%(ext)s", NULL);
	cookies = cookies_path();

	argv[n++] = "yt-dlp";
	argv[n++] = "--no-playlist";
	argv[n++] = "--skip-download";
	argv[n++] = "--no-warnings";
	argv[n++] = "--socket-timeout";
	argv[n++] = "12";
	argv[n++] = "--write-subs";
	argv[n++] = "--write-auto-subs";
	argv[n++] = "--sub-langs";
	argv[n++] = "zh-Hans,zh-CN,zh,ja,en,ko";
	argv[n++] = "--sub-format";
	argv[n++] = "vtt/srt/best";
	argv[n++] = "-o";
	argv[n++] = out_tmpl;
	if (cookies) {
		argv[n++] = "--cookies";
		argv[n++] = cookies;
	}
	argv[n++] = "--";
	argv[n++] = src_url;
	argv[n] = NULL;
	run_command(argv, &so, &se);
	g_free(so);
	g_free(se);

	d = g_dir_open(sub_dir, 0, NULL);
	if (d) {
		while ((name = g_dir_read_name(d))) {
			char *full = g_build_filename(sub_dir, name, NULL);
			const char *dot = strrchr(name, '.');

			if (!ok && dot &&
			    (g_ascii_strcasecmp(dot, ".vtt") == 0 ||
			     g_ascii_strcasecmp(dot, ".srt") == 0))
				ok = lyrics_convert_srt_to_lrc_ex(
					full, track_fname, true);
			g_unlink(full);
			g_free(full);
		}
		g_dir_close(d);
	}
	g_rmdir(sub_dir);
	g_free(cookies);
	g_free(out_tmpl);
	g_free(tmpl_dir);
	return ok;
}

static bool json_extract_nested_lyric(const char *json, const char *section,
				      char **out_lrc)
{
	char needle[32];
	const char *sec;
	const char *obj;
	const char *oend;
	const char *p;

	if (!json || !section || !out_lrc)
		return false;
	*out_lrc = NULL;
	g_snprintf(needle, sizeof(needle), "\"%s\"", section);
	sec = strstr(json, needle);
	if (!sec)
		return false;
	obj = strchr(sec + strlen(needle), '{');
	if (!obj)
		return false;
	oend = match_bracket(obj, '{', '}');
	if (!oend)
		return false;
	p = obj;
	while (p < oend) {
		const char *lk = strstr(p, "\"lyric\"");

		if (!lk || lk >= oend)
			break;
		lk += 7;
		while (lk < oend && (*lk == ' ' || *lk == ':' || *lk == '\t'))
			++lk;
		if (lk < oend && *lk == '"')
			return decode_json_str_dyn(lk, out_lrc) != NULL &&
			       *out_lrc != NULL;
		p = lk;
	}
	return false;
}

static bool is_meta_lyric_line_u8(const char *s)
{
	if (!s || !*s)
		return true;
	if (strstr(s, "作词") || strstr(s, "作曲") || strstr(s, "编曲") ||
	    strstr(s, "混音") || strstr(s, "母带") || strstr(s, "制作人") ||
	    strstr(s, "翻译") || strstr(s, "演唱"))
		return true;
	if (g_str_has_prefix(s, "Lyric") || g_str_has_prefix(s, "Composer") ||
	    g_str_has_prefix(s, "Arrang") || g_str_has_prefix(s, "Vocal"))
		return true;
	return false;
}

static const char *detect_foreign_lang(const struct lyrics_doc *doc)
{
	int total = 0;
	int foreign = 0;
	int ja_hits = 0;
	int ko_hits = 0;
	int en_hits = 0;
	int i;

	if (!doc || doc->count <= 0)
		return NULL;
	for (i = 0; i < doc->count; ++i) {
		const char *txt = doc->lines[i].text;
		const char *p;
		bool has_cjk = false;
		bool has_ja = false;
		bool has_ko = false;
		bool has_en = false;

		if (!txt || !*txt || is_meta_lyric_line_u8(txt))
			continue;
		++total;
		if (!g_utf8_validate(txt, -1, NULL))
			continue;
		for (p = txt; *p; p = g_utf8_next_char(p)) {
			gunichar ch = g_utf8_get_char(p);

			if (ch >= 0x4E00 && ch <= 0x9FFF)
				has_cjk = true;
			else if (ch >= 0x3040 && ch <= 0x30FF)
				has_ja = true;
			else if ((ch >= 0xAC00 && ch <= 0xD7AF) ||
				 (ch >= 0x1100 && ch <= 0x11FF))
				has_ko = true;
			else if ((ch >= 'a' && ch <= 'z') ||
				 (ch >= 'A' && ch <= 'Z'))
				has_en = true;
		}
		if (has_cjk && !has_ja && !has_ko)
			continue;
		if (has_ja) {
			++foreign;
			++ja_hits;
		} else if (has_ko) {
			++foreign;
			++ko_hits;
		} else if (has_en && !has_cjk) {
			++foreign;
			++en_hits;
		}
	}
	if (foreign < 3 || total <= 0 || foreign * 10 < total * 5)
		return NULL;
	if (ja_hits >= ko_hits && ja_hits >= en_hits && ja_hits > 0)
		return "ja";
	if (ko_hits >= ja_hits && ko_hits >= en_hits && ko_hits > 0)
		return "ko";
	return "en";
}

static bool should_translate_line_u8(const char *txt, const char *lang)
{
	const char *p;
	bool has_cjk = false;
	bool has_ja = false;
	bool has_ko = false;
	bool has_en = false;

	if (!txt || !*txt || !lang || is_meta_lyric_line_u8(txt) ||
	    !g_utf8_validate(txt, -1, NULL))
		return false;
	for (p = txt; *p; p = g_utf8_next_char(p)) {
		gunichar ch = g_utf8_get_char(p);

		if (ch >= 0x4E00 && ch <= 0x9FFF)
			has_cjk = true;
		else if (ch >= 0x3040 && ch <= 0x30FF)
			has_ja = true;
		else if ((ch >= 0xAC00 && ch <= 0xD7AF) ||
			 (ch >= 0x1100 && ch <= 0x11FF))
			has_ko = true;
		else if ((ch >= 'a' && ch <= 'z') ||
			 (ch >= 'A' && ch <= 'Z'))
			has_en = true;
	}
	if (strcmp(lang, "ja") == 0)
		return has_ja;
	if (strcmp(lang, "ko") == 0)
		return has_ko && !has_ja;
	return has_en && !has_cjk && !has_ja && !has_ko;
}

static bool has_untranslated_foreign_u8(const struct lyrics_doc *doc,
					const char *lang)
{
	int i;

	for (i = 0; doc && i < doc->count; ++i) {
		if (!(doc->lines[i].trans && *doc->lines[i].trans) &&
		    should_translate_line_u8(doc->lines[i].text, lang))
			return true;
	}
	return false;
}

static void strip_inline_elrc_u8(const char *src, char *dst, size_t cap)
{
	size_t o = 0;
	bool in_tag = false;
	const char *p = src;

	while (p && *p && o + 1 < cap) {
		if (*p == '<') {
			in_tag = true;
			++p;
			continue;
		}
		if (in_tag) {
			if (*p == '>')
				in_tag = false;
			++p;
			continue;
		}
		dst[o++] = *p++;
	}
	while (o > 0 && (dst[o - 1] == ' ' || dst[o - 1] == '\t'))
		--o;
	dst[o] = '\0';
}

static bool parse_raw_lrc_ts_ms(const char *s, const char *rb, int64_t *out_ms)
{
	int mins = 0;
	int secs = 0;
	int frac = 0;
	int fdiv = 1;
	const char *p = s + 1;

	if (!s || !rb || p >= rb || !isdigit((unsigned char)*p))
		return false;
	while (p < rb && isdigit((unsigned char)*p))
		mins = mins * 10 + (*p++ - '0');
	if (p >= rb || *p != ':')
		return false;
	++p;
	if (p >= rb || !isdigit((unsigned char)*p))
		return false;
	while (p < rb && isdigit((unsigned char)*p))
		secs = secs * 10 + (*p++ - '0');
	if (p < rb && (*p == '.' || *p == ':')) {
		++p;
		while (p < rb && isdigit((unsigned char)*p) && fdiv < 1000) {
			frac = frac * 10 + (*p++ - '0');
			fdiv *= 10;
		}
	}
	*out_ms = (int64_t)mins * 60000LL + (int64_t)secs * 1000LL +
		  (int64_t)frac * (1000 / fdiv);
	return true;
}

/* 原样保留元数据、offset、多时间戳与 ELRC 逐字标记，按时间+游标精准匹配译文 */
static char *inject_trans_into_raw_lrc(const char *raw_lrc,
				       const struct lyrics_doc *doc)
{
	GString *gs;
	const char *p = raw_lrc;
	uint8_t *used;
	int i;

	if (!raw_lrc || !doc || doc->count <= 0)
		return NULL;
	used = g_malloc0((gsize)doc->count);
	gs = g_string_sized_new(strlen(raw_lrc) + 1024);
	if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
	    (unsigned char)p[2] == 0xBF) {
		g_string_append_len(gs, p, 3);
		p += 3;
	}
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t raw_len = nl ? (size_t)(nl - p) : strlen(p);
		size_t line_len = raw_len;
		bool had_cr = false;
		const char *found_tr = NULL;
		bool has_raw_ts = false;
		int64_t raw_ts = 0;

		if (line_len > 0 && p[line_len - 1] == '\r') {
			--line_len;
			had_cr = true;
		}
		if (line_len > 0 && p[0] == '[') {
			const char *cur = p;
			const char *end = p + line_len;
			bool has_ts = false;

			while (cur < end && *cur == '[') {
				const char *rb = memchr(cur, ']',
							(size_t)(end - cur));

				if (!rb || cur + 1 >= rb ||
				    !isdigit((unsigned char)cur[1]))
					break;
				if (!has_raw_ts &&
				    parse_raw_lrc_ts_ms(cur, rb, &raw_ts))
					has_raw_ts = true;
				has_ts = true;
				cur = rb + 1;
			}
			if (has_ts && cur < end) {
				char *body = g_strndup(cur, (gsize)(end - cur));
				char clean[1024];

				if (!strstr(body, " // ")) {
					const char *b = body;

					while (*b == ' ' || *b == '\t')
						++b;
					strip_inline_elrc_u8(b, clean,
							     sizeof(clean));
					if (clean[0]) {
						int best = -1;
						int64_t adj_ts =
							raw_ts + doc->offset_ms;
						int64_t best_diff =
							0x7FFFFFFFFFFFFFFFLL;

						if (adj_ts < 0)
							adj_ts = 0;
						for (i = 0; i < doc->count; ++i) {
							if (used[i] ||
							    !(doc->lines[i].trans &&
							      *doc->lines[i].trans) ||
							    !doc->lines[i].text ||
							    strcmp(doc->lines[i].text,
								   clean) != 0)
								continue;
							if (has_raw_ts) {
								int64_t d = doc->lines[i].time_ms - adj_ts;

								if (d < 0)
									d = -d;
								if (d < best_diff) {
									best_diff = d;
									best = i;
								}
							} else {
								best = i;
								break;
							}
						}
						if (best >= 0) {
							used[best] = 1;
							found_tr = doc->lines[best].trans;
						}
					}
				}
				g_free(body);
			}
		}
		g_string_append_len(gs, p, (gssize)line_len);
		if (found_tr && *found_tr) {
			g_string_append(gs, " // ");
			g_string_append(gs, found_tr);
		}
		if (had_cr)
			g_string_append_c(gs, '\r');
		if (nl) {
			g_string_append_c(gs, '\n');
			p = nl + 1;
		} else {
			break;
		}
	}
	g_free(used);
	return g_string_free(gs, FALSE);
}

static int merge_tlyric_into_doc(struct lyrics_doc *orig,
				 const char *tlyric_utf8)
{
	struct lyrics_doc tdoc = { 0 };
	int merged = 0;
	int i;

	if (!orig || !tlyric_utf8 || !*tlyric_utf8)
		return 0;
	if (!parse_lrc_text(tlyric_utf8, &tdoc) || tdoc.count <= 0) {
		lyrics_free(&tdoc);
		return 0;
	}
	for (i = 0; i < orig->count; ++i) {
		int64_t lms = orig->lines[i].time_ms;
		int64_t best_diff = 201;
		int best_j = -1;
		int j;

		if ((orig->lines[i].trans && *orig->lines[i].trans) ||
		    !orig->lines[i].text || !*orig->lines[i].text)
			continue;
		for (j = 0; j < tdoc.count; ++j) {
			int64_t diff = tdoc.lines[j].time_ms - lms;

			if (diff < 0)
				diff = -diff;
			if (!tdoc.lines[j].text || !*tdoc.lines[j].text)
				continue;
			if (diff < best_diff) {
				best_diff = diff;
				best_j = j;
				if (diff == 0)
					break;
			}
		}
		if (best_j >= 0 &&
		    strcmp(tdoc.lines[best_j].text, orig->lines[i].text) != 0) {
			g_free(orig->lines[i].trans);
			orig->lines[i].trans = g_strdup(tdoc.lines[best_j].text);
			++merged;
		}
	}
	lyrics_free(&tdoc);
	return merged;
}

static bool is_bad_mymem_text(const char *s)
{
	if (!s || !*s)
		return true;
	return strstr(s, "MYMEMORY WARNING") ||
	       strstr(s, "PLEASE SELECT TWO DISTINCT") ||
	       strstr(s, "QUERY LENGTH LIMIT");
}

static char *mymem_translate_chunk(const char *lang, const char *joined_u8)
{
	char *esc;
	char *url;
	char *json;
	const char *rd;
	const char *obj;
	const char *oend;
	const char *tt;
	char *decoded = NULL;

	if (!lang || !joined_u8 || !*joined_u8)
		return NULL;
	esc = g_uri_escape_string(joined_u8, NULL, FALSE);
	url = g_strdup_printf(
		"https://api.mymemory.translated.net/get"
		"?q=%s&langpair=%s%%7Czh-CN",
		esc, lang);
	g_free(esc);
	json = curl_https_get(url, NULL, NULL);
	g_free(url);
	if (!json)
		return NULL;
	rd = strstr(json, "\"responseData\"");
	obj = rd ? strchr(rd, '{') : NULL;
	oend = obj ? match_bracket(obj, '{', '}') : NULL;
	tt = oend ? strstr(obj, "\"translatedText\"") : NULL;
	if (tt && tt < oend) {
		tt += 16;
		while (tt < oend && (*tt == ' ' || *tt == ':' || *tt == '\t'))
			++tt;
		if (tt < oend && *tt == '"' &&
		    decode_json_str_dyn(tt, &decoded) && decoded &&
		    is_bad_mymem_text(decoded)) {
			g_free(decoded);
			decoded = NULL;
		}
	}
	g_free(json);
	return decoded;
}

static int translate_doc_mymemory(struct lyrics_doc *doc, const char *lang)
{
	int idxs[12];
	GString *chunk;
	int total_tr = 0;
	int chunks_done = 0;
	int i = 0;

	if (!doc || !lang)
		return 0;
	chunk = g_string_sized_new(512);
	while (i < doc->count && chunks_done < 25) {
		int cnt = 0;
		char *tr_block;

		g_string_truncate(chunk, 0);
		while (i < doc->count && cnt < 10) {
			const char *txt = doc->lines[i].text;
			size_t ulen;

			if (!txt || !*txt ||
			    (doc->lines[i].trans && *doc->lines[i].trans) ||
			    !should_translate_line_u8(txt, lang)) {
				++i;
				continue;
			}
			ulen = strlen(txt);
			if (cnt > 0 && chunk->len + ulen + 1 > 340)
				break;
			if (cnt > 0)
				g_string_append_c(chunk, '\n');
			g_string_append(chunk, txt);
			idxs[cnt++] = i++;
		}
		if (cnt == 0)
			break;
		++chunks_done;
		tr_block = mymem_translate_chunk(lang, chunk->str);
		if (!tr_block)
			continue;
		{
			char **parts = g_strsplit(tr_block, "\n", 16);
			int nparts = (int)g_strv_length(parts);

			if (nparts == cnt) {
				int k;

				for (k = 0; k < cnt; ++k) {
					g_strstrip(parts[k]);
					if (*parts[k] &&
					    strcmp(parts[k],
						   doc->lines[idxs[k]].text) != 0) {
						g_free(doc->lines[idxs[k]].trans);
						doc->lines[idxs[k]].trans =
							g_strdup(parts[k]);
						++total_tr;
					}
				}
			}
			g_strfreev(parts);
		}
		g_free(tr_block);
	}
	g_string_free(chunk, TRUE);
	return total_tr;
}

static bool is_title_punct_u(gunichar ch)
{
	return ch == '(' || ch == ')' || ch == '[' || ch == ']' ||
	       ch == 0x3010 || ch == 0x3011 || ch == 0xFF08 || ch == 0xFF09 ||
	       ch == '-' || ch == 0x2014 || ch == '_' || ch == 0x00B7 ||
	       ch == '.' || ch == ',' || ch == '!' || ch == '?' ||
	       ch == '"' || ch == '\'';
}

static size_t norm_title_chars(const char *s, gunichar *out, size_t cap)
{
	const char *p;
	size_t n = 0;

	if (!s || !g_utf8_validate(s, -1, NULL))
		return 0;
	for (p = s; *p && n < cap; p = g_utf8_next_char(p)) {
		gunichar ch = g_utf8_get_char(p);

		if (ch > 0x20 && !is_title_punct_u(ch))
			out[n++] = g_unichar_tolower(ch);
	}
	return n;
}

static bool has_unichar_sub(const gunichar *hay, size_t hlen,
			    const gunichar *needle, size_t nlen)
{
	size_t i, j;

	if (nlen == 0 || nlen > hlen)
		return false;
	for (i = 0; i + nlen <= hlen; ++i) {
		for (j = 0; j < nlen; ++j) {
			if (hay[i + j] != needle[j])
				break;
		}
		if (j == nlen)
			return true;
	}
	return false;
}

static bool is_title_relevant(const char *query, const char *obj,
			      const char *oend)
{
	char name[256];
	gunichar qbuf[192];
	gunichar nbuf[192];
	size_t qn, nn, i;

	if (!query || !*query)
		return false;
	if (!json_find_str_in(obj, oend, "name", name, sizeof(name)))
		return false;
	qn = norm_title_chars(query, qbuf, G_N_ELEMENTS(qbuf));
	nn = norm_title_chars(name, nbuf, G_N_ELEMENTS(nbuf));
	if (qn == 0 || nn == 0)
		return false;
	if (has_unichar_sub(nbuf, nn, qbuf, qn) ||
	    has_unichar_sub(qbuf, qn, nbuf, nn))
		return true;
	/* 长度 >= 2 时要求至少命中一个 2 字符连续切片，防止无关模糊结果覆盖本地歌词 */
	if (qn >= 2 && nn >= 2) {
		for (i = 0; i + 1 < nn; ++i) {
			if (has_unichar_sub(qbuf, qn, &nbuf[i], 2))
				return true;
		}
	}
	return false;
}

static bool is_instrumental_name(const char *obj, const char *oend)
{
	char name[256];

	if (!json_find_str_in(obj, oend, "name", name, sizeof(name)))
		return false;
	return strstr(name, "Instrumental") || strstr(name, "instrumental") ||
	       strstr(name, "伴奏") || strstr(name, "纯音乐");
}

static int ensure_managed_lrc_bilingual(const char *track_fname)
{
	char *dst = managed_lrc_path(track_fname);
	char *content = NULL;
	gsize clen = 0;
	struct lyrics_doc doc = { 0 };
	const char *lang;
	int added = 0;
	char *merged;

	if (!dst || !g_file_get_contents(dst, &content, &clen, NULL) ||
	    !content) {
		g_free(dst);
		g_free(content);
		return 0;
	}
	if (!parse_lrc_text(content, &doc)) {
		lyrics_free(&doc);
		g_free(content);
		g_free(dst);
		return 0;
	}
	lang = detect_foreign_lang(&doc);
	if (!lang || !has_untranslated_foreign_u8(&doc, lang)) {
		lyrics_free(&doc);
		g_free(content);
		g_free(dst);
		return 0;
	}
	added = translate_doc_mymemory(&doc, lang);
	if (added > 0) {
		merged = inject_trans_into_raw_lrc(content, &doc);
		if (!merged || !atomic_write_file(dst, merged, strlen(merged)))
			added = 0;
		g_free(merged);
	}
	g_free(content);
	lyrics_free(&doc);
	g_free(dst);
	return added;
}

static bool try_fetch_netease(const char *query, const char *track_fname,
			      int *out_lines, int *out_trans)
{
	char *esc = g_uri_escape_string(query, NULL, FALSE);
	char *url = g_strdup_printf(
		"https://music.163.com/api/search/get/web?s=%s&type=1&limit=5",
		esc);
	char *sjson = curl_https_get(url, "https://music.163.com/", NULL);
	const char *songs;
	const char *arr;
	const char *aend;
	int pass;
	bool query_wants_inst;
	bool ok = false;

	if (out_trans)
		*out_trans = 0;
	g_free(url);
	g_free(esc);
	if (!sjson)
		return false;

	query_wants_inst = strstr(query, "Instrumental") ||
			   strstr(query, "instrumental") ||
			   strstr(query, "伴奏") || strstr(query, "纯音乐");
	songs = strstr(sjson, "\"songs\"");
	arr = songs ? strchr(songs, '[') : NULL;
	aend = arr ? match_bracket(arr, '[', ']') : NULL;
	for (pass = 0; pass < 2 && !ok; ++pass) {
		const char *p = arr ? arr + 1 : NULL;
		int tried = 0;

		while (p && aend && p < aend && tried < 5) {
			const char *obj = strchr(p, '{');
			const char *oend;
			double id_d = 0.0;
			int64_t sid = 0;
			const char *scan;

			if (!obj || obj >= aend)
				break;
			oend = match_bracket(obj, '{', '}');
			if (!oend || oend > aend)
				break;
			p = oend + 1;
			if (!is_title_relevant(query, obj, oend))
				continue;
			if (pass == 0 && !query_wants_inst &&
			    is_instrumental_name(obj, oend))
				continue;
			scan = obj;
			while (scan < oend) {
				const char *hit = strstr(scan, "\"id\"");
				int depth = 0;
				bool in_s = false;
				const char *q;

				if (!hit || hit >= oend)
					break;
				for (q = obj; q < hit; ++q) {
					if (in_s) {
						if (*q == '\\' && q[1])
							++q;
						else if (*q == '"')
							in_s = false;
					} else if (*q == '"') {
						in_s = true;
					} else if (*q == '{' || *q == '[') {
						++depth;
					} else if (*q == '}' || *q == ']') {
						--depth;
					}
				}
				if (depth == 1 &&
				    json_find_num_in(hit, oend, "id", &id_d)) {
					sid = (int64_t)id_d;
					break;
				}
				scan = hit + 4;
			}
			if (sid <= 0)
				continue;
			++tried;

			{
				char *lurl = g_strdup_printf(
					"https://music.163.com/api/song/lyric"
					"?os=pc&id=%lld&lv=-1&kv=-1&tv=-1",
					(long long)sid);
				char *ljson = curl_https_get(
					lurl, "https://music.163.com/", NULL);
				char *lrc = NULL;
				char *tlrc = NULL;

				g_free(lurl);
				if (ljson &&
				    json_extract_nested_lyric(ljson, "lrc",
							      &lrc) &&
				    lrc && *lrc) {
					struct lyrics_doc check = { 0 };
					char *dst = managed_lrc_path(
						track_fname);

					if (dst &&
					    parse_lrc_text(lrc, &check) &&
					    check.count >= 3) {
						int tcnt = 0;
						char *merged = NULL;
						const char *save_txt = lrc;

						if (json_extract_nested_lyric(
							    ljson, "tlyric",
							    &tlrc) &&
						    tlrc && *tlrc) {
							tcnt = merge_tlyric_into_doc(
								&check, tlrc);
							if (tcnt > 0) {
								merged = inject_trans_into_raw_lrc(
									lrc,
									&check);
								if (merged)
									save_txt = merged;
							}
						}
						if (atomic_write_file(
							    dst, save_txt,
							    strlen(save_txt))) {
							*out_lines = check.count;
							if (out_trans)
								*out_trans = tcnt;
							ok = true;
						}
						g_free(merged);
						g_free(tlrc);
					}
					g_free(dst);
					lyrics_free(&check);
					g_free(lrc);
				}
				g_free(ljson);
			}
			if (ok)
				break;
		}
	}
	g_free(sjson);
	return ok;
}

static bool try_fetch_lrclib(const char *query, const char *track_fname,
			     int *out_lines)
{
	char *esc = g_uri_escape_string(query, NULL, FALSE);
	char *url = g_strdup_printf("https://lrclib.net/api/search?q=%s", esc);
	char *json = curl_https_get(url, NULL, NULL);
	const char *p = json;
	bool ok = false;

	g_free(url);
	g_free(esc);
	if (!json)
		return false;

	while (p && (p = strstr(p, "\"syncedLyrics\"")) != NULL) {
		const char *q = p + 14;
		char *lrc = NULL;

		while (*q == ' ' || *q == ':' || *q == '\t')
			++q;
		if (*q == '"' && decode_json_str_dyn(q, &lrc) && lrc) {
			struct lyrics_doc check = { 0 };
			char *dst = managed_lrc_path(track_fname);

			if (dst && parse_lrc_text(lrc, &check) &&
			    check.count >= 3 &&
			    atomic_write_file(dst, lrc, strlen(lrc))) {
				*out_lines = check.count;
				ok = true;
			}
			g_free(dst);
			lyrics_free(&check);
			g_free(lrc);
			if (ok)
				break;
		}
		p += 14;
	}
	g_free(json);
	return ok;
}

static gboolean deliver_fetch(gpointer p)
{
	struct fetch_ctx *c = p;

	if (c->done)
		c->done(c->ok, c->track_fname, c->message, c->data);
	g_free(c->track_fname);
	g_free(c->title);
	g_free(c->message);
	g_free(c);
	return G_SOURCE_REMOVE;
}

static gpointer fetch_worker(gpointer p)
{
	struct fetch_ctx *c = p;
	char *clean = clean_title_query(c->title);
	char *src_url = lyrics_get_source(c->track_fname);
	char bvid[16] = { 0 };
	int page = 1;
	int lines = 0;
	int trans_lines = 0;
	bool bili_needs_cookie = false;
	const char *src_label = NULL;

	if (src_url) {
		if (extract_bvid_from_url(src_url, bvid, &page))
			c->ok = try_fetch_bili_sub_by_bvid(
				bvid, page, c->track_fname, &bili_needs_cookie);
		else
			c->ok = try_fetch_yt_sub_by_url(src_url,
							c->track_fname);
		if (c->ok)
			src_label = "视频字幕";
	} else {
		c->ok = try_fetch_bili_sub_by_search(clean, c->track_fname,
						     &bili_needs_cookie);
		if (c->ok)
			src_label = "视频字幕";
	}

	if (!c->ok && try_fetch_netease(clean, c->track_fname, &lines,
					&trans_lines)) {
		c->ok = true;
		src_label = trans_lines > 0 ? "网易云音乐·双语"
					    : "网易云音乐";
	}
	if (!c->ok && strcmp(clean, c->title) != 0 &&
	    try_fetch_netease(c->title, c->track_fname, &lines,
			      &trans_lines)) {
		c->ok = true;
		src_label = trans_lines > 0 ? "网易云音乐·双语"
					    : "网易云音乐";
	}
	if (!c->ok && try_fetch_lrclib(clean, c->track_fname, &lines)) {
		c->ok = true;
		src_label = "LRCLIB";
	}

	if (c->ok && trans_lines == 0) {
		int auto_tr = ensure_managed_lrc_bilingual(c->track_fname);

		if (auto_tr > 0) {
			trans_lines = auto_tr;
			src_label = "在线翻译·双语";
		}
	} else if (!c->ok) {
		int auto_tr = ensure_managed_lrc_bilingual(c->track_fname);

		if (auto_tr > 0) {
			c->ok = true;
			trans_lines = auto_tr;
			src_label = "现有歌词·已补翻译";
		}
	}

	if (c->ok) {
		if (lines > 0 && trans_lines > 0)
			c->message = g_strdup_printf(
				"已匹配双语歌词（%s，%d 句 / %d 译）",
				src_label ? src_label : "在线", lines,
				trans_lines);
		else if (lines > 0)
			c->message = g_strdup_printf(
				"已匹配同步歌词（%s，%d 句）",
				src_label ? src_label : "在线", lines);
		else if (trans_lines > 0)
			c->message = g_strdup_printf(
				"已补充双语翻译（%s，%d 句）",
				src_label ? src_label : "在线", trans_lines);
		else
			c->message = g_strdup_printf(
				"已匹配同步歌词（%s）",
				src_label ? src_label : "视频字幕");
	} else if (bili_needs_cookie) {
		c->message = g_strdup(
			"该 B 站视频含 CC 字幕，请先在设置中导入 B 站 "
			"cookies.txt 后重试，或手动导入 .lrc");
	} else {
		c->message = g_strdup(
			"未匹配到同步歌词（可能是纯音乐，或手动导入 .lrc）");
	}
	g_free(src_url);
	g_free(clean);
	g_idle_add(deliver_fetch, c);
	return NULL;
}

bool lyrics_fetch_online_async(const char *track_fname, const char *title,
			       lyrics_fetch_done_fn done, void *data)
{
	struct fetch_ctx *c;
	GThread *th;

	if (!track_fname || !title)
		return false;
	c = g_new0(struct fetch_ctx, 1);
	c->track_fname = g_strdup(track_fname);
	c->title = g_strdup(title);
	c->done = done;
	c->data = data;
	th = g_thread_try_new("lrc-fetch", fetch_worker, c, NULL);
	if (!th) {
		g_free(c->track_fname);
		g_free(c->title);
		g_free(c);
		return false;
	}
	g_thread_unref(th);
	return true;
}
