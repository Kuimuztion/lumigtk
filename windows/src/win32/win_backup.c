/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 跨端 .lumibak 一键迁移备份（Windows / Linux / Android 互通）
 * 与官方服务器（https://lumigtk.mikutrive.us.ci）更新检测模块。
 *
 * .lumibak v1 二进制流式协议（大端序，零外部依赖）：
 *   [8B "LUMIBAK1"][4B entry_count]
 *   repeat entry_count:
 *     [2B rel_path_len][rel_path UTF-8][8B data_len][raw bytes]
 *   [8B "LUMIEOF1"]
 * 允许白名单相对路径前缀：meta/、covers/、lyrics/、audio/，单文件上限 256MB。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_backup.h"
#include "win_covers.h"
#include "win_lyrics.h"
#include "win_messages.h"

#define BAK_MAGIC	"LUMIBAK1"
#define BAK_EOF		"LUMIEOF1"
#define BAK_MAX_FILE	(256ULL * 1024ULL * 1024ULL)
#define BAK_MAX_ENTRIES	20000U
#define UPDATE_API_URL	L"https://lumigtk.mikutrive.us.ci/api/overview"
#define UPDATE_SITE_URL	L"https://lumigtk.mikutrive.us.ci/#download"

struct bak_entry {
	wchar_t	src_path[WIN_PATH_CAP];
	char	rel_path[512];
	uint64_t size;
};

struct bak_list {
	struct bak_entry	*items;
	int			count;
	int			cap;
};

static void write_be16(FILE *fp, uint16_t v)
{
	uint8_t b[2] = { (uint8_t)(v >> 8), (uint8_t)(v & 0xFF) };

	fwrite(b, 1, 2, fp);
}

static void write_be32(FILE *fp, uint32_t v)
{
	uint8_t b[4] = {
		(uint8_t)(v >> 24), (uint8_t)((v >> 16) & 0xFF),
		(uint8_t)((v >> 8) & 0xFF), (uint8_t)(v & 0xFF),
	};

	fwrite(b, 1, 4, fp);
}

static void write_be64(FILE *fp, uint64_t v)
{
	uint8_t b[8];
	int i;

	for (i = 7; i >= 0; --i) {
		b[i] = (uint8_t)(v & 0xFF);
		v >>= 8;
	}
	fwrite(b, 1, 8, fp);
}

static bool read_be16(FILE *fp, uint16_t *out)
{
	uint8_t b[2];

	if (fread(b, 1, 2, fp) != 2)
		return false;
	*out = (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
	return true;
}

static bool read_be32(FILE *fp, uint32_t *out)
{
	uint8_t b[4];

	if (fread(b, 1, 4, fp) != 4)
		return false;
	*out = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
	       ((uint32_t)b[2] << 8) | b[3];
	return true;
}

static bool read_be64(FILE *fp, uint64_t *out)
{
	uint8_t b[8];
	uint64_t v = 0;
	int i;

	if (fread(b, 1, 8, fp) != 8)
		return false;
	for (i = 0; i < 8; ++i)
		v = (v << 8) | b[i];
	*out = v;
	return true;
}

static void bak_add(struct bak_list *l, const wchar_t *src, const char *rel)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;
	uint64_t sz;
	struct bak_entry *e;

	if (!src || !rel || !*rel || strlen(rel) >= 500)
		return;
	if (!GetFileAttributesExW(src, GetFileExInfoStandard, &fad))
		return;
	if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		return;
	sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
	if (sz > BAK_MAX_FILE)
		return;
	if (l->count >= l->cap) {
		int ncap = l->cap ? l->cap * 2 : 64;
		struct bak_entry *ni = realloc(l->items,
					       (size_t)ncap * sizeof(*ni));

		if (!ni)
			return;
		l->items = ni;
		l->cap = ncap;
	}
	e = &l->items[l->count++];
	memset(e, 0, sizeof(*e));
	win_swprintf(e->src_path, WIN_PATH_CAP, L"%ls", src);
	snprintf(e->rel_path, sizeof(e->rel_path), "%s", rel);
	e->size = sz;
}

static void bak_collect_dir(struct bak_list *l, const wchar_t *dir,
			    const char *prefix)
{
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE hf;

	if (win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir) <= 0)
		return;
	hf = FindFirstFileW(pat, &fd);
	if (hf == INVALID_HANDLE_VALUE)
		return;
	do {
		wchar_t full[WIN_PATH_CAP];
		char *u8;
		char rel[512];

		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		if (!win_is_safe_basename(fd.cFileName))
			continue;
		if (wcsstr(fd.cFileName, L".tmp") != NULL)
			continue;
		if (win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls",
				 dir, fd.cFileName) <= 0)
			continue;
		u8 = win_wide_to_utf8(fd.cFileName);
		if (u8) {
			snprintf(rel, sizeof(rel), "%s/%s", prefix, u8);
			bak_add(l, full, rel);
			free(u8);
		}
	} while (FindNextFileW(hf, &fd));
	FindClose(hf);
}

