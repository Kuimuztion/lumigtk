/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 版本化音频体积优化引擎：
 * - 将高体积无损/高码率音频（如 FLAC/WAV）优化为高兼容 128 kbps AAC-LC (.m4a)
 *   （带 +faststart 原子头，Windows MFPlay 与 Android Media3 均原生硬解）
 * - 使用 %LOCALAPPDATA%\lumigtk\audio_opt_state.tsv 记录每个已优化文件的
 *   (文件名, 优化模块版本, 文件大小, 修改时间)；普通软件更新不重复转码，
 *   仅当 WIN_AUDIO_OPT_VERSION 递增或遇到未优化新文件时才触发转换。
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_audio_fx.h"
#include "win_audio_opt.h"
#include "win_covers.h"
#include "win_lyrics.h"
#include "win_messages.h"
#include "win_meta.h"

#define OPT_MIN_VALID_BYTES	1024ULL
#define OPT_HEADER_LINE		"# lumigtk-audio-opt-state v1"

struct opt_record {
	wchar_t		fname[WIN_PATH_CAP];
	int		version;
	uint64_t	size_bytes;
	uint64_t	mtime_ft;
};

struct opt_table {
	struct opt_record	*items;
	int			count;
	int			cap;
};

struct opt_job {
	HWND	hwnd;
	wchar_t	playing_path[WIN_PATH_CAP];
};

static CRITICAL_SECTION g_state_cs;
static INIT_ONCE g_cs_once = INIT_ONCE_STATIC_INIT;
static wchar_t g_playing_path[WIN_PATH_CAP];
static volatile LONG g_running;
static volatile LONG g_stop_req;
static volatile LONG g_rescan_req;
static volatile LONG g_bitrate_kbps = 128;
static HANDLE g_worker_thread;

void win_audio_opt_set_bitrate(int kbps)
{
	if (kbps != 128 && kbps != 192 && kbps != 256)
		kbps = 128;
	InterlockedExchange(&g_bitrate_kbps, kbps);
}

int win_audio_opt_get_bitrate(void)
{
	LONG br = InterlockedCompareExchange(&g_bitrate_kbps, 0, 0);

	if (br != 128 && br != 192 && br != 256)
		return 128;
	return (int)br;
}

static BOOL CALLBACK init_state_cs(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	(void)once;
	(void)param;
	(void)ctx;
	InitializeCriticalSection(&g_state_cs);
	return TRUE;
}

static void lock_state(void)
{
	InitOnceExecuteOnce(&g_cs_once, init_state_cs, NULL, NULL);
	EnterCriticalSection(&g_state_cs);
}

static void unlock_state(void)
{
	LeaveCriticalSection(&g_state_cs);
}

static const wchar_t *basename_ptr(const wchar_t *path)
{
	const wchar_t *s1 = wcsrchr(path, L'\\');
	const wchar_t *s2 = wcsrchr(path, L'/');
	const wchar_t *p = path;

	if (s1 && s1 + 1 > p)
		p = s1 + 1;
	if (s2 && s2 + 1 > p)
		p = s2 + 1;
	return p;
}

static bool get_file_stat(const wchar_t *path, uint64_t *out_size,
			  uint64_t *out_mtime)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;

	if (!path || !*path)
		return false;
	if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad))
		return false;
	if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
		return false;
	if (out_size)
		*out_size = ((uint64_t)fad.nFileSizeHigh << 32) |
			    (uint64_t)fad.nFileSizeLow;
	if (out_mtime)
		*out_mtime = ((uint64_t)fad.ftLastWriteTime.dwHighDateTime
			      << 32) |
			     (uint64_t)fad.ftLastWriteTime.dwLowDateTime;
	return true;
}

static bool state_file_path(wchar_t *out, size_t cap)
{
	wchar_t dir[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(dir, WIN_PATH_CAP))
		return false;
	n = win_swprintf(out, cap, L"%ls\\audio_opt_state.tsv", dir);
	return n > 0 && (size_t)n < cap;
}

static void table_free(struct opt_table *t)
{
	free(t->items);
	t->items = NULL;
	t->count = 0;
	t->cap = 0;
}

