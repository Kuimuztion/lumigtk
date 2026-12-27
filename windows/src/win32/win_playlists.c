/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 自定义歌单持久化管理模块：
 * - 数据保存于 %LOCALAPPDATA%\lumigtk\playlists.tsv（UTF-8 TSV，跨升级保留）
 * - 歌单封面独立保存于 %LOCALAPPDATA%\lumigtk\playlists\，不依赖原图路径
 * - 曲目重命名、删除或音频优化改后缀时自动同步更新所有歌单记录
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_covers.h"
#include "win_playlists.h"

#define PLAYLISTS_HEADER	"# lumigtk-playlists v1"
#define PL_COVER_MAX_DIM	1024

bool win_playlists_dir(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	n = win_swprintf(out, cap, L"%ls\\playlists", base);
	if (n <= 0 || (size_t)n >= cap)
		return false;
	return win_ensure_dir(out);
}

static bool playlists_tsv_path(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	n = win_swprintf(out, cap, L"%ls\\playlists.tsv", base);
	return n > 0 && (size_t)n < cap;
}

static void sanitize_field(wchar_t *dst, size_t cap, const wchar_t *src)
{
	size_t w = 0;

	if (!dst || cap == 0)
		return;
	if (!src) {
		dst[0] = L'\0';
		return;
	}
	while (*src == L' ' || *src == L'\t')
		++src;
	while (*src && w + 1 < cap) {
		wchar_t c = *src++;

		if (c == L'\t' || c == L'\r' || c == L'\n')
			c = L' ';
		dst[w++] = c;
	}
	while (w > 0 && dst[w - 1] == L' ')
		--w;
	dst[w] = L'\0';
}

static void playlist_free_one(struct win_playlist *pl)
{
	if (!pl)
		return;
	free(pl->tracks);
	memset(pl, 0, sizeof(*pl));
}

void win_playlists_free(struct win_playlist_store *store)
{
	int i;

	if (!store)
		return;
	for (i = 0; i < store->count; ++i)
		playlist_free_one(&store->items[i]);
	free(store->items);
	memset(store, 0, sizeof(*store));
}

static int store_find_id(const struct win_playlist_store *store,
			 const wchar_t *id)
{
	int i;

	for (i = 0; i < store->count; ++i) {
		if (_wcsicmp(store->items[i].id, id) == 0)
			return i;
	}
	return -1;
}

static struct win_playlist *store_push(struct win_playlist_store *store)
{
	if (store->count >= store->cap) {
		int ncap = store->cap ? store->cap * 2 : 8;
		struct win_playlist *ni = realloc(
			store->items, (size_t)ncap * sizeof(*ni));

		if (!ni)
			return NULL;
		store->items = ni;
		store->cap = ncap;
	}
	memset(&store->items[store->count], 0, sizeof(store->items[0]));
	return &store->items[store->count++];
}

static bool playlist_append_track(struct win_playlist *pl,
				  const wchar_t *track_fname)
{
	if (!pl || !track_fname || !*track_fname)
		return false;
	if (win_playlists_contains(pl, track_fname))
		return false;
	if (pl->track_count >= pl->track_cap) {
		int ncap = pl->track_cap ? pl->track_cap * 2 : 16;
		wchar_t (*nt)[WIN_PATH_CAP] = realloc(
			pl->tracks, (size_t)ncap * sizeof(*nt));

		if (!nt)
			return false;
		pl->tracks = nt;
		pl->track_cap = ncap;
	}
	win_swprintf(pl->tracks[pl->track_count], WIN_PATH_CAP, L"%ls",
		   track_fname);
	pl->tracks[pl->track_count][WIN_PATH_CAP - 1] = L'\0';
	++pl->track_count;
	return true;
}

