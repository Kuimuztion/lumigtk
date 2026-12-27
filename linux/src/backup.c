/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 端跨端 .lumibak 迁移备份（与 Windows / Android 100% 字节级互通）
 * 与官方服务器（https://lumigtk.mikutrive.us.ci）更新检测及完整更新说明解析模块。
 */
#include <ctype.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "backup.h"
#include "common.h"

#define BAK_MAGIC		"LUMIBAK1"
#define BAK_EOF			"LUMIEOF1"
#define BAK_MAX_FILE		(256ULL * 1024ULL * 1024ULL)
#define BAK_MAX_TOTAL		(4ULL * 1024ULL * 1024ULL * 1024ULL)
#define BAK_MAX_ENTRIES		20000U

#define UPDATE_FAST_URL		"https://lumigtk.mikutrive.us.ci/api/update-check?platform=linux"
#define UPDATE_API_URL		"https://lumigtk.mikutrive.us.ci/api/overview"
#define UPDATE_RELEASES_URL	"https://lumigtk.mikutrive.us.ci/source/releases.json"
#define UPDATE_RELEASES_FALL	"https://lumigtk.mikutrive.us.ci/api/releases"
#define UPDATE_SITE_URL		"https://lumigtk.mikutrive.us.ci/#download"

struct bak_entry {
	char		*src_path;
	char		*rel_path;
	uint64_t	size;
};

struct update_job {
	update_check_done_fn	cb;
	void			*data;
	bool			ok;
	bool			has_update;
	char			latest_ver[32];
	char			release_title[128];
	char			summary[256];
	char			*release_notes;
};

