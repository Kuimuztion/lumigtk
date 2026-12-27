/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 曲目自定义标签（tags.tsv）与纯本地听歌统计（stats.tsv）模块。
 * 所有持久化采用原子写替换，零网络上报。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

#include "win_meta.h"

#define TAGS_HEADER	"# lumigtk-tags v1"
#define STATS_HEADER	"# lumigtk-stats v1"

struct tag_rec {
	wchar_t	fname[WIN_PATH_CAP];
	wchar_t	tags[WIN_META_MAX_TAGS_TEXT];
};

struct tag_table {
	struct tag_rec	*items;
	int		count;
	int		cap;
};

struct stat_table {
	struct win_track_stat	*items;
	int			count;
	int			cap;
};

static CRITICAL_SECTION g_meta_cs;
static INIT_ONCE g_meta_once = INIT_ONCE_STATIC_INIT;
static struct tag_table g_tags_cache;
static bool g_tags_loaded;
static struct stat_table g_stats_cache;
static bool g_stats_loaded;

static BOOL CALLBACK init_meta_cs(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	(void)once;
	(void)param;
	(void)ctx;
	InitializeCriticalSection(&g_meta_cs);
	return TRUE;
}

static void lock_meta(void)
{
	InitOnceExecuteOnce(&g_meta_once, init_meta_cs, NULL, NULL);
	EnterCriticalSection(&g_meta_cs);
}

static void unlock_meta(void)
{
	LeaveCriticalSection(&g_meta_cs);
}

static bool meta_file_path(const wchar_t *name, wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	return win_swprintf(out, cap, L"%ls\\%ls", base, name) > 0;
}

/* 清洗并规范化标签列表：支持英文逗号、中文逗号、顿号分隔，最多 8 个去重标签 */
static void normalize_tags(const wchar_t *raw, wchar_t *out, size_t cap)
{
	wchar_t tokens[8][48];
	int tcnt = 0;
	const wchar_t *p = raw ? raw : L"";
	int i;

	out[0] = L'\0';
	while (*p && tcnt < 8) {
		wchar_t cur[48];
		size_t len = 0;
		bool dup = false;

		while (*p == L',' || *p == L'，' || *p == L'、' ||
		       *p == L' ' || *p == L'\t' || *p == L'#')
			++p;
		while (*p && *p != L',' && *p != L'，' && *p != L'、' &&
		       *p != L'\r' && *p != L'\n' && *p != L'\t') {
			if (len + 1 < 48 && *p >= 0x20)
				cur[len++] = *p;
			++p;
		}
		while (len > 0 && cur[len - 1] == L' ')
			--len;
		cur[len] = L'\0';
		if (len == 0)
			continue;
		for (i = 0; i < tcnt; ++i) {
			if (_wcsicmp(tokens[i], cur) == 0) {
				dup = true;
				break;
			}
		}
		if (!dup) {
			win_swprintf(tokens[tcnt], 48, L"%ls", cur);
			++tcnt;
		}
	}
	for (i = 0; i < tcnt; ++i) {
		size_t used = wcslen(out);

		if (i > 0 && used + 1 < cap) {
			out[used++] = L',';
			out[used] = L'\0';
		}
		if (used + 1 < cap)
			win_swprintf(out + used, cap - used, L"%ls", tokens[i]);
	}
}

static void tags_free(struct tag_table *t)
{
	free(t->items);
	memset(t, 0, sizeof(*t));
}

static int tags_find(const struct tag_table *t, const wchar_t *fname)
{
	int i;

	for (i = 0; i < t->count; ++i) {
		if (_wcsicmp(t->items[i].fname, fname) == 0)
			return i;
	}
	return -1;
}