void win_playlists_load(struct win_playlist_store *store)
{
	wchar_t path[WIN_PATH_CAP];
	FILE *fp;
	size_t line_cap = WIN_PATH_CAP * 4 + 512;
	char *line;

	if (!store)
		return;
	win_playlists_free(store);
	if (!playlists_tsv_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	line = malloc(line_cap);
	if (!line) {
		fclose(fp);
		return;
	}
	int cur_idx = -1;

	while (fgets(line, (int)line_cap, fp)) {
		char *p = line;
		size_t len;

		if ((unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB &&
		    (unsigned char)p[2] == 0xBF)
			p += 3;
		len = strlen(p);
		while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == '\n'))
			p[--len] = '\0';
		if (!*p || *p == '#')
			continue;

		if (p[0] == 'P' && p[1] == '\t') {
			char *id = p + 2;
			char *t1 = strchr(id, '\t');
			char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
			wchar_t *wid;
			wchar_t *wname;
			wchar_t *wcov = NULL;
			struct win_playlist *pl;

			if (!t1)
				continue;
			*t1 = '\0';
			if (t2)
				*t2 = '\0';
			wid = win_utf8_to_wide(id);
			wname = win_utf8_to_wide(t1 + 1);
			if (t2 && t2[1])
				wcov = win_utf8_to_wide(t2 + 1);
			if (wid && *wid && wname && *wname &&
			    store_find_id(store, wid) < 0) {
				pl = store_push(store);
				if (pl) {
					cur_idx = store->count - 1;
					win_swprintf(pl->id, 48, L"%ls", wid);
					pl->id[47] = L'\0';
					sanitize_field(pl->name, 128, wname);
					if (wcov &&
					    (_wcsicmp(wcov, WIN_COVER_NONE) == 0 ||
					     win_is_safe_basename(wcov))) {
						win_swprintf(pl->cover_file, 256,
							   L"%ls", wcov);
						pl->cover_file[255] = L'\0';
					}
				}
			}
			free(wid);
			free(wname);
			free(wcov);
		} else if (p[0] == 'T' && p[1] == '\t') {
			char *rest = p + 2;
			char *t1 = strchr(rest, '\t');

			if (t1 && t1[1]) {
				/* Windows 三列格式：T\t<pl_id>\t<track> */
				wchar_t *wid;
				wchar_t *wtr;
				int idx;

				*t1 = '\0';
				wid = win_utf8_to_wide(rest);
				wtr = win_utf8_to_wide(t1 + 1);
				if (wid && wtr && *wtr) {
					idx = store_find_id(store, wid);
					if (idx >= 0)
						playlist_append_track(
							&store->items[idx],
							wtr);
				}
				free(wid);
				free(wtr);
			} else if (*rest && cur_idx >= 0 &&
				   cur_idx < store->count) {
				/* 兼容 Linux 两列格式：T\t<track>（修复跨端迁移丢歌） */
				wchar_t *wtr = win_utf8_to_wide(rest);

				if (wtr && *wtr)
					playlist_append_track(
						&store->items[cur_idx], wtr);
				free(wtr);
			}
		}
	}
	free(line);
	fclose(fp);
}

bool win_playlists_save(const struct win_playlist_store *store)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;
	int j;

	if (!store || !playlists_tsv_path(path, WIN_PATH_CAP))
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;

	fprintf(fp, "%s\n", PLAYLISTS_HEADER);
	for (i = 0; i < store->count; ++i) {
		const struct win_playlist *pl = &store->items[i];
		char *uid = win_wide_to_utf8(pl->id);
		char *uname = win_wide_to_utf8(pl->name);
		char *ucov = win_wide_to_utf8(pl->cover_file);

		if (uid && uname) {
			fprintf(fp, "P\t%s\t%s\t%s\n", uid, uname,
				ucov ? ucov : "");
			for (j = 0; j < pl->track_count; ++j) {
				char *utr = win_wide_to_utf8(pl->tracks[j]);

				if (utr && *utr)
					fprintf(fp, "T\t%s\t%s\n", uid, utr);
				free(utr);
			}
		}
		free(uid);
		free(uname);
		free(ucov);
	}
	return win_atomic_fclose_replace(fp, tmp, path);
}

static void delete_cover_if_unused(const struct win_playlist_store *store,
				   const wchar_t *cover_file, int skip_idx)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t full[WIN_PATH_CAP];
	int i;

	if (!win_is_safe_basename(cover_file))
		return;
	for (i = 0; i < store->count; ++i) {
		if (i == skip_idx)
			continue;
		if (_wcsicmp(store->items[i].cover_file, cover_file) == 0)
			return;
	}
	if (!win_playlists_dir(dir, WIN_PATH_CAP))
		return;
	win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir, cover_file);
	full[WIN_PATH_CAP - 1] = L'\0';
	DeleteFileW(full);
}