static int table_find(const struct opt_table *t, const wchar_t *fname)
{
	int i;

	for (i = 0; i < t->count; ++i) {
		if (_wcsicmp(t->items[i].fname, fname) == 0)
			return i;
	}
	return -1;
}

static void table_upsert(struct opt_table *t, const wchar_t *fname,
			 int ver, uint64_t sz, uint64_t mt)
{
	int idx = table_find(t, fname);
	struct opt_record *r;

	if (idx >= 0) {
		r = &t->items[idx];
	} else {
		if (t->count >= t->cap) {
			int ncap = t->cap ? t->cap * 2 : 64;
			struct opt_record *ni = realloc(
				t->items, (size_t)ncap * sizeof(*ni));

			if (!ni)
				return;
			t->items = ni;
			t->cap = ncap;
		}
		r = &t->items[t->count++];
		memset(r, 0, sizeof(*r));
	}
	win_swprintf(r->fname, WIN_PATH_CAP, L"%ls", fname);
	r->fname[WIN_PATH_CAP - 1] = L'\0';
	r->version = ver;
	r->size_bytes = sz;
	r->mtime_ft = mt;
}

static void table_remove(struct opt_table *t, const wchar_t *fname)
{
	int idx = table_find(t, fname);
	int i;

	if (idx < 0)
		return;
	for (i = idx; i + 1 < t->count; ++i)
		t->items[i] = t->items[i + 1];
	--t->count;
}

static void table_load_locked(struct opt_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	char line[WIN_PATH_CAP * 4 + 128];
	FILE *fp;

	memset(t, 0, sizeof(*t));
	if (!state_file_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *t1, *t2, *t3;
		char *end;
		size_t len = strlen(line);
		wchar_t *wname;
		int ver;
		uint64_t sz, mt;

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
		if (!t3)
			continue;
		*t3++ = '\0';

		ver = (int)strtol(t1, &end, 10);
		if (end == t1 || ver <= 0)
			continue;
		sz = (uint64_t)strtoull(t2, &end, 10);
		if (end == t2)
			continue;
		mt = (uint64_t)strtoull(t3, &end, 10);
		if (end == t3)
			continue;
		wname = win_utf8_to_wide(line);
		if (!wname || !*wname) {
			free(wname);
			continue;
		}
		table_upsert(t, wname, ver, sz, mt);
		free(wname);
	}
	fclose(fp);
}

static void table_save_locked(const struct opt_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!state_file_path(path, WIN_PATH_CAP))
		return;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return;
	fprintf(fp, "%s\n", OPT_HEADER_LINE);
	for (i = 0; i < t->count; ++i) {
		char *u8 = win_wide_to_utf8(t->items[i].fname);

		if (u8) {
			fprintf(fp, "%s\t%d\t%llu\t%llu\n", u8,
				t->items[i].version,
				(unsigned long long)t->items[i].size_bytes,
				(unsigned long long)t->items[i].mtime_ft);
			free(u8);
		}
	}
	win_atomic_fclose_replace(fp, tmp, path);
}

static bool is_up_to_date(const struct opt_table *t, const wchar_t *fname,
			  uint64_t sz, uint64_t mt)
{
	int idx = table_find(t, fname);

	if (idx < 0)
		return false;
	return t->items[idx].version >= WIN_AUDIO_OPT_VERSION &&
	       t->items[idx].size_bytes == sz &&
	       t->items[idx].mtime_ft == mt;
}