bool win_backup_export(const wchar_t *dst_path, bool include_audio,
		       int *out_files, wchar_t *err_msg, size_t err_cap)
{
	static const wchar_t *const meta_files[] = {
		L"settings.ini", L"track_order.txt", L"playlists.tsv",
		L"favorites.tsv", L"sources.tsv", L"tags.tsv",
		L"stats.tsv", L"replaygain.tsv",
	};
	struct bak_list list;
	wchar_t cfg_dir[WIN_PATH_CAP];
	wchar_t dir[WIN_PATH_CAP];
	wchar_t tmp_path[WIN_PATH_CAP];
	uint8_t *io_buf = NULL;
	FILE *fp = NULL;
	bool ok = false;
	int i;

	memset(&list, 0, sizeof(list));
	if (!dst_path || !*dst_path || !win_config_dir(cfg_dir, WIN_PATH_CAP)) {
		if (err_msg)
			win_swprintf(err_msg, err_cap, L"导出路径或配置目录无效");
		return false;
	}

	for (i = 0; i < (int)(sizeof(meta_files) / sizeof(meta_files[0]));
	     ++i) {
		wchar_t p[WIN_PATH_CAP];
		char *u8 = win_wide_to_utf8(meta_files[i]);
		char rel[256];

		win_swprintf(p, WIN_PATH_CAP, L"%ls\\%ls", cfg_dir,
			     meta_files[i]);
		if (u8) {
			snprintf(rel, sizeof(rel), "meta/%s", u8);
			bak_add(&list, p, rel);
			free(u8);
		}
	}
	if (win_covers_dir(dir, WIN_PATH_CAP))
		bak_collect_dir(&list, dir, "covers");
	if (win_lyrics_dir(dir, WIN_PATH_CAP))
		bak_collect_dir(&list, dir, "lyrics");
	if (include_audio && win_audio_dir(dir, WIN_PATH_CAP))
		bak_collect_dir(&list, dir, "audio");

	io_buf = malloc(65536);
	if (!io_buf)
		goto cleanup;
	win_swprintf(tmp_path, WIN_PATH_CAP, L"%ls.tmp", dst_path);
	fp = _wfopen(tmp_path, L"wb");
	if (!fp) {
		if (err_msg)
			win_swprintf(err_msg, err_cap, L"无法创建备份文件");
		goto cleanup;
	}
	fwrite(BAK_MAGIC, 1, 8, fp);
	write_be32(fp, (uint32_t)list.count);

	for (i = 0; i < list.count; ++i) {
		FILE *sf = _wfopen(list.items[i].src_path, L"rb");
		uint16_t plen = (uint16_t)strlen(list.items[i].rel_path);
		uint64_t rem = list.items[i].size;

		if (!sf) {
			write_be16(fp, plen);
			fwrite(list.items[i].rel_path, 1, plen, fp);
			write_be64(fp, 0);
			continue;
		}
		write_be16(fp, plen);
		fwrite(list.items[i].rel_path, 1, plen, fp);
		write_be64(fp, rem);
		while (rem > 0) {
			size_t want = rem > 65536 ? 65536 : (size_t)rem;
			size_t nr = fread(io_buf, 1, want, sf);

			if (nr == 0)
				break;
			fwrite(io_buf, 1, nr, fp);
			rem -= nr;
		}
		fclose(sf);
		while (rem > 0) {
			uint8_t zero = 0;

			fwrite(&zero, 1, 1, fp);
			--rem;
		}
	}
	fwrite(BAK_EOF, 1, 8, fp);
	ok = win_atomic_fclose_replace(fp, tmp_path, dst_path);
	fp = NULL;
	if (ok && out_files)
		*out_files = list.count;
	else if (!ok && err_msg)
		win_swprintf(err_msg, err_cap, L"写入备份文件失败");

cleanup:
	if (fp) {
		fclose(fp);
		DeleteFileW(tmp_path);
	}
	free(io_buf);
	free(list.items);
	return ok;
}