int win_playlists_create(struct win_playlist_store *store,
			 const wchar_t *name)
{
	wchar_t clean[128];
	struct win_playlist *pl;
	static unsigned int seq;
	ULONGLONG tick;

	if (!store || !name)
		return -1;
	sanitize_field(clean, 128, name);
	if (!clean[0])
		return -1;
	pl = store_push(store);
	if (!pl)
		return -1;
	tick = GetTickCount64();
	++seq;
	win_swprintf(pl->id, 48, L"pl_%llx_%u", (unsigned long long)tick, seq);
	pl->id[47] = L'\0';
	win_swprintf(pl->name, 128, L"%ls", clean);
	pl->name[127] = L'\0';
	win_playlists_save(store);
	return store->count - 1;
}

bool win_playlists_rename(struct win_playlist_store *store, int idx,
			  const wchar_t *new_name)
{
	wchar_t clean[128];

	if (!store || idx < 0 || idx >= store->count || !new_name)
		return false;
	sanitize_field(clean, 128, new_name);
	if (!clean[0])
		return false;
	win_swprintf(store->items[idx].name, 128, L"%ls", clean);
	store->items[idx].name[127] = L'\0';
	return win_playlists_save(store);
}

bool win_playlists_delete(struct win_playlist_store *store, int idx)
{
	wchar_t old_cov[256];
	int i;

	if (!store || idx < 0 || idx >= store->count)
		return false;
	win_swprintf(old_cov, 256, L"%ls", store->items[idx].cover_file);
	old_cov[255] = L'\0';
	playlist_free_one(&store->items[idx]);
	for (i = idx; i + 1 < store->count; ++i)
		store->items[i] = store->items[i + 1];
	--store->count;
	delete_cover_if_unused(store, old_cov, -1);
	return win_playlists_save(store);
}

bool win_playlists_set_cover_cropped(struct win_playlist_store *store, int idx,
				     const wchar_t *src_image,
				     float cx, float cy, float cw, float ch)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t tmp_path[WIN_PATH_CAP];
	wchar_t hex[33];
	wchar_t fname[256];
	wchar_t dst[WIN_PATH_CAP];
	wchar_t old_cov[256];
	static volatile LONG pl_seq;

	if (!store || idx < 0 || idx >= store->count ||
	    !src_image || !*src_image)
		return false;
	if (!win_playlists_dir(dir, WIN_PATH_CAP))
		return false;
	win_swprintf(tmp_path, WIN_PATH_CAP, L"%ls\\.pl_%08lx_%ld.tmp",
		   dir, (unsigned long)GetCurrentProcessId(),
		   (long)InterlockedIncrement(&pl_seq));
	tmp_path[WIN_PATH_CAP - 1] = L'\0';

	if (!win_covers_save_cropped_image(src_image, tmp_path, cx, cy, cw, ch,
					   PL_COVER_MAX_DIM))
		return false;
	if (!win_covers_sha256_file_hex(tmp_path, hex)) {
		DeleteFileW(tmp_path);
		return false;
	}
	/* 歌单封面按内容 SHA-256 去重：多个歌单共用同一封面仅存一份 */
	win_swprintf(fname, 256, L"pl_%ls.jpg", hex);
	fname[255] = L'\0';
	win_swprintf(dst, WIN_PATH_CAP, L"%ls\\%ls", dir, fname);
	dst[WIN_PATH_CAP - 1] = L'\0';
	if (win_is_regular_file(dst)) {
		DeleteFileW(tmp_path);
	} else if (!MoveFileExW(tmp_path, dst, MOVEFILE_REPLACE_EXISTING)) {
		DeleteFileW(tmp_path);
		return false;
	}

	win_swprintf(old_cov, 256, L"%ls", store->items[idx].cover_file);
	old_cov[255] = L'\0';
	win_swprintf(store->items[idx].cover_file, 256, L"%ls", fname);
	store->items[idx].cover_file[255] = L'\0';
	if (old_cov[0] && _wcsicmp(old_cov, fname) != 0)
		delete_cover_if_unused(store, old_cov, idx);
	return win_playlists_save(store);
}

bool win_playlists_set_cover(struct win_playlist_store *store, int idx,
			     const wchar_t *src_image)
{
	return win_playlists_set_cover_cropped(store, idx, src_image,
					       0.0f, 0.0f, 1.0f, 1.0f);
}

