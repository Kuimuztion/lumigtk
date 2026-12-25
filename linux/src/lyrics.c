/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 轻量灵活同步歌词引擎（免本地模型，纯音乐友好）：
 * - 标准 .lrc 解析（支持多时间戳与 UTF-8 BOM）
 * - SRT/VTT 平台字幕宽松转 .lrc（不足 3 行安静跳过）
 * - 通过 curl 异步查询 LRCLIB 公开只读接口匹配同步歌词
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

void lyrics_free(struct lyrics_doc *doc)
{
	int i;

	if (!doc)
		return;
	for (i = 0; i < doc->count; ++i)
		g_free(doc->lines[i].text);
	g_free(doc->lines);
	doc->lines = NULL;
	doc->count = 0;
	doc->cap = 0;
}

static void doc_push(struct lyrics_doc *doc, int64_t ms, const char *text)
{
	if (!text || !*text)
		return;
	if (doc->count >= doc->cap) {
		int ncap = doc->cap ? doc->cap * 2 : 64;
		struct lyric_line *nl = g_realloc(
			doc->lines, (size_t)ncap * sizeof(*nl));

		doc->lines = nl;
		doc->cap = ncap;
	}
	doc->lines[doc->count].time_ms = ms;
	doc->lines[doc->count].text = g_strdup(text);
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
	guint i;

	if (!src)
		return false;
	if ((unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB &&
	    (unsigned char)src[2] == 0xBF)
		src += 3;
	lines = g_strsplit(src, "\n", -1);
	for (i = 0; lines[i]; ++i) {
		char *p = g_strstrip(lines[i]);
		int64_t tags[16];
		int ntags = 0;
		int k;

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
	qsort(out->lines, (size_t)out->count, sizeof(*out->lines), cmp_lines);
	return true;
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
	char *old_p = managed_lrc_path(old_fname);
	char *new_p = managed_lrc_path(new_fname);

	if (old_p && new_p && strcmp(old_p, new_p) != 0 &&
	    g_file_test(old_p, G_FILE_TEST_IS_REGULAR))
		g_rename(old_p, new_p);
	g_free(old_p);
	g_free(new_p);
}

void lyrics_on_delete(const char *track_fname)
{
	lyrics_clear(track_fname);
}

static bool parse_srt_ts(const char *s, int64_t *out_ms)
{
	int a = 0, b = 0, c = 0, ms = 0;

	if (sscanf(s, "%d:%d:%d,%d", &a, &b, &c, &ms) == 4 ||
	    sscanf(s, "%d:%d:%d.%d", &a, &b, &c, &ms) == 4) {
		if (a < 0 || b < 0 || c < 0 || ms < 0 || a > 999 || b > 59 ||
		    c > 59 || ms > 999)
			return false;
		*out_ms = ((int64_t)a * 3600LL + b * 60LL + c) * 1000LL + ms;
		return true;
	}
	if (sscanf(s, "%d:%d.%d", &b, &c, &ms) == 3 ||
	    sscanf(s, "%d:%d,%d", &b, &c, &ms) == 3) {
		if (b < 0 || c < 0 || ms < 0 || b > 999 || c > 59 || ms > 999)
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

bool lyrics_convert_srt_to_lrc(const char *srt_path, const char *track_fname)
{
	char *dst = managed_lrc_path(track_fname);
	char *content = NULL;
	gchar **lines;
	GString *out;
	int64_t cur_ms = -1;
	int written = 0;
	guint i;
	bool ok = false;

	if (!dst || g_file_test(dst, G_FILE_TEST_IS_REGULAR) || !srt_path ||
	    !read_file_bounded(srt_path, MAX_LYRICS_FILE_BYTES,
			       &content, NULL)) {
		g_free(dst);
		g_free(content);
		return false;
	}
	out = g_string_new(NULL);
	lines = g_strsplit(content, "\n", -1);
	for (i = 0; lines[i]; ++i) {
		char *p = g_strstrip(lines[i]);

		if (strstr(p, "-->")) {
			parse_srt_ts(p, &cur_ms);
			continue;
		}
		if (!*p) {
			cur_ms = -1;
			continue;
		}
		if (cur_ms >= 0) {
			char clean[512];
			char *s;

			strip_tags(p, clean, sizeof(clean));
			s = g_strstrip(clean);
			if (*s && strlen(s) <= 220) {
				g_string_append_printf(
					out, "[%02d:%02d.%02d]%s\n",
					(int)(cur_ms / 60000LL),
					(int)((cur_ms % 60000LL) / 1000LL),
					(int)((cur_ms % 1000LL) / 10LL), s);
				++written;
				cur_ms = -1;
			}
		}
	}
	g_strfreev(lines);
	g_free(content);
	if (written >= 3)
		ok = atomic_write_file(dst, out->str, out->len);
	g_string_free(out, TRUE);
	g_free(dst);
	return ok;
}

/* ---------- 异步 LRCLIB 在线同步歌词查询 ---------- */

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
		    ch == 0x300C) {
			++depth;
		} else if (ch == ')' || ch == ']' || ch == 0x3011 ||
			   ch == 0xFF09 || ch == 0x300D) {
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

static char *extract_json_synced_lyrics(const char *json)
{
	const char *p = json;

	while (p && (p = strstr(p, "\"syncedLyrics\"")) != NULL) {
		const char *q;
		GString *lrc;

		p += 14;
		while (*p == ' ' || *p == ':' || *p == '\t')
			++p;
		if (strncmp(p, "null", 4) == 0 || *p != '"')
			continue;
		++p;
		lrc = g_string_new(NULL);
		for (q = p; *q && *q != '"'; ++q) {
			if (*q == '\\' && q[1]) {
				++q;
				if (*q == 'n')
					g_string_append_c(lrc, '\n');
				else if (*q == 'r')
					continue;
				else if (*q == 't')
					g_string_append_c(lrc, '\t');
				else if (*q == '"' || *q == '\\' || *q == '/')
					g_string_append_c(lrc, *q);
				else if (*q == 'u' &&
					 isxdigit((unsigned char)q[1]) &&
					 isxdigit((unsigned char)q[2]) &&
					 isxdigit((unsigned char)q[3]) &&
					 isxdigit((unsigned char)q[4])) {
					char hex[5];
					gunichar u;

					memcpy(hex, q + 1, 4);
					hex[4] = '\0';
					u = (gunichar)strtoul(hex, NULL, 16);
					/* 跳过无效 Unicode 代理码点，防止非法 UTF-8 触发 Pango 断言 */
					if (g_unichar_validate(u))
						g_string_append_unichar(lrc, u);
					q += 4;
				}
			} else {
				g_string_append_c(lrc, *q);
			}
		}
		if (lrc->len > 10)
			return g_string_free(lrc, FALSE);
		g_string_free(lrc, TRUE);
		p = q;
	}
	return NULL;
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
	char *esc = g_uri_escape_string(clean, NULL, FALSE);
	char *url = g_strdup_printf("https://lrclib.net/api/search?q=%s", esc);
	const char *argv[] = {
		"curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https",
		"--max-redirs", "3", "--max-filesize", "2097152",
		"--max-time", "12",
		"-A", "LumiGTK/" APP_VERSION " (https://github.com/Kuimuztion/lumigtk)",
		"--", url, NULL,
	};
	char *out = NULL;
	char *err = NULL;
	char *lrc = NULL;
	struct lyrics_doc check = { 0 };

	if (!run_command(argv, &out, &err) || !out || !*out) {
		c->message = g_strdup("在线歌词接口暂不可用（可手动导入 .lrc）");
		goto done;
	}
	lrc = extract_json_synced_lyrics(out);
	if (!lrc || !parse_lrc_text(lrc, &check)) {
		c->message = g_strdup(
			"未匹配到同步歌词（可能是纯音乐，或手动导入 .lrc）");
		goto done;
	}
	{
		char *dst = managed_lrc_path(c->track_fname);

		if (dst && atomic_write_file(dst, lrc, strlen(lrc))) {
			c->ok = true;
			c->message = g_strdup_printf(
				"已在线匹配同步歌词（%d 句）", check.count);
		} else {
			c->message = g_strdup("保存歌词文件失败");
		}
		g_free(dst);
	}
done:
	lyrics_free(&check);
	g_free(lrc);
	g_free(out);
	g_free(err);
	g_free(url);
	g_free(esc);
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
