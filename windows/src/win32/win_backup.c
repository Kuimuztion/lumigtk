/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 跨端 .lumibak 一键迁移备份（Windows / Linux / Android 互通）
 * 与官方服务器（https://lumigtk.mikutrive.us.ci）更新检测、完整说明解析及自动更新安装模块。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_backup.h"
#include "win_covers.h"
#include "win_lyrics.h"
#include "win_messages.h"
#include "win_playlists.h"

#define BAK_MAGIC		"LUMIBAK1"
#define BAK_EOF			"LUMIEOF1"
#define BAK_MAX_FILE		(256ULL * 1024ULL * 1024ULL)
#define BAK_MAX_TOTAL		(4ULL * 1024ULL * 1024ULL * 1024ULL)
#define BAK_MAX_ENTRIES		20000U

#define UPDATE_FAST_URL		L"https://lumigtk.mikutrive.us.ci/api/update-check?platform=windows"
#define UPDATE_API_URL		L"https://lumigtk.mikutrive.us.ci/api/overview"
#define UPDATE_DL_META_URL	L"https://lumigtk.mikutrive.us.ci/source/downloads.json"
#define UPDATE_RELEASES_URL	L"https://lumigtk.mikutrive.us.ci/source/releases.json"
#define UPDATE_RELEASES_FALL	L"https://lumigtk.mikutrive.us.ci/api/releases"
#define UPDATE_SITE_URL		L"https://lumigtk.mikutrive.us.ci/#download"
#define UPDATE_DL_PREFIX	L"https://lumigtk.mikutrive.us.ci/downloads/"

struct bak_entry {
	wchar_t		src_path[WIN_PATH_CAP];
	char		rel_path[512];
	uint64_t	size;
};

struct bak_list {
	struct bak_entry	*items;
	int			count;
	int			cap;
};

static wchar_t g_upd_verified_path[WIN_PATH_CAP];
static wchar_t g_upd_verified_sha256[65];
static volatile LONG g_upd_verified_lock;

static void record_verified_installer(const wchar_t *path,
				      const wchar_t *sha256)
{
	while (InterlockedCompareExchange(&g_upd_verified_lock, 1, 0) != 0)
		Sleep(0);
	win_swprintf(g_upd_verified_path, WIN_PATH_CAP, L"%ls",
		     path ? path : L"");
	win_swprintf(g_upd_verified_sha256, 65, L"%ls", sha256 ? sha256 : L"");
	InterlockedExchange(&g_upd_verified_lock, 0);
}

static bool get_verified_installer_sha(const wchar_t *canon_path,
				       wchar_t out_sha[65])
{
	bool match = false;

	out_sha[0] = L'\0';
	while (InterlockedCompareExchange(&g_upd_verified_lock, 1, 0) != 0)
		Sleep(0);
	if (g_upd_verified_path[0] && g_upd_verified_sha256[0] &&
	    _wcsicmp(g_upd_verified_path, canon_path) == 0) {
		win_swprintf(out_sha, 65, L"%ls", g_upd_verified_sha256);
		match = true;
	}
	InterlockedExchange(&g_upd_verified_lock, 0);
	return match;
}

static bool is_under_updates_dir(const wchar_t *canon_path)
{
	wchar_t local_app[WIN_PATH_CAP] = { 0 };
	wchar_t upd_dir[WIN_PATH_CAP] = { 0 };
	wchar_t upd_canon[WIN_PATH_CAP] = { 0 };
	size_t dlen;

	if (GetEnvironmentVariableW(L"LOCALAPPDATA", local_app,
				    WIN_PATH_CAP) == 0)
		return false;
	if (win_swprintf(upd_dir, WIN_PATH_CAP, L"%ls\\lumigtk\\updates\\",
			 local_app) <= 0)
		return false;
	if (GetFullPathNameW(upd_dir, WIN_PATH_CAP, upd_canon, NULL) == 0)
		return false;
	dlen = wcslen(upd_canon);
	if (dlen == 0)
		return false;
	return _wcsnicmp(canon_path, upd_canon, dlen) == 0;
}

static bool write_be16(FILE *fp, uint16_t v)
{
	uint8_t b[2] = { (uint8_t)(v >> 8), (uint8_t)(v & 0xFF) };

	return fwrite(b, 1, 2, fp) == 2;
}

static bool write_be32(FILE *fp, uint32_t v)
{
	uint8_t b[4] = {
		(uint8_t)(v >> 24), (uint8_t)((v >> 16) & 0xFF),
		(uint8_t)((v >> 8) & 0xFF), (uint8_t)(v & 0xFF),
	};

	return fwrite(b, 1, 4, fp) == 4;
}

