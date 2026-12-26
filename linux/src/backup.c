/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 端跨端 .lumibak 迁移备份（与 Windows / Android 100% 字节级互通）
 * 与官方服务器（https://lumigtk.mikutrive.us.ci/api/overview）更新检测模块。
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "backup.h"
#include "common.h"

#define BAK_MAGIC	"LUMIBAK1"
#define BAK_EOF		"LUMIEOF1"
#define BAK_MAX_FILE	(256ULL * 1024ULL * 1024ULL)
#define BAK_MAX_ENTRIES	20000U
#define UPDATE_API_URL	"https://lumigtk.mikutrive.us.ci/api/overview"
#define UPDATE_SITE_URL	"https://lumigtk.mikutrive.us.ci/#download"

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
	char			summary[256];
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

static void bak_add_file(GPtrArray *list, const char *src, const char *rel)
{
	struct stat st;
	struct bak_entry *e;

	if (!src || !rel || strlen(rel) >= 500)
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
		"favorites.tsv", "sources.tsv", "tags.tsv",
		"stats.tsv", "replaygain.tsv",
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
	fwrite(BAK_MAGIC, 1, 8, fp);
	write_be32(fp, (uint32_t)list->len);

	for (i = 0; i < list->len; ++i) {
		const struct bak_entry *e = g_ptr_array_index(list, i);
		FILE *sf = fopen(e->src_path, "rb");
		uint16_t plen = (uint16_t)strlen(e->rel_path);
		uint64_t rem = e->size;

		write_be16(fp, plen);
		fwrite(e->rel_path, 1, plen, fp);
		if (!sf) {
			write_be64(fp, 0);
			continue;
		}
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
	if (!ferror(fp) && fflush(fp) == 0 && fclose(fp) == 0) {
		fp = NULL;
		ok = move_or_copy_replace(tmp, dst_path);
	}
	if (ok && out_files)
		*out_files = (int)list->len;
	else if (!ok && err_msg)
		g_snprintf(err_msg, err_cap, "写入备份文件失败");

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
		    strcmp(name, "favorites.tsv") == 0 ||
		    strcmp(name, "track_order.txt") == 0 ||
		    strcmp(name, "sources.tsv") == 0 ||
		    strcmp(name, "tags.tsv") == 0 ||
		    strcmp(name, "stats.tsv") == 0 ||
		    strcmp(name, "replaygain.tsv") == 0 ||
		    strcmp(name, "settings.ini") == 0)
			dir = config_dir();
	} else if (strncmp(rel, "covers/", 7) == 0) {
		dir = covers_dir();
	} else if (strncmp(rel, "lyrics/", 7) == 0) {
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
		if (!read_be64(fp, &dlen) || dlen > BAK_MAX_FILE)
			goto cleanup;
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
			if (df)
				fwrite(io_buf, 1, nr, df);
			rem -= nr;
		}
		if (df) {
			if (!ferror(df) && fflush(df) == 0 && fclose(df) == 0 &&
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

/* ---------- 官方服务器检查更新 ---------- */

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

static bool extract_linux_ver(const char *json, char *out, size_t cap)
{
	const char *p;
	const char *vk;
	const char *q1;
	const char *q2;
	size_t len;

	if (!json)
		return false;
	p = strstr(json, "\"id\":\"linux\"");
	if (!p)
		p = strstr(json, "\"id\": \"linux\"");
	if (!p)
		return false;
	vk = strstr(p, "\"version\"");
	if (!vk || vk - p > 400)
		return false;
	q1 = strchr(vk + 9, '"');
	if (!q1)
		return false;
	q2 = strchr(q1 + 1, '"');
	if (!q2 || q2 <= q1 + 1)
		return false;
	len = (size_t)(q2 - (q1 + 1));
	if (len >= cap)
		len = cap - 1;
	memcpy(out, q1 + 1, len);
	out[len] = '\0';
	return out[0] != '\0';
}

static gboolean update_done_idle(gpointer p)
{
	struct update_job *job = p;

	if (job->cb)
		job->cb(job->ok, job->has_update, job->latest_ver,
			job->summary, UPDATE_SITE_URL, job->data);
	g_free(job);
	return G_SOURCE_REMOVE;
}

static gpointer update_worker(gpointer p)
{
	struct update_job *job = p;
	const char *argv[] = {
		"curl", "-fsSL", "--max-redirs", "0", "--connect-timeout", "8",
		"--max-time", "12", UPDATE_API_URL, NULL,
	};
	char *out = NULL;
	char *err = NULL;

	if (run_command(argv, &out, &err) &&
	    extract_linux_ver(out, job->latest_ver, sizeof(job->latest_ver))) {
		job->ok = true;
		job->has_update = version_is_newer(job->latest_ver,
						   APP_VERSION);
		if (job->has_update) {
			g_snprintf(job->summary, sizeof(job->summary),
				   "发现新版本 %s（当前 v%s），可前往官方服务器下载更新。",
				   job->latest_ver, APP_VERSION);
		} else {
			g_snprintf(job->summary, sizeof(job->summary),
				   "当前已是最新版本 v%s（官方线上 %s）。",
				   APP_VERSION, job->latest_ver);
		}
	} else {
		job->ok = false;
		g_snprintf(job->summary, sizeof(job->summary),
			   "连接官方服务器失败，请检查网络后重试。");
	}
	g_free(out);
	g_free(err);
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