bool win_playlists_set_cover_none(struct win_playlist_store *store, int idx)
{
	wchar_t old_cov[256];

	if (!store || idx < 0 || idx >= store->count)
		return false;
	win_swprintf(old_cov, 256, L"%ls", store->items[idx].cover_file);
	old_cov[255] = L'\0';
	win_swprintf(store->items[idx].cover_file, 256, L"%ls", WIN_COVER_NONE);
	store->items[idx].cover_file[255] = L'\0';
	if (old_cov[0] && _wcsicmp(old_cov, WIN_COVER_NONE) != 0)
		delete_cover_if_unused(store, old_cov, idx);
	return win_playlists_save(store);
}

bool win_playlists_clear_cover(struct win_playlist_store *store, int idx)
{
	wchar_t old_cov[256];

	if (!store || idx < 0 || idx >= store->count)
		return false;
	if (!store->items[idx].cover_file[0])
		return false;
	win_swprintf(old_cov, 256, L"%ls", store->items[idx].cover_file);
	old_cov[255] = L'\0';
	store->items[idx].cover_file[0] = L'\0';
	if (old_cov[0] && _wcsicmp(old_cov, WIN_COVER_NONE) != 0)
		delete_cover_if_unused(store, old_cov, idx);
	return win_playlists_save(store);
}

bool win_playlists_cover_is_none(const struct win_playlist *pl)
{
	return pl && _wcsicmp(pl->cover_file, WIN_COVER_NONE) == 0;
}

bool win_playlists_cover_path(const struct win_playlist *pl, wchar_t *out,
			      size_t cap)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t full[WIN_PATH_CAP];

	if (!pl || win_playlists_cover_is_none(pl) ||
	    !win_is_safe_basename(pl->cover_file) || !out || cap == 0)
		return false;
	out[0] = L'\0';
	if (!win_playlists_dir(dir, WIN_PATH_CAP))
		return false;
	win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir, pl->cover_file);
	full[WIN_PATH_CAP - 1] = L'\0';
	if (!win_is_regular_file(full))
		return false;
	win_swprintf(out, cap, L"%ls", full);
	out[cap - 1] = L'\0';
	return true;
}

bool win_playlists_contains(const struct win_playlist *pl,
			    const wchar_t *track_fname)
{
	int i;

	if (!pl || !track_fname || !*track_fname)
		return false;
	for (i = 0; i < pl->track_count; ++i) {
		if (_wcsicmp(pl->tracks[i], track_fname) == 0)
			return true;
	}
	return false;
}

int win_playlists_add_track(struct win_playlist_store *store, int idx,
			    const wchar_t *track_fname)
{
	if (!store || idx < 0 || idx >= store->count ||
	    !track_fname || !*track_fname)
		return -1;
	if (win_playlists_contains(&store->items[idx], track_fname))
		return 0;
	if (!playlist_append_track(&store->items[idx], track_fname))
		return -1;
	win_playlists_save(store);
	return 1;
}

bool win_playlists_remove_track(struct win_playlist_store *store, int idx,
				const wchar_t *track_fname)
{
	struct win_playlist *pl;
	int i;
	int j;

	if (!store || idx < 0 || idx >= store->count ||
	    !track_fname || !*track_fname)
		return false;
	pl = &store->items[idx];
	for (i = 0; i < pl->track_count; ++i) {
		if (_wcsicmp(pl->tracks[i], track_fname) == 0) {
			for (j = i; j + 1 < pl->track_count; ++j)
				win_swprintf(pl->tracks[j], WIN_PATH_CAP,
					     L"%ls", pl->tracks[j + 1]);
			--pl->track_count;
			win_playlists_save(store);
			return true;
		}
	}
	return false;
}