static bool resolve_restore_target(const char *rel, wchar_t *out, size_t cap)
{
	const char *slash;
	wchar_t dir[WIN_PATH_CAP];
	wchar_t *wname;
	bool ok = false;

	if (!rel || !*rel || strchr(rel, '\\') || strstr(rel, ".."))
		return false;
	slash = strchr(rel, '/');
	if (!slash || strchr(slash + 1, '/') != NULL)
		return false;
	wname = win_utf8_to_wide(slash + 1);
	if (!wname || !win_is_safe_basename(wname)) {
		free(wname);
		return false;
	}
	if (strncmp(rel, "meta/", 5) == 0) {
		/* 仅恢复白名单元数据文件名，防止覆盖未知文件 */
		if (_wcsicmp(wname, L"playlists.tsv") == 0 ||
		    _wcsicmp(wname, L"favorites.tsv") == 0 ||
		    _wcsicmp(wname, L"track_order.txt") == 0 ||
		    _wcsicmp(wname, L"sources.tsv") == 0 ||
		    _wcsicmp(wname, L"tags.tsv") == 0 ||
		    _wcsicmp(wname, L"stats.tsv") == 0 ||
		    _wcsicmp(wname, L"replaygain.tsv") == 0 ||
		    _wcsicmp(wname, L"settings.ini") == 0) {
			ok = win_config_dir(dir, WIN_PATH_CAP) &&
			     win_swprintf(out, cap, L"%ls\\%ls", dir,
					  wname) > 0;
		}
	} else if (strncmp(rel, "covers/", 7) == 0) {
		ok = win_covers_dir(dir, WIN_PATH_CAP) &&
		     win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	} else if (strncmp(rel, "lyrics/", 7) == 0) {
		ok = win_lyrics_dir(dir, WIN_PATH_CAP) &&
		     win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	} else if (strncmp(rel, "audio/", 6) == 0) {
		ok = win_is_supported_audio(wname) &&
		     win_audio_dir(dir, WIN_PATH_CAP) &&
		     win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	}
	free(wname);
	return ok;
}

bool win_backup_import(const wchar_t *src_path, int *out_files,
		       wchar_t *err_msg, size_t err_cap)
{
	FILE *fp = NULL;
	uint8_t *io_buf = NULL;
	char magic[8];
	uint32_t count = 0;
	uint32_t i;
	int restored = 0;
	bool ok = false;

	if (!src_path || !*src_path)
		return false;
	fp = _wfopen(src_path, L"rb");
	if (!fp) {
		if (err_msg)
			win_swprintf(err_msg, err_cap, L"无法打开备份文件");
		return false;
	}
	if (fread(magic, 1, 8, fp) != 8 || memcmp(magic, BAK_MAGIC, 8) != 0) {
		if (err_msg)
			win_swprintf(err_msg, err_cap, L"无效的 .lumibak 备份文件");
		goto cleanup;
	}
	if (!read_be32(fp, &count) || count > BAK_MAX_ENTRIES) {
		if (err_msg)
			win_swprintf(err_msg, err_cap, L"备份文件条目数量异常");
		goto cleanup;
	}
	io_buf = malloc(65536);
	if (!io_buf)
		goto cleanup;

	for (i = 0; i < count; ++i) {
		uint16_t plen = 0;
		uint64_t dlen = 0;
		char rel[512];
		wchar_t dst[WIN_PATH_CAP];
		wchar_t tmp[WIN_PATH_CAP];
		bool valid;
		FILE *df = NULL;
		uint64_t rem;

		if (!read_be16(fp, &plen) || plen == 0 || plen >= sizeof(rel)) {
			if (err_msg)
				win_swprintf(err_msg, err_cap,
					     L"备份文件结构损坏");
			goto cleanup;
		}
		if (fread(rel, 1, plen, fp) != plen)
			goto cleanup;
		rel[plen] = '\0';
		if (!read_be64(fp, &dlen) || dlen > BAK_MAX_FILE)
			goto cleanup;

		valid = resolve_restore_target(rel, dst, WIN_PATH_CAP);
		if (valid) {
			win_swprintf(tmp, WIN_PATH_CAP, L"%ls.bak_tmp", dst);
			df = _wfopen(tmp, L"wb");
		}
		rem = dlen;
		while (rem > 0) {
			size_t want = rem > 65536 ? 65536 : (size_t)rem;
			size_t nr = fread(io_buf, 1, want, fp);

			if (nr != want) {
				if (df) {
					fclose(df);
					DeleteFileW(tmp);
				}
				if (err_msg)
					win_swprintf(err_msg, err_cap,
						     L"备份文件提前截断");
				goto cleanup;
			}
			if (df)
				fwrite(io_buf, 1, nr, df);
			rem -= nr;
		}
		if (df) {
			if (win_atomic_fclose_replace(df, tmp, dst))
				++restored;
		}
	}
	if (fread(magic, 1, 8, fp) != 8 || memcmp(magic, BAK_EOF, 8) != 0) {
		if (err_msg)
			win_swprintf(err_msg, err_cap, L"备份尾部校验失败");
		goto cleanup;
	}
	ok = true;
	if (out_files)
		*out_files = restored;

cleanup:
	free(io_buf);
	if (fp)
		fclose(fp);
	return ok;
}