static void tags_upsert(struct tag_table *t, const wchar_t *fname,
			const wchar_t *norm_tags)
{
	int idx = tags_find(t, fname);

	if (!norm_tags || !*norm_tags) {
		if (idx >= 0) {
			if (idx + 1 < t->count)
				memmove(&t->items[idx], &t->items[idx + 1],
					(size_t)(t->count - idx - 1) *
					sizeof(*t->items));
			--t->count;
		}
		return;
	}
	if (idx >= 0) {
		win_swprintf(t->items[idx].tags, WIN_META_MAX_TAGS_TEXT,
			     L"%ls", norm_tags);
		return;
	}
	if (t->count >= t->cap) {
		int ncap = t->cap ? t->cap * 2 : 32;
		struct tag_rec *ni = realloc(t->items,
					     (size_t)ncap * sizeof(*ni));

		if (!ni)
			return;
		t->items = ni;
		t->cap = ncap;
	}
	memset(&t->items[t->count], 0, sizeof(t->items[t->count]));
	win_swprintf(t->items[t->count].fname, WIN_PATH_CAP, L"%ls", fname);
	win_swprintf(t->items[t->count].tags, WIN_META_MAX_TAGS_TEXT,
		     L"%ls", norm_tags);
	++t->count;
}

static void tags_load_locked(struct tag_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	char line[WIN_PATH_CAP * 4 + 1024];
	FILE *fp;

	memset(t, 0, sizeof(*t));
	if (!meta_file_path(L"tags.tsv", path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *tab;
		size_t len = strlen(line);
		wchar_t *wf;
		wchar_t *wt;
		wchar_t norm[WIN_META_MAX_TAGS_TEXT];

		while (len > 0 && (line[len - 1] == '\n' ||
				   line[len - 1] == '\r'))
			line[--len] = '\0';
		if (!line[0] || line[0] == '#')
			continue;
		tab = strchr(line, '\t');
		if (!tab || !tab[1])
			continue;
		*tab++ = '\0';
		wf = win_utf8_to_wide(line);
		wt = win_utf8_to_wide(tab);
		if (wf && *wf && wt && *wt) {
			normalize_tags(wt, norm, WIN_META_MAX_TAGS_TEXT);
			tags_upsert(t, wf, norm);
		}
		free(wf);
		free(wt);
	}
	fclose(fp);
}

static bool tags_save_locked(const struct tag_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!meta_file_path(L"tags.tsv", path, WIN_PATH_CAP))
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;
	fprintf(fp, "%s\n", TAGS_HEADER);
	for (i = 0; i < t->count; ++i) {
		char *uf = win_wide_to_utf8(t->items[i].fname);
		char *ut = win_wide_to_utf8(t->items[i].tags);

		if (uf && *uf && ut && *ut)
			fprintf(fp, "%s\t%s\n", uf, ut);
		free(uf);
		free(ut);
	}
	return win_atomic_fclose_replace(fp, tmp, path);
}

static void tags_ensure_loaded_locked(void)
{
	if (g_tags_loaded)
		return;
	tags_load_locked(&g_tags_cache);
	g_tags_loaded = true;
}

bool win_meta_get_tags(const wchar_t *track_fname, wchar_t *out, size_t cap)
{
	int idx;
	bool ok = false;

	if (!out || cap == 0)
		return false;
	out[0] = L'\0';
	if (!track_fname || !*track_fname)
		return false;
	lock_meta();
	tags_ensure_loaded_locked();
	idx = tags_find(&g_tags_cache, track_fname);
	if (idx >= 0) {
		win_swprintf(out, cap, L"%ls", g_tags_cache.items[idx].tags);
		ok = true;
	}
	unlock_meta();
	return ok;
}

bool win_meta_set_tags(const wchar_t *track_fname, const wchar_t *tags_csv)
{
	wchar_t norm[WIN_META_MAX_TAGS_TEXT];
	bool ok;

	if (!track_fname || !*track_fname)
		return false;
	normalize_tags(tags_csv, norm, WIN_META_MAX_TAGS_TEXT);
	lock_meta();
	tags_ensure_loaded_locked();
	tags_upsert(&g_tags_cache, track_fname, norm);
	ok = tags_save_locked(&g_tags_cache);
	unlock_meta();
	return ok;
}