void win_playlists_on_track_rename(struct win_playlist_store *store,
				   const wchar_t *old_fname,
				   const wchar_t *new_fname)
{
	bool dirty = false;
	int i;
	int j;

	if (!store || !old_fname || !*old_fname || !new_fname || !*new_fname)
		return;
	if (_wcsicmp(old_fname, new_fname) == 0)
		return;
	for (i = 0; i < store->count; ++i) {
		struct win_playlist *pl = &store->items[i];

		for (j = 0; j < pl->track_count; ++j) {
			if (_wcsicmp(pl->tracks[j], old_fname) == 0) {
				win_swprintf(pl->tracks[j], WIN_PATH_CAP, L"%ls",
					   new_fname);
				pl->tracks[j][WIN_PATH_CAP - 1] = L'\0';
				dirty = true;
			}
		}
	}
	if (dirty)
		win_playlists_save(store);
}

void win_playlists_on_track_delete(struct win_playlist_store *store,
				   const wchar_t *track_fname)
{
	bool dirty = false;
	int i;
	int j;
	int k;

	if (!store || !track_fname || !*track_fname)
		return;
	for (i = 0; i < store->count; ++i) {
		struct win_playlist *pl = &store->items[i];

		for (j = 0; j < pl->track_count; ) {
			if (_wcsicmp(pl->tracks[j], track_fname) == 0) {
				for (k = j; k + 1 < pl->track_count; ++k)
					win_swprintf(pl->tracks[k],
						     WIN_PATH_CAP, L"%ls",
						     pl->tracks[k + 1]);
				--pl->track_count;
				dirty = true;
			} else {
				++j;
			}
		}
	}
	if (dirty)
		win_playlists_save(store);
}

bool win_playlists_move_track(struct win_playlist_store *store, int pl_idx,
			      int from_idx, int to_idx)
{
	struct win_playlist *pl;
	wchar_t tmp[WIN_PATH_CAP];
	int i;

	if (!store || pl_idx < 0 || pl_idx >= store->count)
		return false;
	pl = &store->items[pl_idx];
	if (from_idx < 0 || from_idx >= pl->track_count ||
	    to_idx < 0 || to_idx >= pl->track_count || from_idx == to_idx)
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls", pl->tracks[from_idx]);
	if (from_idx < to_idx) {
		for (i = from_idx; i < to_idx; ++i)
			win_swprintf(pl->tracks[i], WIN_PATH_CAP, L"%ls",
				     pl->tracks[i + 1]);
	} else {
		for (i = from_idx; i > to_idx; --i)
			win_swprintf(pl->tracks[i], WIN_PATH_CAP, L"%ls",
				     pl->tracks[i - 1]);
	}
	win_swprintf(pl->tracks[to_idx], WIN_PATH_CAP, L"%ls", tmp);
	return win_playlists_save(store);
}

/* ---------- 收藏曲目持久化 ---------- */

static bool favorites_tsv_path(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	n = win_swprintf(out, cap, L"%ls\\favorites.tsv", base);
	return n > 0 && (size_t)n < cap;
}

void win_favorites_free(struct win_favorites_store *fav)
{
	if (!fav)
		return;
	free(fav->tracks);
	memset(fav, 0, sizeof(*fav));
}

static bool fav_append(struct win_favorites_store *fav,
		       const wchar_t *track_fname)
{
	if (!fav || !track_fname || !*track_fname)
		return false;
	if (win_favorites_contains(fav, track_fname))
		return false;
	if (fav->count >= fav->cap) {
		int ncap = fav->cap ? fav->cap * 2 : 16;
		wchar_t (*nt)[WIN_PATH_CAP] = realloc(
			fav->tracks, (size_t)ncap * sizeof(*nt));

		if (!nt)
			return false;
		fav->tracks = nt;
		fav->cap = ncap;
	}
	win_swprintf(fav->tracks[fav->count], WIN_PATH_CAP, L"%ls", track_fname);
	fav->tracks[fav->count][WIN_PATH_CAP - 1] = L'\0';
	++fav->count;
	return true;
}

void win_favorites_load(struct win_favorites_store *fav)
{
	wchar_t path[WIN_PATH_CAP];
	FILE *fp;
	size_t line_cap = WIN_PATH_CAP * 4 + 256;
	char *line;

	if (!fav)
		return;
	win_favorites_free(fav);
	if (!favorites_tsv_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	line = malloc(line_cap);
	if (!line) {
		fclose(fp);
		return;
	}
	while (fgets(line, (int)line_cap, fp)) {
		char *p = line;
		size_t len;
		wchar_t *wtr;

		if ((unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB &&
		    (unsigned char)p[2] == 0xBF)
			p += 3;
		len = strlen(p);
		while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == '\n'))
			p[--len] = '\0';
		if (!*p || *p == '#')
			continue;
		wtr = win_utf8_to_wide(p);
		if (wtr && *wtr)
			fav_append(fav, wtr);
		free(wtr);
	}
	free(line);
	fclose(fp);
}