static bool write_be64(FILE *fp, uint64_t v)
{
	uint8_t b[8];
	int i;

	for (i = 7; i >= 0; --i) {
		b[i] = (uint8_t)(v & 0xFF);
		v >>= 8;
	}
	return fwrite(b, 1, 8, fp) == 8;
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

static bool is_allowed_image_ext(const wchar_t *name)
{
	const wchar_t *dot = name ? wcsrchr(name, L'.') : NULL;

	if (!dot)
		return false;
	return _wcsicmp(dot, L".jpg") == 0 || _wcsicmp(dot, L".jpeg") == 0 ||
	       _wcsicmp(dot, L".png") == 0 || _wcsicmp(dot, L".webp") == 0 ||
	       _wcsicmp(dot, L".bmp") == 0;
}

static bool is_allowed_lrc_ext(const wchar_t *name)
{
	const wchar_t *dot = name ? wcsrchr(name, L'.') : NULL;

	return dot && _wcsicmp(dot, L".lrc") == 0;
}

static void bak_add(struct bak_list *l, const wchar_t *src, const char *rel)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;
	uint64_t sz;
	struct bak_entry *e;

	if (!src || !rel || !*rel || strlen(rel) >= 500)
		return;
	if ((uint32_t)l->count >= BAK_MAX_ENTRIES)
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
		L"home_covers.tsv", L"favorites.tsv", L"sources.tsv",
		L"tags.tsv", L"stats.tsv", L"replaygain.tsv",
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
	if (win_playlists_dir(dir, WIN_PATH_CAP))
		bak_collect_dir(&list, dir, "playlists");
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
	if (fwrite(BAK_MAGIC, 1, 8, fp) != 8 ||
	    !write_be32(fp, (uint32_t)list.count))
		goto write_fail;

	for (i = 0; i < list.count; ++i) {
		FILE *sf = _wfopen(list.items[i].src_path, L"rb");
		uint16_t plen = (uint16_t)strlen(list.items[i].rel_path);
		uint64_t rem = list.items[i].size;

		if (!write_be16(fp, plen) ||
		    fwrite(list.items[i].rel_path, 1, plen, fp) != plen) {
			if (sf)
				fclose(sf);
			goto write_fail;
		}
		if (!sf) {
			if (!write_be64(fp, 0))
				goto write_fail;
			continue;
		}
		if (!write_be64(fp, rem)) {
			fclose(sf);
			goto write_fail;
		}
		while (rem > 0) {
			size_t want = rem > 65536 ? 65536 : (size_t)rem;
			size_t nr = fread(io_buf, 1, want, sf);

			if (nr == 0) {
				fclose(sf);
				goto write_fail;
			}
			if (fwrite(io_buf, 1, nr, fp) != nr) {
				fclose(sf);
				goto write_fail;
			}
			rem -= nr;
		}
		fclose(sf);
	}
	if (fwrite(BAK_EOF, 1, 8, fp) != 8)
		goto write_fail;
	ok = win_atomic_fclose_replace(fp, tmp_path, dst_path);
	fp = NULL;
	if (ok && out_files)
		*out_files = list.count;
	else if (!ok && err_msg)
		win_swprintf(err_msg, err_cap, L"写入备份文件失败");
	goto cleanup;

write_fail:
	if (err_msg)
		win_swprintf(err_msg, err_cap, L"磁盘空间不足或写入备份失败");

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
		if (_wcsicmp(wname, L"playlists.tsv") == 0 ||
		    _wcsicmp(wname, L"home_covers.tsv") == 0 ||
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
		ok = is_allowed_image_ext(wname) &&
		     win_covers_dir(dir, WIN_PATH_CAP) &&
		     win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	} else if (strncmp(rel, "playlists/", 10) == 0) {
		ok = is_allowed_image_ext(wname) &&
		     win_playlists_dir(dir, WIN_PATH_CAP) &&
		     win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	} else if (strncmp(rel, "lyrics/", 7) == 0) {
		ok = is_allowed_lrc_ext(wname) &&
		     win_lyrics_dir(dir, WIN_PATH_CAP) &&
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
	uint64_t total_bytes = 0;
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
		if (!read_be64(fp, &dlen) || dlen > BAK_MAX_FILE ||
		    total_bytes + dlen > BAK_MAX_TOTAL) {
			if (err_msg)
				win_swprintf(err_msg, err_cap,
					     L"备份文件总大小超出安全上限");
			goto cleanup;
		}
		total_bytes += dlen;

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
			if (df && fwrite(io_buf, 1, nr, df) != nr) {
				fclose(df);
				DeleteFileW(tmp);
				if (err_msg)
					win_swprintf(err_msg, err_cap,
						     L"磁盘空间不足，恢复中断");
				goto cleanup;
			}
			rem -= nr;
		}
		if (df) {
			bool is_img = strncmp(rel, "covers/", 7) == 0 ||
				      strncmp(rel, "playlists/", 10) == 0;

			if (ferror(df) || fflush(df) != 0 || fclose(df) != 0) {
				DeleteFileW(tmp);
			} else if (is_img && !win_is_safe_image_file(tmp)) {
				DeleteFileW(tmp);
			} else if (MoveFileExW(tmp, dst,
					       MOVEFILE_REPLACE_EXISTING)) {
				++restored;
			} else {
				DeleteFileW(tmp);
			}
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

/* ---------- 官方服务器更新检测、完整说明解析与自动下载安装 ---------- */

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

/* 解析当前引号起始处的 JSON 字符串，完整处理 \n / \" / \\ / \uXXXX 转 UTF-8 */
static char *parse_json_string_at(const char *quote_start, size_t max_bytes)
{
	const char *p = quote_start;
	char *out;
	size_t o = 0;

	if (!p || *p != '"')
		return NULL;
	++p;
	out = malloc(max_bytes + 8);
	if (!out)
		return NULL;
	while (*p && *p != '"' && o + 4 < max_bytes) {
		if (*p == '\\' && p[1]) {
			++p;
			switch (*p) {
			case 'n':
				out[o++] = '\n';
				++p;
				break;
			case 'r':
				++p;
				break;
			case 't':
				out[o++] = '\t';
				++p;
				break;
			case '"':
			case '\\':
			case '/':
				out[o++] = *p++;
				break;
			case 'u':
				if (isxdigit((unsigned char)p[1]) &&
				    isxdigit((unsigned char)p[2]) &&
				    isxdigit((unsigned char)p[3]) &&
				    isxdigit((unsigned char)p[4])) {
					char hx[5] = { p[1], p[2], p[3], p[4],
						       '\0' };
					uint32_t cp =
						(uint32_t)strtoul(hx, NULL,
								  16);

					p += 5;
					/* 合并 UTF-16 代理对，完整保留 Emoji 与生僻字 */
					if (cp >= 0xD800U && cp <= 0xDBFFU &&
					    p[0] == '\\' && p[1] == 'u' &&
					    isxdigit((unsigned char)p[2]) &&
					    isxdigit((unsigned char)p[3]) &&
					    isxdigit((unsigned char)p[4]) &&
					    isxdigit((unsigned char)p[5])) {
						char lx[5] = { p[2], p[3],
							       p[4], p[5],
							       '\0' };
						uint32_t lo = (uint32_t)strtoul(
							lx, NULL, 16);

						if (lo >= 0xDC00U &&
						    lo <= 0xDFFFU) {
							cp = 0x10000U +
							     (((cp - 0xD800U)
							       << 10) |
							      (lo - 0xDC00U));
							p += 6;
						}
					}
					if (cp < 0x80U) {
						out[o++] = (char)cp;
					} else if (cp < 0x800U) {
						out[o++] = (char)(0xC0U |
								  (cp >> 6));
						out[o++] = (char)(0x80U |
								  (cp & 0x3FU));
					} else if (cp < 0x10000U) {
						if (cp < 0xD800U ||
						    cp > 0xDFFFU) {
							out[o++] = (char)(
								0xE0U |
								(cp >> 12));
							out[o++] = (char)(
								0x80U |
								((cp >> 6) &
								 0x3FU));
							out[o++] = (char)(
								0x80U |
								(cp & 0x3FU));
						}
					} else if (cp <= 0x10FFFFU) {
						out[o++] = (char)(0xF0U |
								  (cp >> 18));
						out[o++] = (char)(0x80U |
								  ((cp >> 12) &
								   0x3FU));
						out[o++] = (char)(0x80U |
								  ((cp >> 6) &
								   0x3FU));
						out[o++] = (char)(0x80U |
								  (cp & 0x3FU));
					}
				} else {
					++p;
				}
				break;
			default:
				out[o++] = *p++;
				break;
			}
		} else {
			out[o++] = *p++;
		}
	}
	out[o] = '\0';
	return out;
}

static char *extract_json_str_field(const char *scope, const char *key,
				    size_t max_dist, size_t max_len)
{
	char pat[80];
	const char *k;
	const char *colon;
	const char *q;

	if (!scope || !key)
		return NULL;
	snprintf(pat, sizeof(pat), "\"%s\"", key);
	k = strstr(scope, pat);
	if (!k || (max_dist > 0 && (size_t)(k - scope) > max_dist))
		return NULL;
	colon = strchr(k + strlen(pat), ':');
	if (!colon)
		return NULL;
	q = colon + 1;
	while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')
		++q;
	if (*q != '"')
		return NULL;
	return parse_json_string_at(q, max_len);
}

static uint64_t extract_json_u64_field(const char *scope, const char *key,
				       size_t max_dist)
{
	char pat[80];
	const char *k;
	const char *colon;

	if (!scope || !key)
		return 0;
	snprintf(pat, sizeof(pat), "\"%s\"", key);
	k = strstr(scope, pat);
	if (!k || (max_dist > 0 && (size_t)(k - scope) > max_dist))
		return 0;
	colon = strchr(k + strlen(pat), ':');
	if (!colon)
		return 0;
	++colon;
	while (*colon == ' ' || *colon == '\t')
		++colon;
	return strtoull(colon, NULL, 10);
}

/* 将 Markdown Release Notes 轻量清理为适合原生滚动文本框展示的清晰排版 */
static void format_release_notes_wide(const char *utf8_md, wchar_t *out,
				      size_t out_cap)
{
	wchar_t *raw;
	size_t o = 0;
	const wchar_t *p;
	bool at_line_start = true;

	if (!out || out_cap == 0)
		return;
	out[0] = L'\0';
	if (!utf8_md || !*utf8_md)
		return;
	raw = win_utf8_to_wide(utf8_md);
	if (!raw)
		return;

	p = raw;
	while (*p && o + 4 < out_cap) {
		if (at_line_start) {
			while (*p == L' ')
				++p;
			if (*p == L'#') {
				while (*p == L'#')
					++p;
				while (*p == L' ')
					++p;
				if (o > 0 && out[o - 1] != L'\n')
					out[o++] = L'\n';
				out[o++] = L'▌';
				out[o++] = L' ';
				at_line_start = false;
				continue;
			}
			if ((*p == L'-' || *p == L'*') && p[1] == L' ') {
				out[o++] = L' ';
				out[o++] = L'•';
				out[o++] = L' ';
				p += 2;
				at_line_start = false;
				continue;
			}
			if (wcsncmp(p, L"---", 3) == 0 &&
			    (p[3] == L'\n' || p[3] == L'\0')) {
				p += 3;
				if (*p == L'\n')
					++p;
				continue;
			}
		}
		if (p[0] == L'*' && p[1] == L'*') {
			p += 2;
			continue;
		}
		if (*p == L'`') {
			++p;
			continue;
		}
		if (*p == L'\r') {
			++p;
			continue;
		}
		at_line_start = (*p == L'\n');
		out[o++] = *p++;
	}
	out[o] = L'\0';
	free(raw);
}

static bool fetch_json_https(const wchar_t *url, char **out_text)
{
	const wchar_t *argv[12];

	argv[0] = L"curl";
	argv[1] = L"-fsSL";
	argv[2] = L"--proto";
	argv[3] = L"=https";
	argv[4] = L"--max-redirs";
	argv[5] = L"0";
	argv[6] = L"--connect-timeout";
	argv[7] = L"8";
	argv[8] = L"--max-time";
	argv[9] = L"12";
	argv[10] = url;
	argv[11] = NULL;
	return win_run_command(argv, out_text) && out_text && *out_text &&
	       **out_text;
}

static bool extract_win_version_from_json(const char *json, wchar_t *out_ver,
					  size_t ver_cap)
{
	const char *p;
	char *v;
	wchar_t *w;

	if (!json)
		return false;
	p = strstr(json, "\"id\":\"windows\"");
	if (!p)
		p = strstr(json, "\"id\": \"windows\"");
	if (!p)
		return false;
	v = extract_json_str_field(p, "version", 400, 32);
	if (!v)
		return false;
	w = win_utf8_to_wide(v);
	free(v);
	if (!w)
		return false;
	win_swprintf(out_ver, ver_cap, L"%ls", w);
	free(w);
	return out_ver[0] != L'\0';
}

static bool is_valid_sha256_hex_w(const wchar_t *s)
{
	size_t i;

	if (!s || wcslen(s) != 64)
		return false;
	for (i = 0; i < 64; ++i) {
		wchar_t c = s[i];

		if (!((c >= L'0' && c <= L'9') ||
		      (c >= L'a' && c <= L'f') ||
		      (c >= L'A' && c <= L'F')))
			return false;
	}
	return true;
}

static void parse_win_asset_scope(const char *scope,
				  struct win_update_check_res *res)
{
	char *name = NULL;
	char *sha = NULL;
	char *edge = NULL;

	if (!scope || !res)
		return;
	name = extract_json_str_field(scope, "name", 600, 128);
	sha = extract_json_str_field(scope, "sha256", 600, 72);
	edge = extract_json_str_field(scope, "edgeUrl", 600, 300);
	res->asset_size = extract_json_u64_field(scope, "size", 600);

	if (name && sha && edge && strncmp(edge, "/downloads/", 11) == 0) {
		wchar_t *wn = win_utf8_to_wide(name);
		wchar_t *ws = win_utf8_to_wide(sha);
		wchar_t *we = win_utf8_to_wide(edge);

		if (wn && ws && we && win_is_safe_basename(wn) &&
		    is_valid_sha256_hex_w(ws)) {
			win_swprintf(res->asset_name, 128, L"%ls", wn);
			win_swprintf(res->asset_sha256, 65, L"%ls", ws);
			win_swprintf(res->asset_url, 512,
				     L"https://lumigtk.mikutrive.us.ci%ls", we);
		}
		free(wn);
		free(ws);
		free(we);
	}
	free(name);
	free(sha);
	free(edge);
}

static void parse_win_download_meta(const char *dl_json,
				    struct win_update_check_res *res)
{
	const char *latest;
	const char *win_blk;

	if (!dl_json || !res)
		return;
	latest = strstr(dl_json, "\"latestByPlatform\"");
	if (!latest)
		return;
	win_blk = strstr(latest, "\"windows\"");
	if (!win_blk)
		return;
	parse_win_asset_scope(win_blk, res);
}

static void parse_release_notes_json(const char *rel_json,
				     struct win_update_check_res *res)
{
	const char *arr;
	const char *entry = NULL;
	char *ver_u8 = NULL;
	char *title = NULL;
	char *pub = NULL;
	char *body = NULL;

	if (!rel_json || !res)
		return;
	arr = strstr(rel_json, "\"releases\"");
	if (!arr)
		arr = rel_json;
	ver_u8 = win_wide_to_utf8(res->latest_ver);
	if (ver_u8 && *ver_u8) {
		char tag_pat[64];

		snprintf(tag_pat, sizeof(tag_pat), "\"tag\":\"%s\"", ver_u8);
		entry = strstr(arr, tag_pat);
		if (!entry) {
			snprintf(tag_pat, sizeof(tag_pat), "\"tag\": \"%s\"",
				 ver_u8);
			entry = strstr(arr, tag_pat);
		}
	}
	free(ver_u8);
	if (!entry)
		entry = strchr(arr, '{');
	if (!entry)
		return;

	title = extract_json_str_field(entry, "name", 600, 128);
	pub = extract_json_str_field(entry, "published", 600, 32);
	if (!pub)
		pub = extract_json_str_field(entry, "publishedAt", 600, 32);
	body = extract_json_str_field(entry, "body", 2000, 16384);

	if (title) {
		wchar_t *wt = win_utf8_to_wide(title);

		if (wt) {
			win_swprintf(res->release_title, 128, L"%ls", wt);
			free(wt);
		}
	}
	if (pub) {
		wchar_t *wp = win_utf8_to_wide(pub);

		if (wp) {
			win_swprintf(res->published, 32, L"%.10ls", wp);
			free(wp);
		}
	}
	if (body && *body)
		format_release_notes_wide(body, res->release_notes,
					  WIN_UPDATE_NOTES_CAP);

	free(title);
	free(pub);
	free(body);
}

static bool try_parse_fast_update_json(const char *json,
				       struct win_update_check_res *res)
{
	char *ver = NULL;
	wchar_t *wv = NULL;
	const char *asset_blk;
	const char *rel_blk;

	if (!json || !res)
		return false;
	ver = extract_json_str_field(json, "version", 240, 32);
	if (!ver)
		return false;
	wv = win_utf8_to_wide(ver);
	free(ver);
	if (!wv || !*wv) {
		free(wv);
		return false;
	}
	win_swprintf(res->latest_ver, 32, L"%ls", wv);
	free(wv);
	res->ok = true;
	res->has_update = version_is_newer(res->latest_ver, res->current_ver);
	if (!res->has_update)
		return true;

	asset_blk = strstr(json, "\"asset\"");
	if (asset_blk)
		parse_win_asset_scope(asset_blk, res);
	rel_blk = strstr(json, "\"release\"");
	if (rel_blk)
		parse_release_notes_json(rel_blk, res);
	return true;
}

static DWORD WINAPI update_check_worker(LPVOID arg)
{
	HWND hwnd = (HWND)arg;
	char *fast_json = NULL;
	char *ov_json = NULL;
	char *dl_json = NULL;
	char *rel_json = NULL;
	struct win_update_check_res *res;

	res = calloc(1, sizeof(*res));
	if (!res)
		return 0;
	win_swprintf(res->current_ver, 32, L"v%ls", WIN_APP_VERSION);
	win_swprintf(res->download_url, 256, L"%ls", UPDATE_SITE_URL);

	/* 优先单次请求极速边缘接口（1 次 TLS 握手即可返回版本、包校验与更新说明） */
	if (fetch_json_https(UPDATE_FAST_URL, &fast_json) &&
	    try_parse_fast_update_json(fast_json, res)) {
		/* ok & has_update 已填充 */
	} else if (fetch_json_https(UPDATE_API_URL, &ov_json) &&
		   extract_win_version_from_json(ov_json, res->latest_ver, 32)) {
		res->ok = true;
		res->has_update = version_is_newer(res->latest_ver,
						   res->current_ver);
		if (res->has_update) {
			if (fetch_json_https(UPDATE_DL_META_URL, &dl_json))
				parse_win_download_meta(dl_json, res);
			if (!fetch_json_https(UPDATE_RELEASES_URL, &rel_json)) {
				free(rel_json);
				rel_json = NULL;
				fetch_json_https(UPDATE_RELEASES_FALL,
						 &rel_json);
			}
			if (rel_json)
				parse_release_notes_json(rel_json, res);
		}
	}

	if (res->ok) {
		if (res->has_update) {
			if (!res->release_notes[0])
				win_swprintf(res->release_notes,
					     WIN_UPDATE_NOTES_CAP,
					     L"暂无详细更新日志，可前往官方服务器查看完整发布记录。");
			win_swprintf(res->summary, 256,
				     L"发现新版本 %ls（当前 %ls），点击下方按钮可自动下载校验并升级。",
				     res->latest_ver, res->current_ver);
		} else {
			res->release_notes[0] = L'\0';
			win_swprintf(res->summary, 256,
				     L"当前已是最新版本 %ls（官方线上 %ls）。",
				     res->current_ver, res->latest_ver);
		}
	} else {
		win_swprintf(res->summary, 256,
			     L"连接官方服务器失败，请检查网络后重试。");
	}
	free(fast_json);
	free(ov_json);
	free(dl_json);
	free(rel_json);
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

/* ---------- Windows 自动下载 + 强制 SHA-256 校验 + 静默安装 ---------- */

struct update_dl_job {
	HWND		notify_hwnd;
	wchar_t		asset_url[512];
	wchar_t		asset_name[128];
	wchar_t		expected_sha256[65];
	uint64_t	expected_size;
};

static volatile LONG g_upd_dl_cancel;
static volatile LONG g_upd_dl_busy;

static bool ct_eq_hex64_w(const wchar_t *a, const wchar_t *b)
{
	unsigned int diff = 0;
	int i;

	if (!a || !b || wcslen(a) != 64 || wcslen(b) != 64)
		return false;
	for (i = 0; i < 64; ++i) {
		wchar_t ca = towupper(a[i]);
		wchar_t cb = towupper(b[i]);

		diff |= (unsigned int)(ca ^ cb);
	}
	return diff == 0;
}

static bool is_valid_pe_exe(const wchar_t *path)
{
	FILE *fp = _wfopen(path, L"rb");
	uint8_t hdr[2] = { 0, 0 };
	bool ok = false;

	if (!fp)
		return false;
	if (fread(hdr, 1, 2, fp) == 2 && hdr[0] == 'M' && hdr[1] == 'Z')
		ok = true;
	fclose(fp);
	return ok;
}

static void post_dl_progress(HWND hwnd, uint64_t cur, uint64_t total,
			     const wchar_t *status)
{
	struct win_update_dl_prog *p = calloc(1, sizeof(*p));

	if (!p)
		return;
	p->downloaded = cur;
	p->total = total;
	if (status)
		win_swprintf(p->status, 160, L"%ls", status);
	if (!PostMessageW(hwnd, WM_APP_UPDATE_DL_PROGRESS, 0, (LPARAM)p))
		free(p);
}

#define UPD_PARALLEL_PARTS	4

static bool build_curl_dl_cmdline(const wchar_t *curl_exe,
				  const wchar_t *tmp_path,
				  const wchar_t *url,
				  const wchar_t *range_spec,
				  wchar_t *out, size_t cap)
{
	if (range_spec && *range_spec) {
		return win_swprintf(
			out, cap,
			L"\"%ls\" -fsSL --proto =https --max-redirs 0 "
			L"--connect-timeout 12 --max-time 600 "
			L"--speed-limit 1024 --speed-time 20 "
			L"-r %ls -o \"%ls\" -- \"%ls\"",
			curl_exe, range_spec, tmp_path, url) > 0;
	}
	return win_swprintf(
		out, cap,
		L"\"%ls\" -fsSL --proto =https --max-redirs 0 "
		L"--connect-timeout 12 --max-time 600 "
		L"--speed-limit 1024 --speed-time 20 -o \"%ls\" -- \"%ls\"",
		curl_exe, tmp_path, url) > 0;
}

static HANDLE create_kill_on_close_job(void)
{
	HANDLE job = CreateJobObjectW(NULL, NULL);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;

	if (!job)
		return NULL;
	memset(&jeli, 0, sizeof(jeli));
	jeli.BasicLimitInformation.LimitFlags =
		JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	SetInformationJobObject(job, JobObjectExtendedLimitInformation,
				&jeli, sizeof(jeli));
	return job;
}

static void cleanup_old_updates_dir(const wchar_t *upd_dir,
				    const wchar_t *keep_name)
{
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE hf;

	if (win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", upd_dir) <= 0)
		return;
	hf = FindFirstFileW(pat, &fd);
	if (hf == INVALID_HANDLE_VALUE)
		return;
	do {
		wchar_t full[WIN_PATH_CAP];

		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		if (keep_name && _wcsicmp(fd.cFileName, keep_name) == 0)
			continue;
		if (win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls",
				 upd_dir, fd.cFileName) > 0)
			DeleteFileW(full);
	} while (FindNextFileW(hf, &fd));
	FindClose(hf);
}

static uint64_t get_file_size_u64(const wchar_t *path)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;

	if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad))
		return 0;
	return ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
}