static bool encode_m4a_impl(const wchar_t *src_path, const wchar_t *dst_path,
			    double start_sec, double end_sec,
			    char **err_out, bool cancelable)
{
	wchar_t br_arg[16];
	wchar_t ss_arg[32];
	wchar_t to_arg[32];
	const wchar_t *argv[32];
	LONG br = InterlockedCompareExchange(&g_bitrate_kbps, 0, 0);
	char *out = NULL;
	uint64_t out_sz = 0;
	bool ok;
	int n = 0;

	if (!src_path || !*src_path || !dst_path || !*dst_path)
		return false;
	if (br != 128 && br != 192 && br != 256)
		br = 128;
	win_swprintf(br_arg, 16, L"%ldk", (long)br);

	argv[n++] = L"ffmpeg";
	argv[n++] = L"-nostdin";
	argv[n++] = L"-hide_banner";
	argv[n++] = L"-loglevel";
	argv[n++] = L"error";
	argv[n++] = L"-protocol_whitelist";
	argv[n++] = L"file";
	argv[n++] = L"-threads";
	argv[n++] = L"2";
	argv[n++] = L"-y";
	argv[n++] = L"-i";
	argv[n++] = src_path;
	if (start_sec > 0.0) {
		win_swprintf(ss_arg, 32, L"%.3f", start_sec);
		argv[n++] = L"-ss";
		argv[n++] = ss_arg;
	}
	if (end_sec > 0.0 && (start_sec < 0.0 || end_sec > start_sec)) {
		win_swprintf(to_arg, 32, L"%.3f", end_sec);
		argv[n++] = L"-to";
		argv[n++] = to_arg;
	}
	argv[n++] = L"-map";
	argv[n++] = L"0:a:0";
	argv[n++] = L"-vn";
	argv[n++] = L"-c:a";
	argv[n++] = L"aac";
	argv[n++] = L"-b:a";
	argv[n++] = br_arg;
	argv[n++] = L"-ar";
	argv[n++] = L"44100";
	argv[n++] = L"-ac";
	argv[n++] = L"2";
	argv[n++] = L"-movflags";
	argv[n++] = L"+faststart";
	argv[n++] = dst_path;
	argv[n] = NULL;

	ok = cancelable ? win_run_command_cancelable(argv, &out)
			: win_run_command(argv, &out);
	if (!ok || !get_file_stat(dst_path, &out_sz, NULL) ||
	    out_sz < OPT_MIN_VALID_BYTES) {
		DeleteFileW(dst_path);
		if (err_out)
			*err_out = out;
		else
			free(out);
		return false;
	}
	free(out);
	return true;
}

bool win_audio_opt_remux_m4a_cancelable(const wchar_t *src_path,
					const wchar_t *dst_path,
					char **err_out)
{
	const wchar_t *argv[] = {
		L"ffmpeg", L"-nostdin", L"-hide_banner", L"-loglevel", L"error",
		L"-protocol_whitelist", L"file",
		L"-y", L"-i", src_path,
		L"-map", L"0:a:0", L"-vn", L"-c:a", L"copy",
		L"-movflags", L"+faststart", dst_path, NULL,
	};
	char *out = NULL;
	uint64_t out_sz = 0;
	bool ok;

	if (!src_path || !*src_path || !dst_path || !*dst_path)
		return false;
	ok = win_run_command_cancelable(argv, &out);
	if (!ok || !get_file_stat(dst_path, &out_sz, NULL) ||
	    out_sz < OPT_MIN_VALID_BYTES) {
		DeleteFileW(dst_path);
		if (err_out)
			*err_out = out;
		else
			free(out);
		return false;
	}
	free(out);
	return true;
}

bool win_audio_opt_encode_m4a(const wchar_t *src_path, const wchar_t *dst_path,
			      char **err_out)
{
	return encode_m4a_impl(src_path, dst_path, -1.0, -1.0, err_out, false);
}

bool win_audio_opt_encode_m4a_cancelable(const wchar_t *src_path,
					 const wchar_t *dst_path,
					 char **err_out)
{
	return encode_m4a_impl(src_path, dst_path, -1.0, -1.0, err_out, true);
}

bool win_audio_opt_encode_m4a_range_cancelable(const wchar_t *src_path,
					       const wchar_t *dst_path,
					       double start_sec,
					       double end_sec,
					       char **err_out)
{
	return encode_m4a_impl(src_path, dst_path, start_sec, end_sec,
			       err_out, true);
}

void win_audio_opt_mark_current(const wchar_t *audio_path)
{
	struct opt_table t;
	uint64_t sz = 0;
	uint64_t mt = 0;
	const wchar_t *fname;

	if (!audio_path || !*audio_path)
		return;
	if (!get_file_stat(audio_path, &sz, &mt))
		return;
	fname = basename_ptr(audio_path);
	lock_state();
	table_load_locked(&t);
	table_upsert(&t, fname, WIN_AUDIO_OPT_VERSION, sz, mt);
	table_save_locked(&t);
	table_free(&t);
	unlock_state();
}