bool win_favorites_save(const struct win_favorites_store *fav)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!fav || !favorites_tsv_path(path, WIN_PATH_CAP))
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;
	fprintf(fp, "# lumigtk-favorites v1\n");
	for (i = 0; i < fav->count; ++i) {
		char *u = win_wide_to_utf8(fav->tracks[i]);

		if (u) {
			fprintf(fp, "%s\n", u);
			free(u);
		}
	}
	return win_atomic_fclose_replace(fp, tmp, path);
}

bool win_favorites_contains(const struct win_favorites_store *fav,
			    const wchar_t *track_fname)
{
	int i;

	if (!fav || !track_fname || !*track_fname)
		return false;
	for (i = 0; i < fav->count; ++i) {
		if (_wcsicmp(fav->tracks[i], track_fname) == 0)
			return true;
	}
	return false;
}

bool win_favorites_toggle(struct win_favorites_store *fav,
			  const wchar_t *track_fname)
{
	int i;
	int j;

	if (!fav || !track_fname || !*track_fname)
		return false;
	for (i = 0; i < fav->count; ++i) {
		if (_wcsicmp(fav->tracks[i], track_fname) == 0) {
			for (j = i; j + 1 < fav->count; ++j)
				win_swprintf(fav->tracks[j], WIN_PATH_CAP,
					     L"%ls", fav->tracks[j + 1]);
			--fav->count;
			win_favorites_save(fav);
			return false;
		}
	}
	if (fav_append(fav, track_fname)) {
		win_favorites_save(fav);
		return true;
	}
	return false;
}

bool win_favorites_move(struct win_favorites_store *fav,
			int from_idx, int to_idx)
{
	wchar_t tmp[WIN_PATH_CAP];
	int i;

	if (!fav || from_idx < 0 || from_idx >= fav->count ||
	    to_idx < 0 || to_idx >= fav->count || from_idx == to_idx)
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls", fav->tracks[from_idx]);
	if (from_idx < to_idx) {
		for (i = from_idx; i < to_idx; ++i)
			win_swprintf(fav->tracks[i], WIN_PATH_CAP, L"%ls",
				     fav->tracks[i + 1]);
	} else {
		for (i = from_idx; i > to_idx; --i)
			win_swprintf(fav->tracks[i], WIN_PATH_CAP, L"%ls",
				     fav->tracks[i - 1]);
	}
	win_swprintf(fav->tracks[to_idx], WIN_PATH_CAP, L"%ls", tmp);
	return win_favorites_save(fav);
}

void win_favorites_on_track_rename(struct win_favorites_store *fav,
				   const wchar_t *old_fname,
				   const wchar_t *new_fname)
{
	bool dirty = false;
	int i;

	if (!fav || !old_fname || !*old_fname || !new_fname || !*new_fname)
		return;
	if (_wcsicmp(old_fname, new_fname) == 0)
		return;
	for (i = 0; i < fav->count; ++i) {
		if (_wcsicmp(fav->tracks[i], old_fname) == 0) {
			win_swprintf(fav->tracks[i], WIN_PATH_CAP, L"%ls",
				   new_fname);
			fav->tracks[i][WIN_PATH_CAP - 1] = L'\0';
			dirty = true;
		}
	}
	if (dirty)
		win_favorites_save(fav);
}

void win_favorites_on_track_delete(struct win_favorites_store *fav,
				   const wchar_t *track_fname)
{
	bool dirty = false;
	int i;
	int j;

	if (!fav || !track_fname || !*track_fname)
		return;
	for (i = 0; i < fav->count; ) {
		if (_wcsicmp(fav->tracks[i], track_fname) == 0) {
			for (j = i; j + 1 < fav->count; ++j)
				win_swprintf(fav->tracks[j], WIN_PATH_CAP,
					     L"%ls", fav->tracks[j + 1]);
			--fav->count;
			dirty = true;
		} else {
			++i;
		}
	}
	if (dirty)
		win_favorites_save(fav);
}

