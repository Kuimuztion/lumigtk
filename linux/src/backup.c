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
#ifndef BAK_MAX_FILE
#define BAK_MAX_FILE		(256ULL * 1024ULL * 1024ULL)
#endif
#ifndef BAK_MAX_TOTAL
#define BAK_MAX_TOTAL		(4ULL * 1024ULL * 1024ULL * 1024ULL)
#endif
#ifndef BAK_MAX_ENTRIES
#define BAK_MAX_ENTRIES		20000U
#endif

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

struct bak_manifest {
	GPtrArray	*items;
	uint64_t	total_bytes;
	bool		overflow;
	char		overflow_msg[256];
};

static void bak_add_file(struct bak_manifest *m, const char *src,
			 const char *rel)
{
	struct stat st;
	struct bak_entry *e;
	uint64_t sz;

	if (!src || !rel || strlen(rel) >= 500 || m->overflow)
		return;
	if (lstat(src, &st) != 0 || !S_ISREG(st.st_mode))
		return;
	if (m->items->len >= BAK_MAX_ENTRIES) {
		m->overflow = true;
		g_snprintf(m->overflow_msg, sizeof(m->overflow_msg),
			   "导出失败：文件数量超过上限（%u 个）",
			   (unsigned)BAK_MAX_ENTRIES);
		return;
	}
	sz = (uint64_t)st.st_size;
	if (sz > BAK_MAX_FILE) {
		m->overflow = true;
		g_snprintf(m->overflow_msg, sizeof(m->overflow_msg),
			   "导出失败：存在超过单文件上限（%llu MiB）的文件",
			   (unsigned long long)(BAK_MAX_FILE / (1024ULL * 1024ULL)));
		return;
	}
	if (sz > BAK_MAX_TOTAL || m->total_bytes > BAK_MAX_TOTAL - sz) {
		m->overflow = true;
		g_snprintf(m->overflow_msg, sizeof(m->overflow_msg),
			   "导出失败：总大小超过安全上限（%llu MiB），请改用轻量备份",
			   (unsigned long long)(BAK_MAX_TOTAL / (1024ULL * 1024ULL)));
		return;
	}
	e = g_new0(struct bak_entry, 1);
	e->src_path = g_strdup(src);
	e->rel_path = g_strdup(rel);
	e->size = sz;
	g_ptr_array_add(m->items, e);
	m->total_bytes += sz;
}