void win_audio_opt_rename_record(const wchar_t *old_fname,
				 const wchar_t *new_fname)
{
	struct opt_table t;
	int idx;

	if (!old_fname || !*old_fname || !new_fname || !*new_fname)
		return;
	if (_wcsicmp(old_fname, new_fname) == 0)
		return;
	lock_state();
	table_load_locked(&t);
	idx = table_find(&t, old_fname);
	if (idx >= 0) {
		int ver = t.items[idx].version;
		uint64_t sz = t.items[idx].size_bytes;
		uint64_t mt = t.items[idx].mtime_ft;

		table_remove(&t, old_fname);
		table_upsert(&t, new_fname, ver, sz, mt);
		table_save_locked(&t);
	}
	table_free(&t);
	unlock_state();
}

void win_audio_opt_remove_record(const wchar_t *fname)
{
	struct opt_table t;

	if (!fname || !*fname)
		return;
	lock_state();
	table_load_locked(&t);
	if (table_find(&t, fname) >= 0) {
		table_remove(&t, fname);
		table_save_locked(&t);
	}
	table_free(&t);
	unlock_state();
}

static void post_opt_progress(HWND hwnd, int done, int total,
			      const wchar_t *old_fn, const wchar_t *new_fn,
			      const wchar_t *text)
{
	struct win_opt_prog *ev;

	if (!hwnd || !IsWindow(hwnd))
		return;
	ev = calloc(1, sizeof(*ev));
	if (!ev)
		return;
	ev->done = done;
	ev->total = total;
	if (old_fn) {
		win_swprintf(ev->old_fname, WIN_PATH_CAP, L"%ls", old_fn);
		ev->old_fname[WIN_PATH_CAP - 1] = L'\0';
	}
	if (new_fn) {
		win_swprintf(ev->new_fname, WIN_PATH_CAP, L"%ls", new_fn);
		ev->new_fname[WIN_PATH_CAP - 1] = L'\0';
	}
	if (text) {
		win_swprintf(ev->text, 160, L"%ls", text);
		ev->text[159] = L'\0';
	}
	if (!PostMessageW(hwnd, WM_APP_OPT_PROGRESS, 0, (LPARAM)ev))
		free(ev);
}

static bool move_or_copy_replace(const wchar_t *src, const wchar_t *dst)
{
	wchar_t tmp[WIN_PATH_CAP];
	DWORD saved_err;

	/* 同卷原子替换；跨卷时先拷到目标目录临时文件，再原子替换，失败保留原始错误码 */
	if (MoveFileExW(src, dst, MOVEFILE_REPLACE_EXISTING))
		return true;
	saved_err = GetLastError();
	if (saved_err == ERROR_SHARING_VIOLATION ||
	    saved_err == ERROR_LOCK_VIOLATION) {
		SetLastError(saved_err);
		return false;
	}
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp-%08lx", dst,
		     (unsigned long)GetCurrentProcessId());
	DeleteFileW(tmp);
	if (!CopyFileW(src, tmp, FALSE)) {
		saved_err = GetLastError();
		DeleteFileW(tmp);
		SetLastError(saved_err);
		return false;
	}
	if (!MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING)) {
		saved_err = GetLastError();
		DeleteFileW(tmp);
		SetLastError(saved_err);
		return false;
	}
	DeleteFileW(src);
	return true;
}

void win_audio_opt_set_playing(const wchar_t *playing_path)
{
	lock_state();
	if (playing_path && *playing_path) {
		win_swprintf(g_playing_path, WIN_PATH_CAP, L"%ls", playing_path);
		g_playing_path[WIN_PATH_CAP - 1] = L'\0';
	} else {
		g_playing_path[0] = L'\0';
	}
	unlock_state();
}

static bool is_currently_playing(const wchar_t *full_path)
{
	bool busy;

	lock_state();
	busy = g_playing_path[0] != L'\0' &&
	       _wcsicmp(full_path, g_playing_path) == 0;
	unlock_state();
	return busy;
}