/* ---------- 首页三大入口卡片自定义封面 ---------- */

static const wchar_t *home_card_filename(enum win_home_card card)
{
	switch (card) {
	case HOME_CARD_PLAYLISTS:
		return L"home_playlists.jpg";
	case HOME_CARD_FAVORITES:
		return L"home_favorites.jpg";
	case HOME_CARD_LIBRARY:
		return L"home_library.jpg";
	default:
		return NULL;
	}
}

static const char *home_card_key(enum win_home_card card)
{
	switch (card) {
	case HOME_CARD_PLAYLISTS:
		return "playlists";
	case HOME_CARD_FAVORITES:
		return "favorites";
	case HOME_CARD_LIBRARY:
		return "library";
	default:
		return NULL;
	}
}

static bool home_covers_tsv_path(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	return win_swprintf(out, cap, L"%ls\\home_covers.tsv", base) > 0;
}

static void home_state_load(wchar_t vals[HOME_CARD_COUNT][256])
{
	wchar_t path[WIN_PATH_CAP];
	FILE *fp;
	char line[1024];
	int i;

	for (i = 0; i < HOME_CARD_COUNT; ++i)
		vals[i][0] = L'\0';
	if (!home_covers_tsv_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *tab;
		size_t len = strlen(line);

		while (len > 0 && (line[len - 1] == '\r' ||
				   line[len - 1] == '\n'))
			line[--len] = '\0';
		if (!line[0] || line[0] == '#')
			continue;
		tab = strchr(line, '\t');
		if (!tab || !tab[1])
			continue;
		*tab = '\0';
		for (i = 0; i < HOME_CARD_COUNT; ++i) {
			const char *k = home_card_key((enum win_home_card)i);

			if (k && strcmp(line, k) == 0) {
				wchar_t *wv = win_utf8_to_wide(tab + 1);

				if (wv && (_wcsicmp(wv, WIN_COVER_NONE) == 0 ||
					   win_is_safe_basename(wv)))
					win_swprintf(vals[i], 256, L"%ls", wv);
				free(wv);
				break;
			}
		}
	}
	fclose(fp);
}

static bool home_state_save(wchar_t vals[HOME_CARD_COUNT][256])
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!home_covers_tsv_path(path, WIN_PATH_CAP))
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;
	fprintf(fp, "# lumigtk-home-covers v1\n");
	for (i = 0; i < HOME_CARD_COUNT; ++i) {
		const char *k = home_card_key((enum win_home_card)i);

		if (k && vals[i][0]) {
			char *uv = win_wide_to_utf8(vals[i]);

			if (uv) {
				fprintf(fp, "%s\t%s\n", k, uv);
				free(uv);
			}
		}
	}
	return win_atomic_fclose_replace(fp, tmp, path);
}

bool win_home_cover_is_none(enum win_home_card card)
{
	wchar_t vals[HOME_CARD_COUNT][256];

	if (card < 0 || card >= HOME_CARD_COUNT)
		return false;
	home_state_load(vals);
	return _wcsicmp(vals[card], WIN_COVER_NONE) == 0;
}

bool win_home_cover_get(enum win_home_card card, wchar_t *out, size_t cap)
{
	const wchar_t *fn = home_card_filename(card);
	wchar_t vals[HOME_CARD_COUNT][256];
	wchar_t dir[WIN_PATH_CAP];
	wchar_t full[WIN_PATH_CAP];

	if (!fn || !out || cap == 0)
		return false;
	out[0] = L'\0';
	home_state_load(vals);
	if (_wcsicmp(vals[card], WIN_COVER_NONE) == 0)
		return false;
	if (!win_playlists_dir(dir, WIN_PATH_CAP))
		return false;
	if (win_is_safe_basename(vals[card])) {
		win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir, vals[card]);
		if (win_is_regular_file(full)) {
			win_swprintf(out, cap, L"%ls", full);
			return true;
		}
	}
	win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir, fn);
	full[WIN_PATH_CAP - 1] = L'\0';
	if (!win_is_regular_file(full))
		return false;
	win_swprintf(out, cap, L"%ls", full);
	out[cap - 1] = L'\0';
	return true;
}