bool win_meta_track_has_tag(const wchar_t *track_fname, const wchar_t *tag)
{
	wchar_t buf[WIN_META_MAX_TAGS_TEXT];
	const wchar_t *p;

	if (!tag || !*tag)
		return true;
	if (!win_meta_get_tags(track_fname, buf, WIN_META_MAX_TAGS_TEXT))
		return false;
	p = buf;
	while (*p) {
		const wchar_t *comma = wcschr(p, L',');
		size_t len = comma ? (size_t)(comma - p) : wcslen(p);

		if (len == wcslen(tag) && _wcsnicmp(p, tag, len) == 0)
			return true;
		if (!comma)
			break;
		p = comma + 1;
	}
	return false;
}

void win_meta_list_all_tags(wchar_t ***out_tags, int *out_cnt)
{
	wchar_t **res = NULL;
	int cnt = 0;
	int i;

	*out_tags = NULL;
	*out_cnt = 0;
	lock_meta();
	tags_ensure_loaded_locked();
	res = calloc(WIN_META_MAX_UNIQUE, sizeof(*res));
	if (res) {
		for (i = 0; i < g_tags_cache.count && cnt < WIN_META_MAX_UNIQUE;
		     ++i) {
			const wchar_t *p = g_tags_cache.items[i].tags;

			while (*p && cnt < WIN_META_MAX_UNIQUE) {
				const wchar_t *c = wcschr(p, L',');
				size_t len = c ? (size_t)(c - p) : wcslen(p);
				bool dup = false;
				int j;

				for (j = 0; j < cnt; ++j) {
					if (wcslen(res[j]) == len &&
					    _wcsnicmp(res[j], p, len) == 0) {
						dup = true;
						break;
					}
				}
				if (!dup && len > 0) {
					wchar_t *s = malloc((len + 1) *
							    sizeof(*s));

					if (s) {
						wmemcpy(s, p, len);
						s[len] = L'\0';
						res[cnt++] = s;
					}
				}
				if (!c)
					break;
				p = c + 1;
			}
		}
	}
	unlock_meta();
	*out_tags = res;
	*out_cnt = cnt;
}

void win_meta_free_tags(wchar_t **tags, int count)
{
	int i;

	if (!tags)
		return;
	for (i = 0; i < count; ++i)
		free(tags[i]);
	free(tags);
}

/* ---------- 本地听歌统计（stats.tsv） ---------- */

static void stats_free(struct stat_table *t)
{
	free(t->items);
	memset(t, 0, sizeof(*t));
}

static int stats_find(const struct stat_table *t, const wchar_t *fname)
{
	int i;

	for (i = 0; i < t->count; ++i) {
		if (_wcsicmp(t->items[i].fname, fname) == 0)
			return i;
	}
	return -1;
}

static struct win_track_stat *stats_upsert(struct stat_table *t,
					   const wchar_t *fname)
{
	int idx = stats_find(t, fname);

	if (idx >= 0)
		return &t->items[idx];
	if (t->count >= t->cap) {
		int ncap = t->cap ? t->cap * 2 : 32;
		struct win_track_stat *ni = realloc(
			t->items, (size_t)ncap * sizeof(*ni));

		if (!ni)
			return NULL;
		t->items = ni;
		t->cap = ncap;
	}
	memset(&t->items[t->count], 0, sizeof(t->items[t->count]));
	win_swprintf(t->items[t->count].fname, WIN_PATH_CAP, L"%ls", fname);
	return &t->items[t->count++];
}