static bool optimize_one_file(const wchar_t *dir, const wchar_t *wdir,
			      const wchar_t *fname, wchar_t *out_new_fname,
			      size_t out_cap, uint64_t *out_saved,
			      bool *out_busy)
{
	wchar_t src_path[WIN_PATH_CAP];
	wchar_t tmp_m4a[WIN_PATH_CAP];
	wchar_t stem[WIN_PATH_CAP];
	wchar_t dst_path[WIN_PATH_CAP];
	const wchar_t *dot;
	uint64_t old_sz = 0;
	uint64_t old_mt = 0;
	uint64_t cur_sz = 0;
	uint64_t cur_mt = 0;
	uint64_t new_sz = 0;
	uint64_t new_mt = 0;
	static volatile LONG tmp_seq;
	bool same_path;

	*out_saved = 0;
	*out_busy = false;
	out_new_fname[0] = L'\0';

	win_swprintf(src_path, WIN_PATH_CAP, L"%ls\\%ls", dir, fname);
	src_path[WIN_PATH_CAP - 1] = L'\0';
	if (is_currently_playing(src_path)) {
		*out_busy = true;
		return false;
	}
	if (!get_file_stat(src_path, &old_sz, &old_mt))
		return false;

	win_swprintf(tmp_m4a, WIN_PATH_CAP, L"%ls\\opt_%08lx_%ld.m4a",
		   wdir, (unsigned long)GetCurrentProcessId(),
		   (long)InterlockedIncrement(&tmp_seq));
	tmp_m4a[WIN_PATH_CAP - 1] = L'\0';
	DeleteFileW(tmp_m4a);

	if (!win_audio_opt_encode_m4a(src_path, tmp_m4a, NULL))
		return false;
	if (!get_file_stat(tmp_m4a, &new_sz, NULL)) {
		DeleteFileW(tmp_m4a);
		return false;
	}

	/* 转码期间用户可能播放、删除或重命名了该曲目，替换前二次复核防止复活已删曲目 */
	if (is_currently_playing(src_path)) {
		DeleteFileW(tmp_m4a);
		*out_busy = true;
		return false;
	}
	if (!get_file_stat(src_path, &cur_sz, &cur_mt) ||
	    cur_sz != old_sz || cur_mt != old_mt) {
		DeleteFileW(tmp_m4a);
		return false;
	}

	/* 防止负优化：压缩后更大或几乎没省空间时保留原文件并标记完成 */
	if (new_sz >= (old_sz * 95ULL) / 100ULL) {
		DeleteFileW(tmp_m4a);
		win_audio_opt_mark_current(src_path);
		win_swprintf(out_new_fname, out_cap, L"%ls", fname);
		out_new_fname[out_cap - 1] = L'\0';
		return true;
	}

	win_swprintf(stem, WIN_PATH_CAP, L"%ls", fname);
	stem[WIN_PATH_CAP - 1] = L'\0';
	dot = wcsrchr(stem, L'.');
	if (dot && dot > stem)
		*(wchar_t *)dot = L'\0';

	win_swprintf(dst_path, WIN_PATH_CAP, L"%ls\\%ls.m4a", dir, stem);
	dst_path[WIN_PATH_CAP - 1] = L'\0';
	same_path = _wcsicmp(src_path, dst_path) == 0;
	if (!same_path && win_file_exists(dst_path))
		win_unique_audio_path(dir, stem, L"m4a", dst_path,
				      WIN_PATH_CAP);

	if (!move_or_copy_replace(tmp_m4a, dst_path)) {
		DWORD err = GetLastError();

		DeleteFileW(tmp_m4a);
		if (err == ERROR_SHARING_VIOLATION ||
		    err == ERROR_LOCK_VIOLATION)
			*out_busy = true;
		return false;
	}
	if (!same_path && !DeleteFileW(src_path)) {
		/* 原文件被占用无法移除，回滚新文件避免曲库出现双份 */
		DeleteFileW(dst_path);
		*out_busy = true;
		return false;
	}

	if (get_file_stat(dst_path, &new_sz, &new_mt)) {
		const wchar_t *nfn = basename_ptr(dst_path);
		struct opt_table t;

		lock_state();
		table_load_locked(&t);
		if (!same_path)
			table_remove(&t, fname);
		table_upsert(&t, nfn, WIN_AUDIO_OPT_VERSION, new_sz, new_mt);
		table_save_locked(&t);
		table_free(&t);
		unlock_state();

		/* 在工作线程立即完成线程安全的封面、歌词、标签/统计与响度改名，避免退出时脱链 */
		if (!same_path) {
			win_covers_on_rename(fname, nfn);
			win_lyrics_on_rename(fname, nfn);
			win_meta_on_rename(fname, nfn);
			win_audio_fx_on_rename(fname, nfn);
		}

		win_swprintf(out_new_fname, out_cap, L"%ls", nfn);
		if (old_sz > new_sz)
			*out_saved = old_sz - new_sz;
		return true;
	}
	return false;
}