bool win_home_cover_set_cropped(enum win_home_card card,
				const wchar_t *src_image,
				float cx, float cy, float cw, float ch)
{
	const wchar_t *fn = home_card_filename(card);
	wchar_t vals[HOME_CARD_COUNT][256];
	wchar_t dir[WIN_PATH_CAP];
	wchar_t dst[WIN_PATH_CAP];

	if (!fn || !src_image || !*src_image)
		return false;
	if (!win_playlists_dir(dir, WIN_PATH_CAP))
		return false;
	win_swprintf(dst, WIN_PATH_CAP, L"%ls\\%ls", dir, fn);
	dst[WIN_PATH_CAP - 1] = L'\0';
	if (!win_covers_save_cropped_image(src_image, dst, cx, cy, cw, ch, 960))
		return false;
	home_state_load(vals);
	win_swprintf(vals[card], 256, L"%ls", fn);
	home_state_save(vals);
	return true;
}

bool win_home_cover_set(enum win_home_card card, const wchar_t *src_image)
{
	return win_home_cover_set_cropped(card, src_image,
					  0.0f, 0.0f, 1.0f, 1.0f);
}

bool win_home_cover_set_none(enum win_home_card card)
{
	const wchar_t *fn = home_card_filename(card);
	wchar_t vals[HOME_CARD_COUNT][256];
	wchar_t dir[WIN_PATH_CAP];
	wchar_t full[WIN_PATH_CAP];

	if (!fn)
		return false;
	if (win_playlists_dir(dir, WIN_PATH_CAP)) {
		win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir, fn);
		DeleteFileW(full);
	}
	home_state_load(vals);
	win_swprintf(vals[card], 256, L"%ls", WIN_COVER_NONE);
	return home_state_save(vals);
}

bool win_home_cover_clear(enum win_home_card card)
{
	const wchar_t *fn = home_card_filename(card);
	wchar_t vals[HOME_CARD_COUNT][256];
	wchar_t dir[WIN_PATH_CAP];
	wchar_t full[WIN_PATH_CAP];
	bool changed = false;

	if (!fn)
		return false;
	if (win_playlists_dir(dir, WIN_PATH_CAP)) {
		win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir, fn);
		full[WIN_PATH_CAP - 1] = L'\0';
		if (DeleteFileW(full) != FALSE)
			changed = true;
	}
	home_state_load(vals);
	if (vals[card][0]) {
		vals[card][0] = L'\0';
		home_state_save(vals);
		changed = true;
	}
	return changed;
}

static bool playlist_file_is_referenced(const struct win_playlist_store *st,
					const wchar_t *fname)
{
	int i;

	if (!fname || !*fname)
		return false;
	if (_wcsicmp(fname, L"home_playlists.jpg") == 0 ||
	    _wcsicmp(fname, L"home_favorites.jpg") == 0 ||
	    _wcsicmp(fname, L"home_library.jpg") == 0)
		return true;
	for (i = 0; i < st->count; ++i) {
		if (st->items[i].cover_file[0] &&
		    _wcsicmp(st->items[i].cover_file, fname) == 0)
			return true;
	}
	return false;
}

static uint64_t scan_orphan_playlist_covers(bool remove_files)
{
	struct win_playlist_store st = { 0 };
	wchar_t dir[WIN_PATH_CAP];
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;
	uint64_t bytes = 0;

	if (!win_playlists_dir(dir, WIN_PATH_CAP))
		return 0;
	win_playlists_load(&st);
	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
	pat[WIN_PATH_CAP - 1] = L'\0';

	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			uint64_t fsz;
			wchar_t full[WIN_PATH_CAP];

			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				continue;
			if (playlist_file_is_referenced(&st, fd.cFileName))
				continue;
			fsz = ((uint64_t)fd.nFileSizeHigh << 32) |
			      (uint64_t)fd.nFileSizeLow;
			if (!remove_files) {
				bytes += fsz;
				continue;
			}
			win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir,
				   fd.cFileName);
			full[WIN_PATH_CAP - 1] = L'\0';
			if (DeleteFileW(full))
				bytes += fsz;
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	win_playlists_free(&st);
	return bytes;
}

uint64_t win_playlists_orphan_bytes(void)
{
	return scan_orphan_playlist_covers(false);
}

uint64_t win_playlists_gc_orphans(void)
{
	return scan_orphan_playlist_covers(true);
}