static void bak_collect_dir(struct bak_manifest *m, const char *dir,
			    const char *prefix)
{
	GDir *d = g_dir_open(dir, 0, NULL);
	const char *name;

	if (!d)
		return;
	while ((name = g_dir_read_name(d)) != NULL && !m->overflow) {
		char *full;
		char *rel;

		if (!is_safe_basename(name) || strstr(name, ".tmp"))
			continue;
		full = g_build_filename(dir, name, NULL);
		rel = g_strdup_printf("%s/%s", prefix, name);
		bak_add_file(m, full, rel);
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
		"tags.tsv", "stats.tsv", "replaygain.tsv", "covers.tsv",
	};
	struct bak_manifest man;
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
	memset(&man, 0, sizeof(man));
	man.items = g_ptr_array_new_with_free_func(bak_entry_free);
	for (i = 0; i < G_N_ELEMENTS(meta_files); ++i) {
		char *p = g_build_filename(cfg, meta_files[i], NULL);
		char *rel = g_strdup_printf("meta/%s", meta_files[i]);

		bak_add_file(&man, p, rel);
		g_free(rel);
		g_free(p);
	}
	g_free(cfg);

	dir = covers_dir();
	bak_collect_dir(&man, dir, "covers");
	g_free(dir);
	dir = playlists_dir();
	bak_collect_dir(&man, dir, "playlists");
	g_free(dir);
	dir = lyrics_dir();
	bak_collect_dir(&man, dir, "lyrics");
	g_free(dir);
	if (include_audio) {
		dir = audio_dir();
		bak_collect_dir(&man, dir, "audio");
		g_free(dir);
	}
	tmp = g_strdup_printf("%s.tmp", dst_path);
	if (man.overflow) {
		if (err_msg)
			g_snprintf(err_msg, err_cap, "%s", man.overflow_msg);
		goto cleanup;
	}

	io_buf = g_malloc(65536);
	fp = fopen(tmp, "wb");
	if (!fp) {
		if (err_msg)
			g_snprintf(err_msg, err_cap, "无法创建备份文件");
		goto cleanup;
	}
	if (fwrite(BAK_MAGIC, 1, 8, fp) != 8 ||
	    !write_be32(fp, (uint32_t)man.items->len))
		goto write_fail;

	for (i = 0; i < man.items->len; ++i) {
		const struct bak_entry *e = g_ptr_array_index(man.items, i);
		FILE *sf = fopen(e->src_path, "rb");
		uint16_t plen = (uint16_t)strlen(e->rel_path);
		uint64_t rem = e->size;

		if (!sf) {
			if (err_msg)
				g_snprintf(err_msg, err_cap,
					   "导出失败：源文件无法读取");
			goto cleanup;
		}
		if (!write_be16(fp, plen) ||
		    fwrite(e->rel_path, 1, plen, fp) != plen ||
		    !write_be64(fp, rem)) {
			fclose(sf);
			goto write_fail;
		}
		while (rem > 0) {
			size_t want = rem > 65536 ? 65536 : (size_t)rem;
			size_t nr = fread(io_buf, 1, want, sf);

			if (nr == 0) {
				fclose(sf);
				if (err_msg)
					g_snprintf(err_msg, err_cap,
						   "导出失败：读取源文件提前结束");
				goto cleanup;
			}
			if (fwrite(io_buf, 1, nr, fp) != nr) {
				fclose(sf);
				goto write_fail;
			}
			rem -= nr;
		}
		{
			uint8_t extra;

			if (fread(&extra, 1, 1, sf) != 0) {
				fclose(sf);
				if (err_msg)
					g_snprintf(err_msg, err_cap,
						   "导出失败：源文件在打包期间发生变化，请重试");
				goto cleanup;
			}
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
		*out_files = (int)man.items->len;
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
	g_ptr_array_unref(man.items);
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
		    strcmp(name, "covers.tsv") == 0 ||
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

static char *parse_json_str_at(const char *q, size_t max_bytes);

static const char *bak_skip_ws(const char *p)
{
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
		++p;
	return p;
}

static const char *bak_advance_jstr(const char *p)
{
	if (!p || *p != '"')
		return p;
	++p;
	while (*p && *p != '"') {
		if (*p == '\\' && p[1])
			p += 2;
		else
			++p;
	}
	return (*p == '"') ? p + 1 : p;
}

static const char *bak_skip_jval(const char *p)
{
	int depth = 0;

	p = bak_skip_ws(p);
	if (!p || !*p)
		return p;
	if (*p == '"')
		return bak_advance_jstr(p);
	if (*p == '{' || *p == '[') {
		char open = *p++;
		char close = (open == '{') ? '}' : ']';

		depth = 1;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = bak_advance_jstr(p);
				continue;
			}
			if (*p == open)
				++depth;
			else if (*p == close)
				--depth;
			++p;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' &&
	       *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
		++p;
	return p;
}

static void bak_sanitize_tsv(char *s)
{
	for (; s && *s; ++s) {
		if (*s == '\t' || *s == '\r' || *s == '\n')
			*s = ' ';
	}
}

static bool convert_android_favs_json(const char *json, const char *out_path)
{
	const char *p = bak_skip_ws(json);
	GString *gs;
	bool ok;

	if (!p || *p != '[')
		return false;
	++p;
	gs = g_string_new("# lumigtk-favorites v1\n");
	while (*(p = bak_skip_ws(p)) && *p != ']') {
		if (*p == ',') {
			++p;
			continue;
		}
		if (*p == '"') {
			char *v = parse_json_str_at(p, 512);

			p = bak_advance_jstr(p);
			if (v && is_safe_basename(v))
				g_string_append_printf(gs, "%s\n", v);
			g_free(v);
			continue;
		}
		++p;
	}
	ok = atomic_write_file(out_path, gs->str, gs->len);
	g_string_free(gs, TRUE);
	return ok;
}

static bool convert_android_pls_json(const char *json, const char *out_path)
{
	const char *p = bak_skip_ws(json);
	GString *gs;
	int seq = 0;
	bool ok;

	if (!p || *p != '[')
		return false;
	++p;
	gs = g_string_new("# lumigtk-playlists v1\n");
	while (*(p = bak_skip_ws(p)) && *p != ']') {
		char id[64] = { 0 };
		char name[256] = { 0 };
		char cover[256] = { 0 };
		GPtrArray *tracks;
		guint j;

		if (*p == ',') {
			++p;
			continue;
		}
		if (*p != '{') {
			++p;
			continue;
		}
		tracks = g_ptr_array_new_with_free_func(g_free);
		++p;
		while (*(p = bak_skip_ws(p)) && *p != '}') {
			char *k;

			if (*p == ',') {
				++p;
				continue;
			}
			if (*p != '"') {
				++p;
				continue;
			}
			k = parse_json_str_at(p, 64);
			p = bak_skip_ws(bak_advance_jstr(p));
			if (*p == ':')
				p = bak_skip_ws(p + 1);
			if (k && strcmp(k, "id") == 0 && *p == '"') {
				char *v = parse_json_str_at(p, 60);

				if (v) {
					bak_sanitize_tsv(v);
					g_snprintf(id, sizeof(id), "%s", v);
				}
				g_free(v);
				p = bak_advance_jstr(p);
			} else if (k && strcmp(k, "name") == 0 && *p == '"') {
				char *v = parse_json_str_at(p, 250);

				if (v) {
					bak_sanitize_tsv(v);
					g_snprintf(name, sizeof(name), "%s", v);
				}
				g_free(v);
				p = bak_advance_jstr(p);
			} else if (k && strcmp(k, "cover") == 0 && *p == '"') {
				char *v = parse_json_str_at(p, 250);

				if (v && (strcmp(v, ":none") == 0 ||
					  is_safe_basename(v)))
					g_snprintf(cover, sizeof(cover), "%s", v);
				g_free(v);
				p = bak_advance_jstr(p);
			} else if (k && strcmp(k, "tracks") == 0 && *p == '[') {
				++p;
				while (*(p = bak_skip_ws(p)) && *p != ']') {
					if (*p == ',') {
						++p;
						continue;
					}
					if (*p == '"') {
						char *tv = parse_json_str_at(p, 512);

						p = bak_advance_jstr(p);
						if (tv && is_safe_basename(tv))
							g_ptr_array_add(tracks, tv);
						else
							g_free(tv);
						continue;
					}
					p = bak_skip_jval(p);
				}
				if (*p == ']')
					++p;
			} else {
				p = bak_skip_jval(p);
			}
			g_free(k);
		}
		if (*p == '}')
			++p;
		if (!id[0])
			g_snprintf(id, sizeof(id), "and_%04d", ++seq);
		if (name[0]) {
			g_string_append_printf(gs, "P\t%s\t%s\t%s\n",
					       id, name, cover);
			for (j = 0; j < tracks->len; ++j)
				g_string_append_printf(
					gs, "T\t%s\t%s\n", id,
					(const char *)g_ptr_array_index(tracks, j));
		}
		g_ptr_array_unref(tracks);
	}
	ok = atomic_write_file(out_path, gs->str, gs->len);
	g_string_free(gs, TRUE);
	return ok;
}

static bool convert_android_covs_json(const char *json, const char *out_path)
{
	const char *p = bak_skip_ws(json);
	GString *gs;
	bool ok;

	if (!p || *p != '{')
		return false;
	++p;
	gs = g_string_new("# lumigtk-covers v1\n");
	while (*(p = bak_skip_ws(p)) && *p != '}') {
		char *track;
		char auto_f[256] = { 0 };
		char cus_f[256] = { 0 };

		if (*p == ',') {
			++p;
			continue;
		}
		if (*p != '"') {
			++p;
			continue;
		}
		track = parse_json_str_at(p, 512);
		p = bak_skip_ws(bak_advance_jstr(p));
		if (*p == ':')
			p = bak_skip_ws(p + 1);
		if (*p == '{') {
			++p;
			while (*(p = bak_skip_ws(p)) && *p != '}') {
				char *k;

				if (*p == ',') {
					++p;
					continue;
				}
				if (*p != '"') {
					++p;
					continue;
				}
				k = parse_json_str_at(p, 32);
				p = bak_skip_ws(bak_advance_jstr(p));
				if (*p == ':')
					p = bak_skip_ws(p + 1);
				if (k && strcmp(k, "auto") == 0 && *p == '"') {
					char *v = parse_json_str_at(p, 250);

					if (v && is_safe_basename(v))
						g_snprintf(auto_f, sizeof(auto_f),
							   "%s", v);
					g_free(v);
					p = bak_advance_jstr(p);
				} else if (k && strcmp(k, "custom") == 0 &&
					   *p == '"') {
					char *v = parse_json_str_at(p, 250);

					if (v && is_safe_basename(v))
						g_snprintf(cus_f, sizeof(cus_f),
							   "%s", v);
					g_free(v);
					p = bak_advance_jstr(p);
				} else {
					p = bak_skip_jval(p);
				}
				g_free(k);
			}
			if (*p == '}')
				++p;
		} else {
			p = bak_skip_jval(p);
		}
		if (track && is_safe_basename(track) && (auto_f[0] || cus_f[0]))
			g_string_append_printf(gs, "%s\t%s\t%s\n",
					       track, auto_f, cus_f);
		g_free(track);
	}
	ok = atomic_write_file(out_path, gs->str, gs->len);
	g_string_free(gs, TRUE);
	return ok;
}

struct staged_bak_item {
	char	*stage_path;
	char	*dst_path;
	char	*undo_path;
	bool	had_prev;
};

static void staged_bak_item_free(gpointer p)
{
	struct staged_bak_item *it = p;

	if (!it)
		return;
	if (it->stage_path)
		g_unlink(it->stage_path);
	if (it->undo_path)
		g_unlink(it->undo_path);
	g_free(it->stage_path);
	g_free(it->dst_path);
	g_free(it->undo_path);
	g_free(it);
}

static bool bak_copy_file_simple(const char *src, const char *dst)
{
	FILE *sf = fopen(src, "rb");
	FILE *df;
	uint8_t *buf;
	size_t n;
	bool ok = false;

	if (!sf)
		return false;
	df = fopen(dst, "wb");
	if (!df) {
		fclose(sf);
		return false;
	}
	buf = g_malloc(65536);
	while ((n = fread(buf, 1, 65536, sf)) > 0) {
		if (fwrite(buf, 1, n, df) != n)
			break;
	}
	ok = !ferror(sf) && !ferror(df) && fflush(df) == 0;
	g_free(buf);
	fclose(sf);
	if (fclose(df) != 0)
		ok = false;
	if (!ok)
		g_unlink(dst);
	return ok;
}

bool backup_import(const char *src_path, int *out_files,
		   char *err_msg, size_t err_cap)
{
	FILE *fp = NULL;
	uint8_t *io_buf = NULL;
	GPtrArray *staged = NULL;
	char *cfg = NULL;
	char *stage_tmpl = NULL;
	char *stage_dir = NULL;
	char magic[8];
	uint32_t count = 0;
	uint64_t total_bytes = 0;
	uint32_t i;
	guint k;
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
	cfg = config_dir();
	stage_tmpl = g_build_filename(cfg, "bak_stage_XXXXXX", NULL);
	stage_dir = g_mkdtemp(stage_tmpl);
	stage_tmpl = NULL;
	if (!stage_dir) {
		if (err_msg)
			g_snprintf(err_msg, err_cap, "无法创建临时校验目录");
		goto cleanup;
	}
	staged = g_ptr_array_new_with_free_func(staged_bak_item_free);
	io_buf = g_malloc(65536);

	/* 阶段 1：全部条目解包至独立暂存目录并校验，绝不碰正式曲库 */
	for (i = 0; i < count; ++i) {
		uint16_t plen = 0;
		uint64_t dlen = 0;
		char rel[512];
		char *dst = NULL;
		char *stg = NULL;
		bool is_afav = false;
		bool is_apl = false;
		bool is_acov = false;
		bool is_img;
		uint64_t rem;

		if (!read_be16(fp, &plen) || plen == 0 || plen >= sizeof(rel))
			goto cleanup;
		if (fread(rel, 1, plen, fp) != plen)
			goto cleanup;
		rel[plen] = '\0';
		if (!read_be64(fp, &dlen) || dlen > BAK_MAX_FILE ||
		    dlen > BAK_MAX_TOTAL ||
		    total_bytes > BAK_MAX_TOTAL - dlen) {
			if (err_msg)
				g_snprintf(err_msg, err_cap,
					   "备份文件总大小超出安全上限");
			goto cleanup;
		}
		total_bytes += dlen;
		if (strncmp(rel, "audio/", 6) == 0 && dlen == 0) {
			if (err_msg)
				g_snprintf(err_msg, err_cap,
					   "备份包含零字节音频文件，已拒绝恢复");
			goto cleanup;
		}
		if (strcmp(rel, "meta/favorites.json") == 0)
			is_afav = true;
		else if (strcmp(rel, "meta/playlists.json") == 0)
			is_apl = true;
		else if (strcmp(rel, "meta/covers_index.json") == 0)
			is_acov = true;

		if (is_afav || is_apl || is_acov) {
			char *jbuf;
			bool conv_ok;

			if (dlen > 4ULL * 1024ULL * 1024ULL) {
				if (err_msg)
					g_snprintf(err_msg, err_cap,
						   "备份元数据过大");
				goto cleanup;
			}
			jbuf = g_malloc((gsize)dlen + 1);
			if (dlen > 0 && fread(jbuf, 1, (size_t)dlen, fp) != (size_t)dlen) {
				g_free(jbuf);
				goto cleanup;
			}
			jbuf[dlen] = '\0';
			stg = g_strdup_printf("%s/item_%u.dat", stage_dir, i);
			if (is_afav) {
				conv_ok = convert_android_favs_json(jbuf, stg);
				dst = g_build_filename(cfg, "favorites.tsv", NULL);
			} else if (is_apl) {
				conv_ok = convert_android_pls_json(jbuf, stg);
				dst = g_build_filename(cfg, "playlists.tsv", NULL);
			} else {
				conv_ok = convert_android_covs_json(jbuf, stg);
				dst = g_build_filename(cfg, "covers.tsv", NULL);
			}
			g_free(jbuf);
			if (!conv_ok) {
				g_free(stg);
				g_free(dst);
				if (err_msg)
					g_snprintf(err_msg, err_cap,
						   "暂存元数据转换失败");
				goto cleanup;
			}
		} else {
			dst = resolve_restore_target(rel);
			is_img = strncmp(rel, "covers/", 7) == 0 ||
				 strncmp(rel, "playlists/", 10) == 0;
			rem = dlen;
			if (dst) {
				FILE *df;

				stg = g_strdup_printf("%s/item_%u.dat", stage_dir, i);
				df = fopen(stg, "wb");
				if (!df) {
					g_free(stg);
					g_free(dst);
					if (err_msg)
						g_snprintf(err_msg, err_cap,
							   "无法写入暂存文件");
					goto cleanup;
				}
				while (rem > 0) {
					size_t want = rem > 65536 ? 65536 : (size_t)rem;
					size_t nr = fread(io_buf, 1, want, fp);

					if (nr != want) {
						fclose(df);
						g_unlink(stg);
						g_free(stg);
						g_free(dst);
						goto cleanup;
					}
					if (fwrite(io_buf, 1, nr, df) != nr) {
						fclose(df);
						g_unlink(stg);
						g_free(stg);
						g_free(dst);
						if (err_msg)
							g_snprintf(err_msg, err_cap,
								   "磁盘空间不足，恢复中断");
						goto cleanup;
					}
					rem -= nr;
				}
				if (ferror(df) || fflush(df) != 0 || fclose(df) != 0) {
					g_unlink(stg);
					g_free(stg);
					g_free(dst);
					if (err_msg)
						g_snprintf(err_msg, err_cap,
							   "暂存文件落盘失败");
					goto cleanup;
				}
				if (is_img && !is_safe_image_file(stg)) {
					g_unlink(stg);
					g_free(stg);
					g_free(dst);
					stg = NULL;
					dst = NULL;
				}
			} else {
				while (rem > 0) {
					size_t want = rem > 65536 ? 65536 : (size_t)rem;
					size_t nr = fread(io_buf, 1, want, fp);

					if (nr != want)
						goto cleanup;
					rem -= nr;
				}
			}
		}

		if (dst && stg) {
			int dup_idx = -1;
			int new_prio = (is_afav || is_apl || is_acov) ? 1 : 2;
			guint di;

			for (di = 0; di < staged->len; ++di) {
				struct staged_bak_item *ex =
					g_ptr_array_index(staged, di);

				if (strcmp(ex->dst_path, dst) == 0) {
					dup_idx = (int)di;
					break;
				}
			}
			if (dup_idx >= 0) {
				struct staged_bak_item *ex =
					g_ptr_array_index(staged, (guint)dup_idx);
				int old_prio = ex->had_prev ? 2 : 1;

				/* 同目标路径去重：原生 TSV 优先于兼容 JSON */
				if (new_prio >= old_prio) {
					g_unlink(ex->stage_path);
					g_free(ex->stage_path);
					ex->stage_path = stg;
					ex->had_prev = (new_prio == 2);
				} else {
					g_unlink(stg);
					g_free(stg);
				}
				g_free(dst);
			} else {
				struct staged_bak_item *it =
					g_new0(struct staged_bak_item, 1);

				it->stage_path = stg;
				it->dst_path = dst;
				it->had_prev = (new_prio == 2);
				g_ptr_array_add(staged, it);
			}
		}
	}

	/* 阶段 2：严格校验 LUMIEOF1 尾标后才提交 */
	if (fread(magic, 1, 8, fp) != 8 || memcmp(magic, BAK_EOF, 8) != 0)
		goto cleanup;

	/* 阶段 3：提交前备份现有文件，任一步失败自动回滚 */
	for (k = 0; k < staged->len; ++k) {
		struct staged_bak_item *it = g_ptr_array_index(staged, k);

		it->had_prev = false;
		if (g_file_test(it->dst_path, G_FILE_TEST_IS_REGULAR)) {
			it->undo_path = g_strdup_printf("%s/undo_%u.dat",
							stage_dir, k);
			if (!bak_copy_file_simple(it->dst_path, it->undo_path)) {
				if (err_msg)
					g_snprintf(err_msg, err_cap,
						   "无法备份现有文件，恢复已取消");
				goto cleanup;
			}
			it->had_prev = true;
		}
	}
	for (k = 0; k < staged->len; ++k) {
		struct staged_bak_item *it = g_ptr_array_index(staged, k);

		if (!move_or_copy_replace(it->stage_path, it->dst_path)) {
			guint r;

			for (r = k; r > 0; --r) {
				struct staged_bak_item *prev =
					g_ptr_array_index(staged, r - 1);

				if (prev->had_prev)
					move_or_copy_replace(prev->undo_path,
							     prev->dst_path);
				else
					g_unlink(prev->dst_path);
			}
			if (err_msg)
				g_snprintf(err_msg, err_cap,
					   "恢复写入失败，已回滚原有文件");
			goto cleanup;
		}
	}
	ok = true;
	if (out_files)
		*out_files = (int)staged->len;

cleanup:
	if (!ok && err_msg && !err_msg[0])
		g_snprintf(err_msg, err_cap, "备份文件损坏或已截断");
	if (staged)
		g_ptr_array_unref(staged);
	if (stage_dir) {
		g_rmdir(stage_dir);
		g_free(stage_dir);
	}
	g_free(stage_tmpl);
	g_free(cfg);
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
					if (cp != 0 &&
					    (cp < 0xD800U || cp > 0xDFFFU))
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