/* ---------- 官方服务器更新检测 ---------- */

static int parse_semver_tuple(const wchar_t *v, int out[3])
{
	const wchar_t *p = v;

	out[0] = out[1] = out[2] = 0;
	if (!p)
		return 0;
	while (*p == L'v' || *p == L'V' || *p == L' ')
		++p;
	return swscanf(p, L"%d.%d.%d", &out[0], &out[1], &out[2]);
}

static bool version_is_newer(const wchar_t *remote, const wchar_t *local)
{
	int rv[3];
	int lv[3];
	int i;

	if (parse_semver_tuple(remote, rv) < 2)
		return false;
	parse_semver_tuple(local, lv);
	for (i = 0; i < 3; ++i) {
		if (rv[i] != lv[i])
			return rv[i] > lv[i];
	}
	return false;
}

static bool extract_win_version_from_json(const char *json, wchar_t *out_ver,
					  size_t ver_cap)
{
	const char *p;
	const char *vkey;
	const char *q1;
	const char *q2;
	char buf[32];
	size_t len;
	wchar_t *w;

	if (!json)
		return false;
	p = strstr(json, "\"id\":\"windows\"");
	if (!p)
		p = strstr(json, "\"id\": \"windows\"");
	if (!p)
		return false;
	vkey = strstr(p, "\"version\"");
	if (!vkey || vkey - p > 400)
		return false;
	q1 = strchr(vkey + 9, '"');
	if (!q1)
		return false;
	q2 = strchr(q1 + 1, '"');
	if (!q2 || q2 <= q1 + 1)
		return false;
	len = (size_t)(q2 - (q1 + 1));
	if (len >= sizeof(buf))
		len = sizeof(buf) - 1;
	memcpy(buf, q1 + 1, len);
	buf[len] = '\0';
	w = win_utf8_to_wide(buf);
	if (!w)
		return false;
	win_swprintf(out_ver, ver_cap, L"%ls", w);
	free(w);
	return out_ver[0] != L'\0';
}

static DWORD WINAPI update_check_worker(LPVOID arg)
{
	HWND hwnd = (HWND)arg;
	const wchar_t *argv[10];
	char *out = NULL;
	struct win_update_check_res *res;

	res = calloc(1, sizeof(*res));
	if (!res)
		return 0;
	win_swprintf(res->current_ver, 32, L"v%ls", WIN_APP_VERSION);
	win_swprintf(res->download_url, 256, L"%ls", UPDATE_SITE_URL);

	argv[0] = L"curl";
	argv[1] = L"-fsSL";
	argv[2] = L"--max-redirs";
	argv[3] = L"0";
	argv[4] = L"--connect-timeout";
	argv[5] = L"8";
	argv[6] = L"--max-time";
	argv[7] = L"12";
	argv[8] = UPDATE_API_URL;
	argv[9] = NULL;

	if (win_run_command(argv, &out) &&
	    extract_win_version_from_json(out, res->latest_ver, 32)) {
		res->ok = true;
		res->has_update = version_is_newer(res->latest_ver,
						   res->current_ver);
		if (res->has_update) {
			win_swprintf(res->summary, 256,
				     L"发现新版本 %ls（当前 %ls），可前往官方服务器直链更新。",
				     res->latest_ver, res->current_ver);
		} else {
			win_swprintf(res->summary, 256,
				     L"当前已是最新版本 %ls（官方线上 %ls）。",
				     res->current_ver, res->latest_ver);
		}
	} else {
		res->ok = false;
		win_swprintf(res->summary, 256,
			     L"连接官方服务器失败，请检查网络后重试。");
	}
	free(out);
	if (!PostMessageW(hwnd, WM_APP_UPDATE_CHECK_DONE, 0, (LPARAM)res))
		free(res);
	return 0;
}

bool win_update_check_async(HWND hwnd)
{
	HANDLE th;

	if (!hwnd)
		return false;
	th = CreateThread(NULL, 0, update_check_worker, hwnd, 0, NULL);
	if (!th)
		return false;
	CloseHandle(th);
	return true;
}