static void bak_entry_free(gpointer p)
{
	struct bak_entry *e = p;

	if (!e)
		return;
	g_free(e->src_path);
	g_free(e->rel_path);
	g_free(e);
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

static bool is_allowed_img_ext(const char *name)
{
	const char *dot = name ? strrchr(name, '.') : NULL;

	if (!dot)
		return false;
	return g_ascii_strcasecmp(dot, ".jpg") == 0 ||
	       g_ascii_strcasecmp(dot, ".jpeg") == 0 ||
	       g_ascii_strcasecmp(dot, ".png") == 0 ||
	       g_ascii_strcasecmp(dot, ".webp") == 0 ||
	       g_ascii_strcasecmp(dot, ".bmp") == 0;
}

static bool is_allowed_lrc_ext(const char *name)
{
	const char *dot = name ? strrchr(name, '.') : NULL;

	return dot && g_ascii_strcasecmp(dot, ".lrc") == 0;
}

static void bak_add_file(GPtrArray *list, const char *src, const char *rel)
{
	struct stat st;
	struct bak_entry *e;

	if (!src || !rel || strlen(rel) >= 500 || list->len >= BAK_MAX_ENTRIES)
		return;
	if (lstat(src, &st) != 0 || !S_ISREG(st.st_mode))
		return;
	if ((uint64_t)st.st_size > BAK_MAX_FILE)
		return;
	e = g_new0(struct bak_entry, 1);
	e->src_path = g_strdup(src);
	e->rel_path = g_strdup(rel);
	e->size = (uint64_t)st.st_size;
	g_ptr_array_add(list, e);
}

static void bak_collect_dir(GPtrArray *list, const char *dir,
			    const char *prefix)
{
	GDir *d = g_dir_open(dir, 0, NULL);
	const char *name;

	if (!d)
		return;
	while ((name = g_dir_read_name(d)) != NULL) {
		char *full;
		char *rel;

		if (!is_safe_basename(name) || strstr(name, ".tmp"))
			continue;
		full = g_build_filename(dir, name, NULL);
		rel = g_strdup_printf("%s/%s", prefix, name);
		bak_add_file(list, full, rel);
		g_free(rel);
		g_free(full);
	}
	g_dir_close(d);
}

bool backup_export(const char *dst_path, bool include_audio, int *out_files,
		   char *err_msg, size_t err_cap)
{
	static const char *const meta_files[] = {
		"settings.ini", "track_order.txt", "playlists.tsv",
		"home_covers.tsv", "favorites.tsv", "sources.tsv",
		"tags.tsv", "stats.tsv", "replaygain.tsv",
	};
	GPtrArray *list;
	char *cfg = config_dir();
	char *dir;
	char *tmp;
	uint8_t *io_buf = NULL;
	FILE *fp = NULL;
	bool ok = false;
	guint i;

	if (!dst_path || !*dst_path) {
		g_free(cfg);
		return false;
	}
	list = g_ptr_array_new_with_free_func(bak_entry_free);
	for (i = 0; i < G_N_ELEMENTS(meta_files); ++i) {
		char *p = g_build_filename(cfg, meta_files[i], NULL);
		char *rel = g_strdup_printf("meta/%s", meta_files[i]);

		bak_add_file(list, p, rel);
		g_free(rel);
		g_free(p);
	}
	g_free(cfg);

	dir = covers_dir();
	bak_collect_dir(list, dir, "covers");
	g_free(dir);
	dir = playlists_dir();
	bak_collect_dir(list, dir, "playlists");
	g_free(dir);
	dir = lyrics_dir();
	bak_collect_dir(list, dir, "lyrics");
	g_free(dir);
	if (include_audio) {
		dir = audio_dir();
		bak_collect_dir(list, dir, "audio");
		g_free(dir);
	}

	tmp = g_strdup_printf("%s.tmp", dst_path);
	io_buf = g_malloc(65536);
	fp = fopen(tmp, "wb");
	if (!fp) {
		if (err_msg)
			g_snprintf(err_msg, err_cap, "无法创建备份文件");
		goto cleanup;
	}
	if (fwrite(BAK_MAGIC, 1, 8, fp) != 8 ||
	    !write_be32(fp, (uint32_t)list->len))
		goto write_fail;

	for (i = 0; i < list->len; ++i) {
		const struct bak_entry *e = g_ptr_array_index(list, i);
		FILE *sf = fopen(e->src_path, "rb");
		uint16_t plen = (uint16_t)strlen(e->rel_path);
		uint64_t rem = e->size;

		if (!write_be16(fp, plen) ||
		    fwrite(e->rel_path, 1, plen, fp) != plen) {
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
	if (!ferror(fp) && fflush(fp) == 0 && fclose(fp) == 0) {
		fp = NULL;
		ok = move_or_copy_replace(tmp, dst_path);
	}
	if (ok && out_files)
		*out_files = (int)list->len;
	else if (!ok && err_msg)
		g_snprintf(err_msg, err_cap, "写入备份文件失败");
	goto cleanup;

write_fail:
	if (err_msg)
		g_snprintf(err_msg, err_cap, "磁盘空间不足或写入备份失败");

cleanup:
	if (fp) {
		fclose(fp);
		g_unlink(tmp);
	}
	g_free(tmp);
	g_free(io_buf);
	g_ptr_array_unref(list);
	return ok;
}

static char *resolve_restore_target(const char *rel)
{
	const char *slash;
	const char *name;
	char *dir = NULL;
	char *out = NULL;

	if (!rel || !*rel || strchr(rel, '\\') || strstr(rel, ".."))
		return NULL;
	slash = strchr(rel, '/');
	if (!slash || strchr(slash + 1, '/') != NULL)
		return NULL;
	name = slash + 1;
	if (!is_safe_basename(name))
		return NULL;
	if (strncmp(rel, "meta/", 5) == 0) {
		if (strcmp(name, "playlists.tsv") == 0 ||
		    strcmp(name, "home_covers.tsv") == 0 ||
		    strcmp(name, "favorites.tsv") == 0 ||
		    strcmp(name, "track_order.txt") == 0 ||
		    strcmp(name, "sources.tsv") == 0 ||
		    strcmp(name, "tags.tsv") == 0 ||
		    strcmp(name, "stats.tsv") == 0 ||
		    strcmp(name, "replaygain.tsv") == 0 ||
		    strcmp(name, "settings.ini") == 0)
			dir = config_dir();
	} else if (strncmp(rel, "covers/", 7) == 0) {
		if (is_allowed_img_ext(name))
			dir = covers_dir();
	} else if (strncmp(rel, "playlists/", 10) == 0) {
		if (is_allowed_img_ext(name))
			dir = playlists_dir();
	} else if (strncmp(rel, "lyrics/", 7) == 0) {
		if (is_allowed_lrc_ext(name))
			dir = lyrics_dir();
	} else if (strncmp(rel, "audio/", 6) == 0) {
		if (is_supported_audio(name))
			dir = audio_dir();
	}
	if (dir) {
		out = g_build_filename(dir, name, NULL);
		g_free(dir);
	}
	return out;
}

bool backup_import(const char *src_path, int *out_files,
		   char *err_msg, size_t err_cap)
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
	fp = fopen(src_path, "rb");
	if (!fp) {
		if (err_msg)
			g_snprintf(err_msg, err_cap, "无法打开备份文件");
		return false;
	}
	if (fread(magic, 1, 8, fp) != 8 || memcmp(magic, BAK_MAGIC, 8) != 0) {
		if (err_msg)
			g_snprintf(err_msg, err_cap, "无效的 .lumibak 备份文件");
		goto cleanup;
	}
	if (!read_be32(fp, &count) || count > BAK_MAX_ENTRIES) {
		if (err_msg)
			g_snprintf(err_msg, err_cap, "备份条目数量异常");
		goto cleanup;
	}
	io_buf = g_malloc(65536);

	for (i = 0; i < count; ++i) {
		uint16_t plen = 0;
		uint64_t dlen = 0;
		char rel[512];
		char *dst = NULL;
		char *tmp = NULL;
		FILE *df = NULL;
		uint64_t rem;

		if (!read_be16(fp, &plen) || plen == 0 || plen >= sizeof(rel))
			goto cleanup;
		if (fread(rel, 1, plen, fp) != plen)
			goto cleanup;
		rel[plen] = '\0';
		if (!read_be64(fp, &dlen) || dlen > BAK_MAX_FILE ||
		    total_bytes + dlen > BAK_MAX_TOTAL) {
			if (err_msg)
				g_snprintf(err_msg, err_cap,
					   "备份文件总大小超出安全上限");
			goto cleanup;
		}
		total_bytes += dlen;
		dst = resolve_restore_target(rel);
		if (dst) {
			tmp = g_strdup_printf("%s.bak_tmp", dst);
			df = fopen(tmp, "wb");
		}
		rem = dlen;
		while (rem > 0) {
			size_t want = rem > 65536 ? 65536 : (size_t)rem;
			size_t nr = fread(io_buf, 1, want, fp);

			if (nr != want) {
				if (df) {
					fclose(df);
					g_unlink(tmp);
				}
				g_free(tmp);
				g_free(dst);
				goto cleanup;
			}
			if (df && fwrite(io_buf, 1, nr, df) != nr) {
				fclose(df);
				g_unlink(tmp);
				g_free(tmp);
				g_free(dst);
				if (err_msg)
					g_snprintf(err_msg, err_cap,
						   "磁盘空间不足，恢复中断");
				goto cleanup;
			}
			rem -= nr;
		}
		if (df) {
			bool is_img = strncmp(rel, "covers/", 7) == 0 ||
				      strncmp(rel, "playlists/", 10) == 0;

			if (!ferror(df) && fflush(df) == 0 && fclose(df) == 0 &&
			    (!is_img || is_safe_image_file(tmp)) &&
			    move_or_copy_replace(tmp, dst))
				++restored;
			else
				g_unlink(tmp);
		}
		g_free(tmp);
		g_free(dst);
	}
	if (fread(magic, 1, 8, fp) != 8 || memcmp(magic, BAK_EOF, 8) != 0)
		goto cleanup;
	ok = true;
	if (out_files)
		*out_files = restored;

cleanup:
	if (!ok && err_msg && !err_msg[0])
		g_snprintf(err_msg, err_cap, "备份文件损坏或已截断");
	g_free(io_buf);
	if (fp)
		fclose(fp);
	return ok;
}

/* ---------- 官方服务器检查更新与完整更新说明解析 ---------- */

static bool version_is_newer(const char *remote, const char *local)
{
	int rv[3] = { 0, 0, 0 };
	int lv[3] = { 0, 0, 0 };
	int i;

	if (!remote || !local)
		return false;
	while (*remote == 'v' || *remote == 'V' || *remote == ' ')
		++remote;
	while (*local == 'v' || *local == 'V' || *local == ' ')
		++local;
	if (sscanf(remote, "%d.%d.%d", &rv[0], &rv[1], &rv[2]) < 2)
		return false;
	sscanf(local, "%d.%d.%d", &lv[0], &lv[1], &lv[2]);
	for (i = 0; i < 3; ++i) {
		if (rv[i] != lv[i])
			return rv[i] > lv[i];
	}
	return false;
}

static char *parse_json_str_at(const char *q, size_t max_bytes)
{
	const char *p = q;
	GString *out;

	if (!p || *p != '"')
		return NULL;
	++p;
	out = g_string_sized_new(256);
	while (*p && *p != '"' && out->len < max_bytes) {
		if (*p == '\\' && p[1]) {
			++p;
			switch (*p) {
			case 'n':
				g_string_append_c(out, '\n');
				++p;
				break;
			case 'r':
				++p;
				break;
			case 't':
				g_string_append_c(out, '\t');
				++p;
				break;
			case '"':
			case '\\':
			case '/':
				g_string_append_c(out, *p++);
				break;
			case 'u':
				if (isxdigit((unsigned char)p[1]) &&
				    isxdigit((unsigned char)p[2]) &&
				    isxdigit((unsigned char)p[3]) &&
				    isxdigit((unsigned char)p[4])) {
					char hx[5] = { p[1], p[2], p[3], p[4],
						       '\0' };
					gunichar cp = (gunichar)strtoul(
						hx, NULL, 16);

					p += 5;
					/* 合并 UTF-16 代理对，保留 Emoji 与扩展汉字 */
					if (cp >= 0xD800U && cp <= 0xDBFFU &&
					    p[0] == '\\' && p[1] == 'u' &&
					    isxdigit((unsigned char)p[2]) &&
					    isxdigit((unsigned char)p[3]) &&
					    isxdigit((unsigned char)p[4]) &&
					    isxdigit((unsigned char)p[5])) {
						char lx[5] = { p[2], p[3],
							       p[4], p[5],
							       '\0' };
						gunichar lo = (gunichar)strtoul(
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
					if (cp < 0xD800U || cp > 0xDFFFU)
						g_string_append_unichar(out,
									cp);
				} else {
					++p;
				}
				break;
			default:
				g_string_append_c(out, *p++);
				break;
			}
		} else {
			g_string_append_c(out, *p++);
		}
	}
	return g_string_free(out, FALSE);
}

static char *extract_json_str(const char *scope, const char *key,
			      size_t max_dist, size_t max_len)
{
	char pat[80];
	const char *k;
	const char *colon;
	const char *q;

	if (!scope || !key)
		return NULL;
	g_snprintf(pat, sizeof(pat), "\"%s\"", key);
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
	return parse_json_str_at(q, max_len);
}

static char *format_md_notes(const char *md)
{
	GString *out;
	const char *p;
	bool at_start = true;

	if (!md || !*md)
		return g_strdup("暂无详细更新日志，可前往官方服务器查看完整发布记录。");
	out = g_string_sized_new(strlen(md) + 64);
	p = md;
	while (*p) {
		if (at_start) {
			while (*p == ' ')
				++p;
			if (*p == '#') {
				while (*p == '#')
					++p;
				while (*p == ' ')
					++p;
				if (out->len > 0 &&
				    out->str[out->len - 1] != '\n')
					g_string_append_c(out, '\n');
				g_string_append(out, "▌ ");
				at_start = false;
				continue;
			}
			if ((*p == '-' || *p == '*') && p[1] == ' ') {
				g_string_append(out, " • ");
				p += 2;
				at_start = false;
				continue;
			}
			if (strncmp(p, "---", 3) == 0 &&
			    (p[3] == '\n' || p[3] == '\0')) {
				p += 3;
				if (*p == '\n')
					++p;
				continue;
			}
		}
		if (p[0] == '*' && p[1] == '*') {
			p += 2;
			continue;
		}
		if (*p == '`' || *p == '\r') {
			++p;
			continue;
		}
		at_start = (*p == '\n');
		g_string_append_c(out, *p++);
	}
	return g_string_free(out, FALSE);
}

static bool fetch_https_json(const char *url, char **out)
{
	const char *argv[] = {
		"curl", "-fsSL", "--proto", "=https", "--max-redirs", "0",
		"--max-filesize", "4194304",
		"--connect-timeout", "8", "--max-time", "12",
		"--", url, NULL,
	};
	char *err = NULL;
	bool ok = run_command(argv, out, &err) && out && *out && **out;

	g_free(err);
	return ok;
}

static bool extract_linux_ver(const char *json, char *out, size_t cap)
{
	const char *p;
	char *v;

	if (!json)
		return false;
	p = strstr(json, "\"id\":\"linux\"");
	if (!p)
		p = strstr(json, "\"id\": \"linux\"");
	if (!p)
		return false;
	v = extract_json_str(p, "version", 400, 32);
	if (!v)
		return false;
	g_snprintf(out, cap, "%s", v);
	g_free(v);
	return out[0] != '\0';
}

static gboolean update_done_idle(gpointer p)
{
	struct update_job *job = p;

	if (job->cb)
		job->cb(job->ok, job->has_update, job->latest_ver,
			job->release_title, job->summary, job->release_notes,
			UPDATE_SITE_URL, job->data);
	g_free(job->release_notes);
	g_free(job);
	return G_SOURCE_REMOVE;
}

static gpointer update_worker(gpointer p)
{
	struct update_job *job = p;
	char *fast_json = NULL;
	char *ov_json = NULL;
	char *rel_json = NULL;

	if (fetch_https_json(UPDATE_FAST_URL, &fast_json)) {
		char *v = extract_json_str(fast_json, "version", 240, 32);

		if (v && *v) {
			g_snprintf(job->latest_ver, sizeof(job->latest_ver),
				   "%s", v);
			job->ok = true;
			job->has_update = version_is_newer(job->latest_ver,
							   APP_VERSION);
			if (job->has_update) {
				const char *rel = strstr(fast_json,
							 "\"release\"");

				if (rel) {
					char *title = extract_json_str(
						rel, "name", 600, 128);
					char *body = extract_json_str(
						rel, "body", 2000, 16384);

					if (title)
						g_snprintf(
							job->release_title,
							sizeof(job->release_title),
							"%s", title);
					job->release_notes =
						format_md_notes(body);
					g_free(title);
					g_free(body);
				}
			}
		}
		g_free(v);
	}

	if (!job->ok && fetch_https_json(UPDATE_API_URL, &ov_json) &&
	    extract_linux_ver(ov_json, job->latest_ver,
			      sizeof(job->latest_ver))) {
		job->ok = true;
		job->has_update = version_is_newer(job->latest_ver,
						   APP_VERSION);
		if (job->has_update) {
			if (!fetch_https_json(UPDATE_RELEASES_URL, &rel_json)) {
				g_free(rel_json);
				rel_json = NULL;
				fetch_https_json(UPDATE_RELEASES_FALL,
						 &rel_json);
			}
			if (rel_json) {
				const char *arr =
					strstr(rel_json, "\"releases\"");
				const char *entry = NULL;
				char tag_pat[64];
				char *title = NULL;
				char *body = NULL;

				if (!arr)
					arr = rel_json;
				g_snprintf(tag_pat, sizeof(tag_pat),
					   "\"tag\":\"%s\"", job->latest_ver);
				entry = strstr(arr, tag_pat);
				if (!entry) {
					g_snprintf(tag_pat, sizeof(tag_pat),
						   "\"tag\": \"%s\"",
						   job->latest_ver);
					entry = strstr(arr, tag_pat);
				}
				if (!entry)
					entry = strchr(arr, '{');
				if (entry) {
					title = extract_json_str(entry, "name",
								 600, 128);
					body = extract_json_str(entry, "body",
								2000, 16384);
					if (title)
						g_snprintf(
							job->release_title,
							sizeof(job->release_title),
							"%s", title);
					job->release_notes =
						format_md_notes(body);
					g_free(title);
					g_free(body);
				}
			}
		}
	}

	if (job->ok) {
		if (job->has_update) {
			if (!job->release_notes)
				job->release_notes = format_md_notes(NULL);
			g_snprintf(job->summary, sizeof(job->summary),
				   "发现新版本 %s（当前 v%s），可前往官方服务器下载 DEB / RPM 或源码包更新。",
				   job->latest_ver, APP_VERSION);
		} else {
			g_free(job->release_notes);
			job->release_notes = g_strdup("");
			g_snprintf(job->summary, sizeof(job->summary),
				   "当前已是最新版本 v%s（官方线上 %s）。",
				   APP_VERSION, job->latest_ver);
		}
	} else {
		g_snprintf(job->summary, sizeof(job->summary),
			   "连接官方服务器失败，请检查网络后重试。");
		job->release_notes = g_strdup("");
	}
	g_free(fast_json);
	g_free(ov_json);
	g_free(rel_json);
	g_idle_add(update_done_idle, job);
	return NULL;
}

bool update_check_async(update_check_done_fn cb, void *data)
{
	struct update_job *job = g_new0(struct update_job, 1);
	GThread *th;

	job->cb = cb;
	job->data = data;
	th = g_thread_try_new("lumi-update", update_worker, job, NULL);
	if (!th) {
		g_free(job);
		return false;
	}
	g_thread_unref(th);
	return true;
}