static void stats_load_locked(struct stat_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	char line[WIN_PATH_CAP * 4 + 128];
	FILE *fp;

	memset(t, 0, sizeof(*t));
	if (!meta_file_path(L"stats.tsv", path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *t1;
		char *t2;
		char *t3;
		size_t len = strlen(line);
		wchar_t *wf;
		struct win_track_stat *st;

		while (len > 0 && (line[len - 1] == '\n' ||
				   line[len - 1] == '\r'))
			line[--len] = '\0';
		if (!line[0] || line[0] == '#')
			continue;
		t1 = strchr(line, '\t');
		if (!t1)
			continue;
		*t1++ = '\0';
		t2 = strchr(t1, '\t');
		if (!t2)
			continue;
		*t2++ = '\0';
		t3 = strchr(t2, '\t');
		if (t3)
			*t3++ = '\0';
		wf = win_utf8_to_wide(line);
		if (wf && *wf) {
			st = stats_upsert(t, wf);
			if (st) {
				st->play_count = (uint32_t)strtoul(t1, NULL,
								   10);
				st->listen_sec = (uint64_t)strtoull(t2, NULL,
								    10);
				st->last_played_epoch = t3
					? (int64_t)strtoll(t3, NULL, 10) : 0;
			}
		}
		free(wf);
	}
	fclose(fp);
}

static bool stats_save_locked(const struct stat_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!meta_file_path(L"stats.tsv", path, WIN_PATH_CAP))
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;
	fprintf(fp, "%s\n", STATS_HEADER);
	for (i = 0; i < t->count; ++i) {
		char *uf = win_wide_to_utf8(t->items[i].fname);

		if (uf && *uf) {
			fprintf(fp, "%s\t%u\t%llu\t%lld\n", uf,
				t->items[i].play_count,
				(unsigned long long)t->items[i].listen_sec,
				(long long)t->items[i].last_played_epoch);
		}
		free(uf);
	}
	return win_atomic_fclose_replace(fp, tmp, path);
}

static void stats_ensure_loaded_locked(void)
{
	if (g_stats_loaded)
		return;
	stats_load_locked(&g_stats_cache);
	g_stats_loaded = true;
}

void win_meta_reload_cache(void)
{
	lock_meta();
	tags_free(&g_tags_cache);
	g_tags_loaded = false;
	stats_free(&g_stats_cache);
	g_stats_loaded = false;
	unlock_meta();
}

bool win_meta_get_track_stat(const wchar_t *track_fname,
			     uint32_t *out_plays,
			     int64_t *out_last_epoch)
{
	int idx;
	bool ok = false;

	if (out_plays)
		*out_plays = 0;
	if (out_last_epoch)
		*out_last_epoch = 0;
	if (!track_fname || !*track_fname)
		return false;
	lock_meta();
	stats_ensure_loaded_locked();
	idx = stats_find(&g_stats_cache, track_fname);
	if (idx >= 0) {
		if (out_plays)
			*out_plays = g_stats_cache.items[idx].play_count;
		if (out_last_epoch)
			*out_last_epoch =
				g_stats_cache.items[idx].last_played_epoch;
		ok = true;
	}
	unlock_meta();
	return ok;
}

void win_meta_record_play(const wchar_t *track_fname, bool add_play,
			  uint32_t add_sec)
{
	struct win_track_stat *st;

	if (!track_fname || !*track_fname || (!add_play && add_sec == 0))
		return;
	lock_meta();
	stats_ensure_loaded_locked();
	st = stats_upsert(&g_stats_cache, track_fname);
	if (st) {
		if (add_play)
			++st->play_count;
		st->listen_sec += add_sec;
		st->last_played_epoch = (int64_t)time(NULL);
		stats_save_locked(&g_stats_cache);
	}
	unlock_meta();
}

static int cmp_stat_desc(const void *a, const void *b)
{
	const struct win_track_stat *sa = a;
	const struct win_track_stat *sb = b;

	if (sa->play_count != sb->play_count)
		return sb->play_count > sa->play_count ? 1 : -1;
	if (sa->listen_sec != sb->listen_sec)
		return sb->listen_sec > sa->listen_sec ? 1 : -1;
	return 0;
}