struct opt_queue {
	wchar_t	**items;
	int	count;
	int	cap;
};

static bool queue_contains(const struct opt_queue *q, const wchar_t *fname)
{
	int i;

	for (i = 0; i < q->count; ++i) {
		if (_wcsicmp(q->items[i], fname) == 0)
			return true;
	}
	return false;
}

static bool queue_push(struct opt_queue *q, const wchar_t *fname)
{
	wchar_t *copy;

	if (queue_contains(q, fname))
		return false;
	if (q->count >= q->cap) {
		int ncap = q->cap ? q->cap * 2 : 32;
		wchar_t **np = realloc(q->items, (size_t)ncap * sizeof(*np));

		if (!np)
			return false;
		q->items = np;
		q->cap = ncap;
	}
	copy = _wcsdup(fname);
	if (!copy)
		return false;
	q->items[q->count++] = copy;
	return true;
}

static void queue_free(struct opt_queue *q)
{
	int i;

	for (i = 0; i < q->count; ++i)
		free(q->items[i]);
	free(q->items);
	q->items = NULL;
	q->count = 0;
	q->cap = 0;
}

static int queue_append_pending(const wchar_t *dir, struct opt_queue *q)
{
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;
	struct opt_table t;
	int added = 0;

	lock_state();
	table_load_locked(&t);
	unlock_state();

	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
	pat[WIN_PATH_CAP - 1] = L'\0';
	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			uint64_t sz, mt;

			if ((fd.dwFileAttributes &
			     FILE_ATTRIBUTE_DIRECTORY) != 0)
				continue;
			if (!win_is_supported_audio(fd.cFileName))
				continue;
			sz = ((uint64_t)fd.nFileSizeHigh << 32) |
			     (uint64_t)fd.nFileSizeLow;
			mt = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime
			      << 32) |
			     (uint64_t)fd.ftLastWriteTime.dwLowDateTime;
			if (is_up_to_date(&t, fd.cFileName, sz, mt))
				continue;
			if (queue_push(q, fd.cFileName))
				++added;
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	table_free(&t);
	return added;
}