static void format_dl_speed_status(uint64_t cur, uint64_t total,
				   ULONGLONG elapsed_ms,
				   wchar_t *out, size_t cap)
{
	double speed = elapsed_ms >= 300
		? ((double)cur / (1024.0 * 1024.0)) /
		  ((double)elapsed_ms / 1000.0)
		: 0.0;
	wchar_t spd[48] = L"";

	if (speed >= 0.05)
		win_swprintf(spd, 48, L" · %.1f MB/s", speed);
	if (total > 0) {
		double pct = (double)cur * 100.0 / (double)total;

		if (pct > 100.0)
			pct = 100.0;
		win_swprintf(out, cap,
			     L"正在下载安装包 %.2f / %.2f MB (%.0f%%)%ls",
			     (double)cur / (1024.0 * 1024.0),
			     (double)total / (1024.0 * 1024.0), pct, spd);
	} else {
		win_swprintf(out, cap, L"正在下载安装包 %.2f MB%ls…",
			     (double)cur / (1024.0 * 1024.0), spd);
	}
}

/* 4 路并发 HTTP/2 Range 分片下载并顺序拼接，显著提升跨境/高延迟线路吞吐 */
static bool download_parallel_parts(const struct update_dl_job *job,
				    const wchar_t *curl_exe,
				    const wchar_t *tmp_path,
				    bool *out_cancelled)
{
	HANDLE procs[UPD_PARALLEL_PARTS] = { NULL };
	HANDLE dl_job = create_kill_on_close_job();
	wchar_t (*part_paths)[WIN_PATH_CAP] = NULL;
	uint64_t part_expect[UPD_PARALLEL_PARTS] = { 0 };
	const size_t cmd_cap = WIN_PATH_CAP * 2 + 1024;
	wchar_t *cmdline = NULL;
	uint64_t chunk;
	int n_started = 0;
	int i;
	bool ok = false;
	ULONGLONG t0 = GetTickCount64();

	if (job->expected_size < 512ULL * 1024ULL)
		return false;
	part_paths = calloc(UPD_PARALLEL_PARTS, sizeof(*part_paths));
	cmdline = malloc(cmd_cap * sizeof(wchar_t));
	if (!part_paths || !cmdline)
		goto cleanup;

	chunk = (job->expected_size + UPD_PARALLEL_PARTS - 1ULL) /
		UPD_PARALLEL_PARTS;
	for (i = 0; i < UPD_PARALLEL_PARTS; ++i) {
		uint64_t s = (uint64_t)i * chunk;
		uint64_t e = s + chunk - 1ULL;
		wchar_t range[64];
		STARTUPINFOW si;
		PROCESS_INFORMATION pi;

		if (e >= job->expected_size)
			e = job->expected_size - 1ULL;
		if (s > e)
			break;
		part_expect[i] = e - s + 1ULL;
		win_swprintf(part_paths[i], WIN_PATH_CAP, L"%ls.p%d",
			     tmp_path, i);
		DeleteFileW(part_paths[i]);
		win_swprintf(range, 64, L"%llu-%llu",
			     (unsigned long long)s, (unsigned long long)e);
		if (!build_curl_dl_cmdline(curl_exe, part_paths[i],
					   job->asset_url, range,
					   cmdline, cmd_cap))
			goto terminate_all;
		memset(&si, 0, sizeof(si));
		memset(&pi, 0, sizeof(pi));
		si.cb = sizeof(si);
		si.dwFlags = STARTF_USESHOWWINDOW;
		si.wShowWindow = SW_HIDE;
		if (!CreateProcessW(curl_exe, cmdline, NULL, NULL, FALSE,
				    CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
			goto terminate_all;
		if (dl_job)
			AssignProcessToJobObject(dl_job, pi.hProcess);
		CloseHandle(pi.hThread);
		procs[n_started++] = pi.hProcess;
	}
	if (n_started == 0)
		goto cleanup;

	for (;;) {
		DWORD wr = WaitForMultipleObjects((DWORD)n_started, procs,
						  TRUE, 100);
		uint64_t sum = 0;
		wchar_t st[160];

		if (InterlockedCompareExchange(&g_upd_dl_cancel, 1, 1) == 1) {
			if (out_cancelled)
				*out_cancelled = true;
			goto terminate_all;
		}
		for (i = 0; i < n_started; ++i)
			sum += get_file_size_u64(part_paths[i]);
		format_dl_speed_status(sum, job->expected_size,
				       GetTickCount64() - t0, st, 160);
		post_dl_progress(job->notify_hwnd, sum, job->expected_size, st);
		if (wr == WAIT_OBJECT_0)
			break;
	}

	for (i = 0; i < n_started; ++i) {
		DWORD ec = 1;

		GetExitCodeProcess(procs[i], &ec);
		if (ec != 0 ||
		    get_file_size_u64(part_paths[i]) != part_expect[i])
			goto cleanup;
	}

	/* 拼接全部校验尺寸通过的分片至 tmp_path */
	{
		FILE *dst = _wfopen(tmp_path, L"wb");
		uint8_t *buf = malloc(65536);

		if (!dst || !buf) {
			if (dst)
				fclose(dst);
			free(buf);
			goto cleanup;
		}
		ok = true;
		for (i = 0; i < n_started && ok; ++i) {
			FILE *src = _wfopen(part_paths[i], L"rb");
			size_t n;

			if (!src) {
				ok = false;
				break;
			}
			while ((n = fread(buf, 1, 65536, src)) > 0) {
				if (fwrite(buf, 1, n, dst) != n) {
					ok = false;
					break;
				}
			}
			fclose(src);
		}
		free(buf);
		if (ferror(dst) || fflush(dst) != 0 || fclose(dst) != 0)
			ok = false;
	}
	goto cleanup;

terminate_all:
	for (i = 0; i < n_started; ++i) {
		if (procs[i]) {
			TerminateProcess(procs[i], 1);
			WaitForSingleObject(procs[i], 1500);
		}
	}
cleanup:
	if (dl_job)
		CloseHandle(dl_job);
	for (i = 0; i < n_started; ++i) {
		if (procs[i])
			CloseHandle(procs[i]);
	}
	if (part_paths) {
		for (i = 0; i < UPD_PARALLEL_PARTS; ++i) {
			if (part_paths[i][0])
				DeleteFileW(part_paths[i]);
		}
		free(part_paths);
	}
	free(cmdline);
	return ok;
}

static DWORD WINAPI update_dl_worker(LPVOID arg)
{
	struct update_dl_job *job = arg;
	struct win_update_dl_done *done = calloc(1, sizeof(*done));
	wchar_t base[WIN_PATH_CAP];
	wchar_t upd_dir[WIN_PATH_CAP];
	wchar_t tmp_path[WIN_PATH_CAP];
	wchar_t dst_path[WIN_PATH_CAP];
	wchar_t curl_exe[WIN_PATH_CAP];
	wchar_t *cmdline = NULL;
	const size_t cmd_cap = WIN_PATH_CAP * 2 + 1024;
	STARTUPINFOW si;
	PROCESS_INFORMATION pi;
	DWORD exit_code = 1;
	wchar_t actual_sha[65] = { 0 };
	bool cancelled = false;

	if (!done) {
		InterlockedExchange(&g_upd_dl_busy, 0);
		free(job);
		return 0;
	}
	if (!win_config_dir(base, WIN_PATH_CAP) ||
	    win_swprintf(upd_dir, WIN_PATH_CAP, L"%ls\\updates", base) <= 0 ||
	    !win_ensure_dir(upd_dir)) {
		win_swprintf(done->message, 256, L"无法创建更新缓存目录");
		goto finish;
	}
	cleanup_old_updates_dir(upd_dir, NULL);
	win_swprintf(dst_path, WIN_PATH_CAP, L"%ls\\%ls", upd_dir,
		     job->asset_name);
	win_swprintf(tmp_path, WIN_PATH_CAP, L"%ls.dl.tmp", dst_path);
	DeleteFileW(tmp_path);

	if (GetSystemDirectoryW(curl_exe, WIN_PATH_CAP - 16) == 0) {
		win_swprintf(done->message, 256, L"无法定位系统 curl.exe");
		goto finish;
	}
	wcsncat(curl_exe, L"\\curl.exe",
		WIN_PATH_CAP - wcslen(curl_exe) - 1);

	post_dl_progress(job->notify_hwnd, 0, job->expected_size,
			 L"正在建立多通道高速连接下载安装包…");

	if (download_parallel_parts(job, curl_exe, tmp_path, &cancelled)) {
		exit_code = 0;
	} else if (cancelled) {
		DeleteFileW(tmp_path);
		done->cancelled = true;
		win_swprintf(done->message, 256, L"已取消更新下载");
		goto finish;
	} else {
		ULONGLONG t0 = GetTickCount64();

		DeleteFileW(tmp_path);
		cmdline = malloc(cmd_cap * sizeof(wchar_t));
		if (!cmdline ||
		    !build_curl_dl_cmdline(curl_exe, tmp_path, job->asset_url,
					   NULL, cmdline, cmd_cap)) {
			win_swprintf(done->message, 256, L"下载参数构造失败");
			goto finish;
		}
		memset(&si, 0, sizeof(si));
		memset(&pi, 0, sizeof(pi));
		si.cb = sizeof(si);
		si.dwFlags = STARTF_USESHOWWINDOW;
		si.wShowWindow = SW_HIDE;
		if (!CreateProcessW(curl_exe, cmdline, NULL, NULL, FALSE,
				    CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
			win_swprintf(done->message, 256, L"无法启动下载进程");
			goto finish;
		}

		for (;;) {
			DWORD wr = WaitForSingleObject(pi.hProcess, 120);
			uint64_t cur;
			wchar_t st[160];

			if (InterlockedCompareExchange(&g_upd_dl_cancel,
						       1, 1) == 1) {
				TerminateProcess(pi.hProcess, 1);
				WaitForSingleObject(pi.hProcess, 2000);
				CloseHandle(pi.hProcess);
				CloseHandle(pi.hThread);
				DeleteFileW(tmp_path);
				done->cancelled = true;
				win_swprintf(done->message, 256,
					     L"已取消更新下载");
				goto finish;
			}
			cur = get_file_size_u64(tmp_path);
			format_dl_speed_status(cur, job->expected_size,
					       GetTickCount64() - t0, st, 160);
			post_dl_progress(job->notify_hwnd, cur,
					 job->expected_size, st);
			if (wr == WAIT_OBJECT_0)
				break;
		}
		GetExitCodeProcess(pi.hProcess, &exit_code);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
	}

	if (exit_code != 0) {
		DeleteFileW(tmp_path);
		win_swprintf(done->message, 256,
			     L"安装包下载失败（请检查网络后重试）");
		goto finish;
	}

	post_dl_progress(job->notify_hwnd, job->expected_size,
			 job->expected_size, L"正在校验 SHA-256 完整性…");

	{
		WIN32_FILE_ATTRIBUTE_DATA fad;
		uint64_t fsz = 0;

		if (!GetFileAttributesExW(tmp_path, GetFileExInfoStandard,
					  &fad)) {
			DeleteFileW(tmp_path);
			win_swprintf(done->message, 256, L"下载文件不可读");
			goto finish;
		}
		fsz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
		if (fsz == 0 ||
		    (job->expected_size > 0 && fsz != job->expected_size)) {
			DeleteFileW(tmp_path);
			win_swprintf(done->message, 256,
				     L"安装包体积校验失败，已自动删除以防损坏");
			goto finish;
		}
	}

	if (!is_valid_pe_exe(tmp_path)) {
		DeleteFileW(tmp_path);
		win_swprintf(done->message, 256,
			     L"安装包文件头非法（非标准 Windows 安装程序），已拒绝执行");
		goto finish;
	}
	if (!win_covers_sha256_file_full_hex(tmp_path, actual_sha) ||
	    !ct_eq_hex64_w(actual_sha, job->expected_sha256)) {
		DeleteFileW(tmp_path);
		win_swprintf(done->message, 256,
			     L"SHA-256 安全校验不匹配！已立即删除文件并拒绝安装");
		goto finish;
	}
	if (!MoveFileExW(tmp_path, dst_path, MOVEFILE_REPLACE_EXISTING)) {
		DeleteFileW(tmp_path);
		win_swprintf(done->message, 256, L"准备安装文件失败");
		goto finish;
	}
	{
		wchar_t dst_canon[WIN_PATH_CAP] = { 0 };

		if (GetFullPathNameW(dst_path, WIN_PATH_CAP, dst_canon, NULL) > 0)
			record_verified_installer(dst_canon,
						  job->expected_sha256);
		else
			record_verified_installer(dst_path,
						  job->expected_sha256);
	}

	done->ok = true;
	win_swprintf(done->installer_path, WIN_PATH_CAP, L"%ls", dst_path);
	win_swprintf(done->message, 256,
		     L"安装包 SHA-256 校验通过，正在启动自动升级…");

finish:
	free(cmdline);
	InterlockedExchange(&g_upd_dl_busy, 0);
	if (!PostMessageW(job->notify_hwnd, WM_APP_UPDATE_DL_DONE, 0,
			  (LPARAM)done))
		free(done);
	free(job);
	return 0;
}

bool win_update_download_async(HWND notify_hwnd, const wchar_t *asset_url,
			       const wchar_t *asset_name,
			       const wchar_t *expected_sha256,
			       uint64_t expected_size)
{
	struct update_dl_job *job;
	const wchar_t *dot;
	HANDLE th;

	if (!notify_hwnd || !asset_url || !asset_name || !expected_sha256)
		return false;
	/* 严格锁定官方 HTTPS 域名直链、安全 .exe 文件名与 64 位 SHA-256 */
	if (wcsncmp(asset_url, UPDATE_DL_PREFIX, wcslen(UPDATE_DL_PREFIX)) != 0)
		return false;
	if (!win_is_safe_basename(asset_name))
		return false;
	dot = wcsrchr(asset_name, L'.');
	if (!dot || _wcsicmp(dot, L".exe") != 0)
		return false;
	if (!is_valid_sha256_hex_w(expected_sha256))
		return false;
	if (wcschr(asset_url, L'"') || wcschr(asset_url, L' '))
		return false;
	if (InterlockedCompareExchange(&g_upd_dl_busy, 1, 0) != 0)
		return false;

	InterlockedExchange(&g_upd_dl_cancel, 0);
	job = calloc(1, sizeof(*job));
	if (!job) {
		InterlockedExchange(&g_upd_dl_busy, 0);
		return false;
	}
	job->notify_hwnd = notify_hwnd;
	job->expected_size = expected_size;
	win_swprintf(job->asset_url, 512, L"%ls", asset_url);
	win_swprintf(job->asset_name, 128, L"%ls", asset_name);
	win_swprintf(job->expected_sha256, 65, L"%ls", expected_sha256);

	th = CreateThread(NULL, 0, update_dl_worker, job, 0, NULL);
	if (!th) {
		InterlockedExchange(&g_upd_dl_busy, 0);
		free(job);
		return false;
	}
	CloseHandle(th);
	return true;
}

void win_update_cancel_download(void)
{
	InterlockedExchange(&g_upd_dl_cancel, 1);
}

bool win_update_launch_installer(const wchar_t *installer_path)
{
	wchar_t *cmdline = NULL;
	const size_t cmd_cap = WIN_PATH_CAP * 2 + 512;
	wchar_t canon_path[WIN_PATH_CAP] = { 0 };
	wchar_t expected_sha[65] = { 0 };
	wchar_t actual_sha[65] = { 0 };
	wchar_t exe_dir[WIN_PATH_CAP] = { 0 };
	wchar_t local_app[WIN_PATH_CAP] = { 0 };
	DWORD attrs;
	wchar_t *slash;
	const wchar_t *scope_flag = L"/CURRENTUSER";
	STARTUPINFOW si;
	PROCESS_INFORMATION pi;
	bool ok = false;

	if (!installer_path || !*installer_path)
		return false;
	if (GetFullPathNameW(installer_path, WIN_PATH_CAP,
			     canon_path, NULL) == 0)
		return false;
	if (!is_under_updates_dir(canon_path))
		return false;
	attrs = GetFileAttributesW(canon_path);
	if (attrs == INVALID_FILE_ATTRIBUTES ||
	    (attrs & FILE_ATTRIBUTE_DIRECTORY) ||
	    (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
		return false;
	if (!win_is_regular_file(canon_path) ||
	    !is_valid_pe_exe(canon_path))
		return false;
	if (!get_verified_installer_sha(canon_path, expected_sha))
		return false;
	if (!win_covers_sha256_file_full_hex(canon_path, actual_sha) ||
	    !ct_eq_hex64_w(actual_sha, expected_sha))
		return false;

	if (GetModuleFileNameW(NULL, exe_dir, WIN_PATH_CAP) > 0) {
		slash = wcsrchr(exe_dir, L'\\');
		if (slash)
			*slash = L'\0';
		if (GetEnvironmentVariableW(L"LOCALAPPDATA", local_app,
					    WIN_PATH_CAP) > 0 &&
		    _wcsnicmp(exe_dir, local_app, wcslen(local_app)) == 0) {
			scope_flag = L"/CURRENTUSER";
		} else if (_wcsnicmp(exe_dir, L"C:\\Program Files", 16) == 0) {
			scope_flag = L"/ALLUSERS";
		}
	}

	cmdline = malloc(cmd_cap * sizeof(wchar_t));
	if (!cmdline)
		return false;
	if (exe_dir[0] && !wcschr(exe_dir, L'"')) {
		if (win_swprintf(
			    cmdline, cmd_cap,
			    L"\"%ls\" /VERYSILENT /SUPPRESSMSGBOXES "
			    L"/NORESTART /SP- /CLOSEAPPLICATIONS "
			    L"/FORCECLOSEAPPLICATIONS %ls "
			    L"/DIR=\"%ls\" /launch=1",
			    canon_path, scope_flag, exe_dir) <= 0) {
			free(cmdline);
			return false;
		}
	} else {
		if (win_swprintf(
			    cmdline, cmd_cap,
			    L"\"%ls\" /VERYSILENT /SUPPRESSMSGBOXES "
			    L"/NORESTART /SP- /CLOSEAPPLICATIONS "
			    L"/FORCECLOSEAPPLICATIONS %ls /launch=1",
			    canon_path, scope_flag) <= 0) {
			free(cmdline);
			return false;
		}
	}

	/* 脱离主进程 Job Object（否则主进程退出会立即误杀安装程序） */
	memset(&si, 0, sizeof(si));
	memset(&pi, 0, sizeof(pi));
	si.cb = sizeof(si);
	ok = CreateProcessW(canon_path, cmdline, NULL, NULL, FALSE,
			    CREATE_BREAKAWAY_FROM_JOB | DETACHED_PROCESS,
			    NULL, NULL, &si, &pi) != 0;
	if (!ok) {
		memset(&pi, 0, sizeof(pi));
		ok = CreateProcessW(canon_path, cmdline, NULL, NULL, FALSE,
				    DETACHED_PROCESS, NULL, NULL, &si,
				    &pi) != 0;
	}
	free(cmdline);
	if (!ok)
		return false;
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
	return true;
}