void win_meta_get_summary(struct win_stats_summary *out)
{
	struct stat_table t;
	int i;

	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	lock_meta();
	stats_load_locked(&t);
	out->tracked_songs = t.count;
	for (i = 0; i < t.count; ++i) {
		out->total_plays += t.items[i].play_count;
		out->total_listen_sec += t.items[i].listen_sec;
	}
	if (t.count > 1)
		qsort(t.items, (size_t)t.count, sizeof(*t.items),
		      cmp_stat_desc);
	out->top_count = t.count < 10 ? t.count : 10;
	for (i = 0; i < out->top_count; ++i)
		out->top[i] = t.items[i];
	stats_free(&t);
	unlock_meta();
}

void win_meta_on_rename(const wchar_t *old_fname, const wchar_t *new_fname)
{
	int idx;

	if (!old_fname || !*old_fname || !new_fname || !*new_fname)
		return;
	lock_meta();
	tags_ensure_loaded_locked();
	idx = tags_find(&g_tags_cache, old_fname);
	if (idx >= 0) {
		wchar_t saved[WIN_META_MAX_TAGS_TEXT];

		win_swprintf(saved, WIN_META_MAX_TAGS_TEXT, L"%ls",
			     g_tags_cache.items[idx].tags);
		tags_upsert(&g_tags_cache, old_fname, L"");
		tags_upsert(&g_tags_cache, new_fname, saved);
		tags_save_locked(&g_tags_cache);
	}

	stats_ensure_loaded_locked();
	idx = stats_find(&g_stats_cache, old_fname);
	if (idx >= 0) {
		win_swprintf(g_stats_cache.items[idx].fname, WIN_PATH_CAP,
			     L"%ls", new_fname);
		stats_save_locked(&g_stats_cache);
	}
	unlock_meta();
}

void win_meta_on_delete(const wchar_t *track_fname)
{
	int idx;

	if (!track_fname || !*track_fname)
		return;
	lock_meta();
	tags_ensure_loaded_locked();
	if (tags_find(&g_tags_cache, track_fname) >= 0) {
		tags_upsert(&g_tags_cache, track_fname, L"");
		tags_save_locked(&g_tags_cache);
	}

	stats_ensure_loaded_locked();
	idx = stats_find(&g_stats_cache, track_fname);
	if (idx >= 0) {
		if (idx + 1 < g_stats_cache.count)
			memmove(&g_stats_cache.items[idx],
				&g_stats_cache.items[idx + 1],
				(size_t)(g_stats_cache.count - idx - 1) *
				sizeof(*g_stats_cache.items));
		--g_stats_cache.count;
		stats_save_locked(&g_stats_cache);
	}
	unlock_meta();
}

int win_meta_merge_tags_tsv(const char *tsv_utf8)
{
	const char *p = tsv_utf8;
	int added = 0;

	if (!p || !*p)
		return 0;
	lock_meta();
	tags_ensure_loaded_locked();
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		char line[WIN_PATH_CAP * 2];

		if (len > 0 && len < sizeof(line)) {
			char *tab;

			memcpy(line, p, len);
			line[len] = '\0';
			while (len > 0 && line[len - 1] == '\r')
				line[--len] = '\0';
			if (line[0] && line[0] != '#') {
				tab = strchr(line, '\t');
				if (tab && tab[1]) {
					wchar_t *wf;
					wchar_t *wt;
					wchar_t norm[WIN_META_MAX_TAGS_TEXT];

					*tab++ = '\0';
					wf = win_utf8_to_wide(line);
					wt = win_utf8_to_wide(tab);
					if (wf && win_is_safe_basename(wf) &&
					    wt && *wt &&
					    tags_find(&g_tags_cache, wf) < 0) {
						normalize_tags(
							wt, norm,
							WIN_META_MAX_TAGS_TEXT);
						if (norm[0]) {
							tags_upsert(
								&g_tags_cache,
								wf, norm);
							++added;
						}
					}
					free(wf);
					free(wt);
				}
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	if (added > 0)
		tags_save_locked(&g_tags_cache);
	unlock_meta();
	return added;
}