static DWORD WINAPI opt_worker(LPVOID arg)
{
	struct opt_job *job = arg;
	struct win_opt_done *done_ev;
	wchar_t dir[WIN_PATH_CAP];
	wchar_t wdir[WIN_PATH_CAP];
	struct opt_queue q = { 0 };
	int optimized = 0;
	int skipped_busy = 0;
	int failed = 0;
	uint64_t bytes_saved = 0;
	int i = 0;

	if (!win_audio_dir(dir, WIN_PATH_CAP) ||
	    !win_tmp_work_dir(wdir, WIN_PATH_CAP))
		goto finish;

	for (;;) {
		InterlockedExchange(&g_rescan_req, 0);
		queue_append_pending(dir, &q);

		while (i < q.count &&
		       !InterlockedCompareExchange(&g_stop_req, 0, 0)) {
			wchar_t full[WIN_PATH_CAP];
			wchar_t new_fn[WIN_PATH_CAP] = { 0 };
			wchar_t msg[160];
			uint64_t saved = 0;
			bool busy = false;

			win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls",
				   dir, q.items[i]);
			full[WIN_PATH_CAP - 1] = L'\0';
			if (is_currently_playing(full)) {
				++skipped_busy;
				++i;
				queue_append_pending(dir, &q);
				continue;
			}

			win_swprintf(msg, 160,
				   L"正在优化曲库体积 (%d/%d): %ls",
				   i + 1, q.count, q.items[i]);
			msg[159] = L'\0';
			post_opt_progress(job->hwnd, i, q.count,
					  NULL, NULL, msg);

			if (optimize_one_file(dir, wdir, q.items[i], new_fn,
					      WIN_PATH_CAP, &saved, &busy)) {
				if (saved > 0) {
					++optimized;
					bytes_saved += saved;
				}
				post_opt_progress(job->hwnd, i + 1, q.count,
						  q.items[i], new_fn, NULL);
			} else if (busy) {
				++skipped_busy;
			} else {
				++failed;
			}
			++i;
			/* 每完成一首动态追加期间新导入的待优化音频 */
			queue_append_pending(dir, &q);
		}

		if (InterlockedCompareExchange(&g_stop_req, 0, 0))
			break;
		if (InterlockedCompareExchange(&g_rescan_req, 0, 0) != 0)
			continue;

		InterlockedExchange(&g_running, 0);
		/* 退出前二次校验，消除置 rescan 标志与线程退出间的极窄竞态 */
		if (InterlockedCompareExchange(&g_rescan_req, 0, 0) != 0 &&
		    !InterlockedCompareExchange(&g_stop_req, 0, 0) &&
		    InterlockedCompareExchange(&g_running, 1, 0) == 0)
			continue;
		goto notify;
	}

finish:
	InterlockedExchange(&g_running, 0);
notify:
	queue_free(&q);
	done_ev = calloc(1, sizeof(*done_ev));
	if (done_ev && job->hwnd && IsWindow(job->hwnd)) {
		done_ev->optimized = optimized;
		done_ev->skipped_busy = skipped_busy;
		done_ev->failed = failed;
		done_ev->bytes_saved = bytes_saved;
		if (!PostMessageW(job->hwnd, WM_APP_OPT_DONE, 0,
				  (LPARAM)done_ev))
			free(done_ev);
	} else {
		free(done_ev);
	}
	free(job);
	return 0;
}

bool win_audio_opt_start_library(HWND hwnd, const wchar_t *playing_path)
{
	struct opt_job *job;
	HANDLE th;

	if (!hwnd)
		return false;
	win_audio_opt_set_playing(playing_path);
	if (InterlockedCompareExchange(&g_running, 1, 0) != 0) {
		/* 任务进行中收到新导入：登记重扫，避免丢弃后续音频 */
		InterlockedExchange(&g_rescan_req, 1);
		if (InterlockedCompareExchange(&g_running, 1, 0) != 0)
			return true;
	}
	InterlockedExchange(&g_stop_req, 0);
	InterlockedExchange(&g_rescan_req, 0);

	job = calloc(1, sizeof(*job));
	if (!job) {
		InterlockedExchange(&g_running, 0);
		return false;
	}
	job->hwnd = hwnd;
	th = CreateThread(NULL, 0, opt_worker, job, 0, NULL);
	if (!th) {
		free(job);
		InterlockedExchange(&g_running, 0);
		return false;
	}
	lock_state();
	if (g_worker_thread) {
		CloseHandle(g_worker_thread);
		g_worker_thread = NULL;
	}
	g_worker_thread = th;
	unlock_state();
	return true;
}

bool win_audio_opt_is_running(void)
{
	return InterlockedCompareExchange(&g_running, 0, 0) != 0;
}

void win_audio_opt_request_stop(void)
{
	InterlockedExchange(&g_stop_req, 1);
}

void win_audio_opt_shutdown_wait(DWORD timeout_ms)
{
	HANDLE th = NULL;

	InterlockedExchange(&g_stop_req, 1);
	lock_state();
	th = g_worker_thread;
	g_worker_thread = NULL;
	unlock_state();
	if (th) {
		WaitForSingleObject(th, timeout_ms);
		CloseHandle(th);
	}
}
