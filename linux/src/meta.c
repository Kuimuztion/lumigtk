/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 端曲目自定义标签（tags.tsv）与纯本地听歌统计（stats.tsv）模块。
 */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "common.h"
#include "meta.h"

static GMutex meta_lock;
static GHashTable *tags_cache;
static GHashTable *stats_cache;

static char *meta_path(const char *name)
{
	char *cfg = config_dir();
	char *p = g_build_filename(cfg, name, NULL);

	g_free(cfg);
	return p;
}

static char *normalize_tags(const char *raw)
{
	GPtrArray *toks = g_ptr_array_new_with_free_func(g_free);
	GString *out = g_string_new("");
	char *copy;
	char *p;
	guint i;

	if (!raw || !*raw) {
		g_ptr_array_unref(toks);
		return g_string_free(out, FALSE);
	}
	/* 统一中文逗号/顿号为空格分隔前的英文逗号 */
	copy = g_strdup(raw);
	{
		GString *norm = g_string_new("");

		for (p = copy; *p; ) {
			if (strncmp(p, "，", 3) == 0 ||
			    strncmp(p, "、", 3) == 0) {
				g_string_append_c(norm, ',');
				p += 3;
			} else if (*p == '\t' || *p == '\r' || *p == '\n') {
				g_string_append_c(norm, ',');
				++p;
			} else {
				g_string_append_c(norm, *p++);
			}
		}
		g_free(copy);
		copy = g_string_free(norm, FALSE);
	}
	{
		gchar **parts = g_strsplit(copy, ",", -1);

		for (i = 0; parts[i] && toks->len < 8; ++i) {
			char *s = g_strstrip(parts[i]);
			bool dup = false;
			guint j;

			while (*s == '#' || *s == ' ')
				++s;
			if (!*s)
				continue;
			for (j = 0; j < toks->len; ++j) {
				if (g_ascii_strcasecmp(
					    g_ptr_array_index(toks, j),
					    s) == 0) {
					dup = true;
					break;
				}
			}
			if (!dup)
				g_ptr_array_add(toks, g_strdup(s));
		}
		g_strfreev(parts);
	}
	g_free(copy);

	for (i = 0; i < toks->len; ++i) {
		if (i > 0)
			g_string_append_c(out, ',');
		g_string_append(out, g_ptr_array_index(toks, i));
	}
	g_ptr_array_unref(toks);
	return g_string_free(out, FALSE);
}

static GHashTable *load_tags_locked(void)
{
	GHashTable *map = g_hash_table_new_full(g_str_hash, g_str_equal,
						g_free, g_free);
	char *p = meta_path("tags.tsv");
	char *content = NULL;

	if (read_file_bounded(p, 2U * 1024U * 1024U, &content, NULL) &&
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
				char *nt = normalize_tags(cols[1]);

				if (nt[0])
					g_hash_table_replace(
						map, g_strdup(cols[0]), nt);
				else
					g_free(nt);
			}
			g_strfreev(cols);
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
	return map;
}

static bool save_tags_locked(GHashTable *map)
{
	GString *buf = g_string_new("# lumigtk-tags v1\n");
	GHashTableIter it;
	gpointer k, v;
	char *p = meta_path("tags.tsv");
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

static void tags_ensure_loaded_locked(void)
{
	if (!tags_cache)
		tags_cache = load_tags_locked();
}

char *meta_get_tags(const char *track_fname)
{
	const char *val;
	char *res = NULL;

	if (!track_fname || !*track_fname)
		return g_strdup("");
	g_mutex_lock(&meta_lock);
	tags_ensure_loaded_locked();
	val = g_hash_table_lookup(tags_cache, track_fname);
	res = g_strdup(val ? val : "");
	g_mutex_unlock(&meta_lock);
	return res;
}

bool meta_set_tags(const char *track_fname, const char *tags_csv)
{
	char *norm;
	bool ok;

	if (!track_fname || !*track_fname)
		return false;
	norm = normalize_tags(tags_csv);
	g_mutex_lock(&meta_lock);
	tags_ensure_loaded_locked();
	if (norm[0])
		g_hash_table_replace(tags_cache, g_strdup(track_fname), norm);
	else {
		g_hash_table_remove(tags_cache, track_fname);
		g_free(norm);
	}
	ok = save_tags_locked(tags_cache);
	g_mutex_unlock(&meta_lock);
	return ok;
}

bool meta_track_has_tag(const char *track_fname, const char *tag)
{
	char *tags;
	gchar **parts;
	guint i;
	bool hit = false;

	if (!tag || !*tag)
		return true;
	tags = meta_get_tags(track_fname);
	if (!tags || !*tags) {
		g_free(tags);
		return false;
	}
	parts = g_strsplit(tags, ",", -1);
	for (i = 0; parts[i]; ++i) {
		if (g_ascii_strcasecmp(parts[i], tag) == 0) {
			hit = true;
			break;
		}
	}
	g_strfreev(parts);
	g_free(tags);
	return hit;
}

static void stat_rec_free(gpointer p)
{
	struct track_stat_rec *r = p;

	if (!r)
		return;
	g_free(r->fname);
	g_free(r);
}

static GHashTable *load_stats_locked(void)
{
	GHashTable *map = g_hash_table_new_full(g_str_hash, g_str_equal,
						g_free, stat_rec_free);
	char *p = meta_path("stats.tsv");
	char *content = NULL;

	if (read_file_bounded(p, 2U * 1024U * 1024U, &content, NULL) &&
	    content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		guint i;

		for (i = 0; lines[i]; ++i) {
			gchar **cols;

			if (!lines[i][0] || lines[i][0] == '#')
				continue;
			cols = g_strsplit(lines[i], "\t", 4);
			if (g_strv_length(cols) >= 3 && cols[0][0]) {
				struct track_stat_rec *r =
					g_new0(struct track_stat_rec, 1);

				r->fname = g_strdup(cols[0]);
				r->play_count = (uint32_t)strtoul(cols[1],
								  NULL, 10);
				r->listen_sec = (uint64_t)strtoull(cols[2],
								   NULL, 10);
				r->last_played_epoch =
					g_strv_length(cols) >= 4
					? (int64_t)strtoll(cols[3], NULL, 10)
					: 0;
				g_hash_table_replace(map, g_strdup(cols[0]), r);
			}
			g_strfreev(cols);
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
	return map;
}

static void save_stats_locked(GHashTable *map)
{
	GString *buf = g_string_new("# lumigtk-stats v1\n");
	GHashTableIter it;
	gpointer k, v;
	char *p = meta_path("stats.tsv");

	g_hash_table_iter_init(&it, map);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		const struct track_stat_rec *r = v;

		if (r && r->fname && *r->fname) {
			g_string_append_printf(
				buf, "%s\t%u\t%llu\t%lld\n", r->fname,
				r->play_count,
				(unsigned long long)r->listen_sec,
				(long long)r->last_played_epoch);
		}
	}
	atomic_write_file(p, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(p);
}

static void stats_ensure_loaded_locked(void)
{
	if (!stats_cache)
		stats_cache = load_stats_locked();
}

void meta_reload_cache(void)
{
	g_mutex_lock(&meta_lock);
	g_clear_pointer(&tags_cache, g_hash_table_unref);
	g_clear_pointer(&stats_cache, g_hash_table_unref);
	g_mutex_unlock(&meta_lock);
}

bool meta_get_track_stat(const char *track_fname, uint32_t *out_plays,
			 int64_t *out_last_epoch)
{
	const struct track_stat_rec *r;
	bool ok = false;

	if (out_plays)
		*out_plays = 0;
	if (out_last_epoch)
		*out_last_epoch = 0;
	if (!track_fname || !*track_fname)
		return false;
	g_mutex_lock(&meta_lock);
	stats_ensure_loaded_locked();
	r = g_hash_table_lookup(stats_cache, track_fname);
	if (r) {
		if (out_plays)
			*out_plays = r->play_count;
		if (out_last_epoch)
			*out_last_epoch = r->last_played_epoch;
		ok = true;
	}
	g_mutex_unlock(&meta_lock);
	return ok;
}

void meta_record_play(const char *track_fname, bool add_play, uint32_t add_sec)
{
	struct track_stat_rec *r;

	if (!track_fname || !*track_fname || (!add_play && add_sec == 0))
		return;
	g_mutex_lock(&meta_lock);
	stats_ensure_loaded_locked();
	r = g_hash_table_lookup(stats_cache, track_fname);
	if (!r) {
		r = g_new0(struct track_stat_rec, 1);
		r->fname = g_strdup(track_fname);
		g_hash_table_replace(stats_cache, g_strdup(track_fname), r);
	}
	if (add_play)
		++r->play_count;
	r->listen_sec += add_sec;
	r->last_played_epoch = (int64_t)time(NULL);
	save_stats_locked(stats_cache);
	g_mutex_unlock(&meta_lock);
}

static gint cmp_stat_ptr(gconstpointer a, gconstpointer b)
{
	const struct track_stat_rec *sa = *(const struct track_stat_rec *const *)a;
	const struct track_stat_rec *sb = *(const struct track_stat_rec *const *)b;

	if (sa->play_count != sb->play_count)
		return sb->play_count > sa->play_count ? 1 : -1;
	if (sa->listen_sec != sb->listen_sec)
		return sb->listen_sec > sa->listen_sec ? 1 : -1;
	return 0;
}

void meta_get_summary(struct stats_summary *out)
{
	GHashTable *map;
	GPtrArray *arr;
	GHashTableIter it;
	gpointer k, v;
	guint i;

	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	g_mutex_lock(&meta_lock);
	map = load_stats_locked();
	arr = g_ptr_array_new();
	g_hash_table_iter_init(&it, map);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		struct track_stat_rec *r = v;

		out->total_plays += r->play_count;
		out->total_listen_sec += r->listen_sec;
		++out->tracked_songs;
		g_ptr_array_add(arr, r);
	}
	g_ptr_array_sort(arr, cmp_stat_ptr);
	out->top_count = (int)(arr->len < 10 ? arr->len : 10);
	for (i = 0; i < (guint)out->top_count; ++i) {
		const struct track_stat_rec *r = g_ptr_array_index(arr, i);

		out->top[i].fname = g_strdup(r->fname);
		out->top[i].play_count = r->play_count;
		out->top[i].listen_sec = r->listen_sec;
		out->top[i].last_played_epoch = r->last_played_epoch;
	}
	g_ptr_array_unref(arr);
	g_hash_table_unref(map);
	g_mutex_unlock(&meta_lock);
}

void meta_free_summary(struct stats_summary *s)
{
	int i;

	if (!s)
		return;
	for (i = 0; i < s->top_count; ++i)
		g_clear_pointer(&s->top[i].fname, g_free);
	s->top_count = 0;
}

void meta_on_rename(const char *old_fname, const char *new_fname)
{
	const char *tv;
	struct track_stat_rec *sr;

	if (!old_fname || !*old_fname || !new_fname || !*new_fname)
		return;
	g_mutex_lock(&meta_lock);
	tags_ensure_loaded_locked();
	tv = g_hash_table_lookup(tags_cache, old_fname);
	if (tv) {
		char *cp = g_strdup(tv);

		g_hash_table_remove(tags_cache, old_fname);
		g_hash_table_replace(tags_cache, g_strdup(new_fname), cp);
		save_tags_locked(tags_cache);
	}

	stats_ensure_loaded_locked();
	sr = g_hash_table_lookup(stats_cache, old_fname);
	if (sr) {
		struct track_stat_rec *cp = g_new0(struct track_stat_rec, 1);

		cp->fname = g_strdup(new_fname);
		cp->play_count = sr->play_count;
		cp->listen_sec = sr->listen_sec;
		cp->last_played_epoch = sr->last_played_epoch;
		g_hash_table_remove(stats_cache, old_fname);
		g_hash_table_replace(stats_cache, g_strdup(new_fname), cp);
		save_stats_locked(stats_cache);
	}
	g_mutex_unlock(&meta_lock);
}

void meta_on_delete(const char *track_fname)
{
	if (!track_fname || !*track_fname)
		return;
	g_mutex_lock(&meta_lock);
	tags_ensure_loaded_locked();
	if (g_hash_table_remove(tags_cache, track_fname))
		save_tags_locked(tags_cache);

	stats_ensure_loaded_locked();
	if (g_hash_table_remove(stats_cache, track_fname))
		save_stats_locked(stats_cache);
	g_mutex_unlock(&meta_lock);
}

int meta_merge_tags_tsv(const char *tsv_utf8)
{
	gchar **lines;
	guint i;
	int added = 0;

	if (!tsv_utf8 || !*tsv_utf8)
		return 0;
	g_mutex_lock(&meta_lock);
	tags_ensure_loaded_locked();
	lines = g_strsplit(tsv_utf8, "\n", -1);
	for (i = 0; lines[i]; ++i) {
		gchar **cols;

		if (!lines[i][0] || lines[i][0] == '#')
			continue;
		cols = g_strsplit(lines[i], "\t", 2);
		if (g_strv_length(cols) == 2 && is_safe_basename(cols[0]) &&
		    !g_hash_table_contains(tags_cache, cols[0])) {
			char *nt = normalize_tags(cols[1]);

			if (nt[0]) {
				g_hash_table_replace(tags_cache,
						     g_strdup(cols[0]), nt);
				++added;
			} else {
				g_free(nt);
			}
		}
		g_strfreev(cols);
	}
	g_strfreev(lines);
	if (added > 0)
		save_tags_locked(tags_cache);
	g_mutex_unlock(&meta_lock);
	return added;
}
