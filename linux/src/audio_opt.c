/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 版本化曲库音频体积优化引擎（与 Windows win_audio_opt.c / Android AudioOptimizer 1:1 一致）：
 * - 通过 ffmpeg 转码为紧凑 AAC-LC (.m4a)，支持 128k / 192k / 256k 码率与可选起止裁剪；
 * - 记录 audio_opt_state.tsv (文件名, 模块版本, 大小, 修改时间)，普通升级不重复处理；
 * - 后台每优化一首自动重扫新入队曲目，避让当前正在播放的曲目并实时回报已省字节数。
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_opt.h"
#include "common.h"

struct opt_rec {
	int		ver;
	uint64_t	size;
	int64_t		mtime;
};

struct opt_job {
	opt_progress_fn	on_prog;
	opt_done_fn	on_done;
	void		*data;
};

static GMutex opt_lock;
static int target_kbps = 128;
static bool opt_running;
static bool opt_stop_req;
static bool opt_rescan_req;
static char *cur_playing_path;

static char *state_path(void)
{
	char *dir = config_dir();
	char *p = g_build_filename(dir, "audio_opt_state.tsv", NULL);

	g_free(dir);
	return p;
}

static GHashTable *load_state_locked(void)
{
	GHashTable *ht = g_hash_table_new_full(g_str_hash, g_str_equal,
					       g_free, g_free);
	char *p = state_path();
	char *content = NULL;

	if (g_file_get_contents(p, &content, NULL, NULL) && content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		guint i;

		for (i = 0; lines[i]; ++i) {
			gchar **cols;
			struct opt_rec *r;

			if (!lines[i][0] || lines[i][0] == '#')
				continue;
			cols = g_strsplit(lines[i], "\t", 4);
			if (g_strv_length(cols) >= 4 && cols[0][0]) {
				r = g_new0(struct opt_rec, 1);
				r->ver = atoi(cols[1]);
				r->size = g_ascii_strtoull(cols[2], NULL, 10);
				r->mtime = g_ascii_strtoll(cols[3], NULL, 10);
				if (r->ver > 0)
					g_hash_table_replace(ht,
							     g_strdup(cols[0]),
							     r);
				else
					g_free(r);
			}
			g_strfreev(cols);
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
	return ht;
}

static void save_state_locked(GHashTable *ht)
{
	GString *buf = g_string_new("# lumigtk-audio-opt-state v1\n");
	GHashTableIter iter;
	gpointer k, v;
	char *p = state_path();

	g_hash_table_iter_init(&iter, ht);
	while (g_hash_table_iter_next(&iter, &k, &v)) {
		const char *name = k;
		const struct opt_rec *r = v;

		g_string_append_printf(buf, "%s\t%d\t%llu\t%lld\n", name,
				       r->ver, (unsigned long long)r->size,
				       (long long)r->mtime);
	}
	atomic_write_file(p, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(p);
}

void audio_opt_set_bitrate(int kbps)
{
	g_mutex_lock(&opt_lock);
	target_kbps = (kbps == 192 || kbps == 256) ? kbps : 128;
	g_mutex_unlock(&opt_lock);
}

int audio_opt_get_bitrate(void)
{
	int kbps;

	g_mutex_lock(&opt_lock);
	kbps = (target_kbps == 192 || target_kbps == 256) ? target_kbps : 128;
	g_mutex_unlock(&opt_lock);
	return kbps;
}

bool audio_opt_remux_m4a(const char *src_path, const char *dst_path,
			 char **err_out)
{
	const char *argv[] = {
		"ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
		"-protocol_whitelist", "file",
		"-y", "-i", src_path,
		"-map", "0:a:0", "-vn", "-c:a", "copy",
		"-movflags", "+faststart", dst_path, NULL,
	};
	char *out = NULL;
	char *err = NULL;
	bool ok;
	GStatBuf st;

	if (!src_path || !dst_path)
		return false;
	ok = run_command(argv, &out, &err);
	if (ok && (g_stat(dst_path, &st) != 0 || st.st_size < 1024))
		ok = false;
	if (!ok) {
		g_unlink(dst_path);
		if (err_out)
			*err_out = g_strdup(err ? err : "ffmpeg 快速封装失败");
	}
	g_free(out);
	g_free(err);
	return ok;
}

bool audio_opt_encode_m4a(const char *src_path, const char *dst_path,
			  double start_sec, double end_sec, char **err_out)
{
	const char *argv[32];
	char br[16];
	char ss_buf[32];
	char to_buf[32];
	char *out = NULL;
	char *err = NULL;
	int kbps;
	int n = 0;
	bool ok;
	GStatBuf st;

	if (!src_path || !dst_path)
		return false;
	g_mutex_lock(&opt_lock);
	kbps = target_kbps;
	g_mutex_unlock(&opt_lock);
	g_snprintf(br, sizeof(br), "%dk", kbps);

	argv[n++] = "ffmpeg";
	argv[n++] = "-nostdin";
	argv[n++] = "-hide_banner";
	argv[n++] = "-loglevel";
	argv[n++] = "error";
	argv[n++] = "-protocol_whitelist";
	argv[n++] = "file";
	argv[n++] = "-threads";
	argv[n++] = "2";
	argv[n++] = "-y";
	if (start_sec > 0.0) {
		g_ascii_formatd(ss_buf, sizeof(ss_buf), "%.3f", start_sec);
		argv[n++] = "-ss";
		argv[n++] = ss_buf;
	}
	argv[n++] = "-i";
	argv[n++] = src_path;
	if (end_sec > 0.0 && end_sec > (start_sec > 0.0 ? start_sec : 0.0)) {
		double dur = end_sec - (start_sec > 0.0 ? start_sec : 0.0);

		g_ascii_formatd(to_buf, sizeof(to_buf), "%.3f", dur);
		argv[n++] = "-t";
		argv[n++] = to_buf;
	}
	argv[n++] = "-map";
	argv[n++] = "0:a:0";
	argv[n++] = "-vn";
	argv[n++] = "-c:a";
	argv[n++] = "aac";
	argv[n++] = "-b:a";
	argv[n++] = br;
	argv[n++] = "-movflags";
	argv[n++] = "+faststart";
	argv[n++] = dst_path;
	argv[n] = NULL;

	ok = run_command(argv, &out, &err);
	if (ok && (g_stat(dst_path, &st) != 0 || st.st_size < 1024))
		ok = false;
	if (!ok && err_out)
		*err_out = g_strdup(err ? err : "ffmpeg 转码失败");
	g_free(out);
	g_free(err);
	return ok;
}

void audio_opt_mark_current(const char *audio_path)
{
	GStatBuf st;
	char *fname;
	GHashTable *ht;
	struct opt_rec *r;

	if (!audio_path || g_stat(audio_path, &st) != 0)
		return;
	fname = g_path_get_basename(audio_path);
	g_mutex_lock(&opt_lock);
	ht = load_state_locked();
	r = g_new0(struct opt_rec, 1);
	r->ver = AUDIO_OPT_VERSION;
	r->size = (uint64_t)st.st_size;
	r->mtime = (int64_t)st.st_mtime;
	g_hash_table_replace(ht, g_strdup(fname), r);
	save_state_locked(ht);
	g_hash_table_unref(ht);
	g_mutex_unlock(&opt_lock);
	g_free(fname);
}

void audio_opt_rename_record(const char *old_fname, const char *new_fname)
{
	GHashTable *ht;
	struct opt_rec *old;

	if (!old_fname || !new_fname || strcmp(old_fname, new_fname) == 0)
		return;
	g_mutex_lock(&opt_lock);
	ht = load_state_locked();
	old = g_hash_table_lookup(ht, old_fname);
	if (old) {
		struct opt_rec *cp = g_memdup2(old, sizeof(*old));

		g_hash_table_remove(ht, old_fname);
		g_hash_table_replace(ht, g_strdup(new_fname), cp);
		save_state_locked(ht);
	}
	g_hash_table_unref(ht);
	g_mutex_unlock(&opt_lock);
}

void audio_opt_remove_record(const char *fname)
{
	GHashTable *ht;

	if (!fname || !*fname)
		return;
	g_mutex_lock(&opt_lock);
	ht = load_state_locked();
	if (g_hash_table_remove(ht, fname))
		save_state_locked(ht);
	g_hash_table_unref(ht);
	g_mutex_unlock(&opt_lock);
}

void audio_opt_set_playing(const char *playing_path)
{
	g_mutex_lock(&opt_lock);
	g_free(cur_playing_path);
	cur_playing_path = (playing_path && *playing_path)
			   ? g_strdup(playing_path) : NULL;
	g_mutex_unlock(&opt_lock);
}

static bool is_playing_now(const char *path)
{
	bool hit;

	g_mutex_lock(&opt_lock);
	hit = cur_playing_path && strcmp(cur_playing_path, path) == 0;
	g_mutex_unlock(&opt_lock);
	return hit;
}

static bool is_heavy_ext(const char *name)
{
	const char *dot = strrchr(name, '.');

	if (!dot)
		return false;
	return g_ascii_strcasecmp(dot, ".flac") == 0 ||
	       g_ascii_strcasecmp(dot, ".wav") == 0 ||
	       g_ascii_strcasecmp(dot, ".ogg") == 0 ||
	       g_ascii_strcasecmp(dot, ".opus") == 0;
}

struct idle_prog {
	opt_progress_fn		fn;
	void			*data;
	struct opt_progress_ev	ev;
};

static gboolean deliver_prog(gpointer p)
{
	struct idle_prog *ip = p;

	if (ip->fn)
		ip->fn(&ip->ev, ip->data);
	g_free(ip->ev.old_fname);
	g_free(ip->ev.new_fname);
	g_free(ip->ev.text);
	g_free(ip);
	return G_SOURCE_REMOVE;
}

static void post_prog(struct opt_job *job, int done, int total, double frac,
		      uint64_t saved, const char *old_f, const char *new_f,
		      const char *text)
{
	struct idle_prog *ip = g_new0(struct idle_prog, 1);

	ip->fn = job->on_prog;
	ip->data = job->data;
	ip->ev.done = done;
	ip->ev.total = total;
	ip->ev.fraction = frac;
	ip->ev.bytes_saved = saved;
	ip->ev.old_fname = old_f ? g_strdup(old_f) : NULL;
	ip->ev.new_fname = new_f ? g_strdup(new_f) : NULL;
	ip->ev.text = text ? g_strdup(text) : NULL;
	g_idle_add(deliver_prog, ip);
}

struct idle_done {
	opt_done_fn		fn;
	void			*data;
	struct opt_done_ev	ev;
};

static gboolean deliver_done(gpointer p)
{
	struct idle_done *id = p;

	if (id->fn)
		id->fn(&id->ev, id->data);
	g_free(id);
	return G_SOURCE_REMOVE;
}

static GPtrArray *collect_pending(const char *dir)
{
	GPtrArray *list = g_ptr_array_new_with_free_func(g_free);
	GDir *d = g_dir_open(dir, 0, NULL);
	GHashTable *ht;
	const char *name;

	if (!d)
		return list;
	g_mutex_lock(&opt_lock);
	ht = load_state_locked();
	g_mutex_unlock(&opt_lock);

	while ((name = g_dir_read_name(d))) {
		char *full;
		GStatBuf st;
		struct opt_rec *r;

		if (!is_supported_audio(name))
			continue;
		full = g_build_filename(dir, name, NULL);
		if (g_stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
			r = g_hash_table_lookup(ht, name);
			if (!r || r->ver < AUDIO_OPT_VERSION ||
			    r->size != (uint64_t)st.st_size ||
			    r->mtime != (int64_t)st.st_mtime)
				g_ptr_array_add(list, g_strdup(name));
		}
		g_free(full);
	}
	g_hash_table_unref(ht);
	g_dir_close(d);
	return list;
}

static char *unique_m4a_path(const char *dir, const char *src_name)
{
	char *stem = g_strdup(src_name);
	char *dot = strrchr(stem, '.');
	char *fname;
	char *cand;
	char *base;
	int n = 2;

	if (dot)
		*dot = '\0';
	fname = g_strdup_printf("%s.m4a", stem);
	cand = g_build_filename(dir, fname, NULL);
	g_free(fname);
	base = g_path_get_basename(cand);
	if (g_ascii_strcasecmp(src_name, base) == 0) {
		g_free(base);
		g_free(stem);
		return cand;
	}
	g_free(base);
	while (g_file_test(cand, G_FILE_TEST_EXISTS) && n < 10000) {
		g_free(cand);
		fname = g_strdup_printf("%s (%d).m4a", stem, n++);
		cand = g_build_filename(dir, fname, NULL);
		g_free(fname);
	}
	g_free(stem);
	return cand;
}

static gpointer opt_worker(gpointer p)
{
	struct opt_job *job = p;
	struct opt_done_ev sum = { 0 };
	char *adir = audio_dir();
	char *wdir = tmp_work_dir();

	for (;;) {
		GPtrArray *pending = collect_pending(adir);
		guint i;

		g_mutex_lock(&opt_lock);
		opt_rescan_req = false;
		g_mutex_unlock(&opt_lock);

		for (i = 0; i < pending->len; ++i) {
			const char *fname = g_ptr_array_index(pending, i);
			char *src = g_build_filename(adir, fname, NULL);
			char *tmp;
			GStatBuf st_old, st_new;
			bool stop_now;

			g_mutex_lock(&opt_lock);
			stop_now = opt_stop_req;
			g_mutex_unlock(&opt_lock);
			if (stop_now) {
				g_free(src);
				break;
			}
			if (is_playing_now(src)) {
				++sum.skipped_busy;
				g_free(src);
				continue;
			}
			if (g_stat(src, &st_old) != 0) {
				g_free(src);
				continue;
			}

			{
				char msg[256];

				g_snprintf(msg, sizeof(msg),
					   "正在优化体积 (%u/%u): %s",
					   i + 1, pending->len, fname);
				post_prog(job, (int)i, (int)pending->len,
					  (double)i / (double)pending->len,
					  sum.bytes_saved, NULL, NULL, msg);
			}

			tmp = g_strdup_printf("%s/opt_%08x.m4a", wdir,
					      g_random_int());
			if (!audio_opt_encode_m4a(src, tmp, -1.0, -1.0, NULL) ||
			    g_stat(tmp, &st_new) != 0) {
				++sum.failed;
				g_unlink(tmp);
				g_free(tmp);
				g_free(src);
				continue;
			}
			g_mutex_lock(&opt_lock);
			stop_now = opt_stop_req;
			g_mutex_unlock(&opt_lock);
			if (stop_now || is_playing_now(src)) {
				if (!stop_now)
					++sum.skipped_busy;
				g_unlink(tmp);
				g_free(tmp);
				g_free(src);
				if (stop_now)
					break;
				continue;
			}
			/* 替换前校验源文件未被用户删除或修改，防复活已删曲目 */
			{
				GStatBuf st_now;

				if (g_stat(src, &st_now) != 0 ||
				    st_now.st_size != st_old.st_size ||
				    st_now.st_mtime != st_old.st_mtime) {
					g_unlink(tmp);
					g_free(tmp);
					g_free(src);
					continue;
				}
			}
			/* 防负优化 */
			if (!is_heavy_ext(fname) &&
			    (uint64_t)st_new.st_size >=
				    ((uint64_t)st_old.st_size * 95ULL) /
					    100ULL) {
				g_unlink(tmp);
				audio_opt_mark_current(src);
			} else {
				char *dst = unique_m4a_path(adir, fname);
				bool same = strcmp(dst, src) == 0;

				/* 使用跨挂载点安全替换，彻底修复 tmpfs->ext4 EXDEV 失败 */
				if (move_or_copy_replace(tmp, dst)) {
					char *new_base = g_path_get_basename(dst);
					uint64_t saved = 0;

					if (!same) {
						g_unlink(src);
						audio_opt_remove_record(fname);
					}
					audio_opt_mark_current(dst);
					if (st_old.st_size > st_new.st_size)
						saved = (uint64_t)(st_old.st_size -
								   st_new.st_size);
					sum.bytes_saved += saved;
					++sum.optimized;
					post_prog(job, (int)(i + 1),
						  (int)pending->len,
						  (double)(i + 1) /
							  (double)pending->len,
						  sum.bytes_saved, fname,
						  new_base, NULL);
					g_free(new_base);
				} else {
					g_unlink(tmp);
					++sum.failed;
				}
				g_free(dst);
			}
			g_free(tmp);
			g_free(src);
		}
		g_ptr_array_unref(pending);

		g_mutex_lock(&opt_lock);
		if (!opt_rescan_req || opt_stop_req) {
			opt_running = false;
			g_mutex_unlock(&opt_lock);
			break;
		}
		g_mutex_unlock(&opt_lock);
	}

	g_free(adir);
	g_free(wdir);

	{
		struct idle_done *id = g_new0(struct idle_done, 1);

		id->fn = job->on_done;
		id->data = job->data;
		id->ev = sum;
		g_idle_add(deliver_done, id);
	}
	g_free(job);
	return NULL;
}

bool audio_opt_start_library(opt_progress_fn on_prog, opt_done_fn on_done,
			     void *data)
{
	struct opt_job *job;
	GThread *th;

	g_mutex_lock(&opt_lock);
	if (opt_running) {
		opt_rescan_req = true;
		g_mutex_unlock(&opt_lock);
		return true;
	}
	opt_running = true;
	opt_stop_req = false;
	opt_rescan_req = false;
	g_mutex_unlock(&opt_lock);

	job = g_new0(struct opt_job, 1);
	job->on_prog = on_prog;
	job->on_done = on_done;
	job->data = data;
	th = g_thread_try_new("audio-opt", opt_worker, job, NULL);
	if (!th) {
		g_mutex_lock(&opt_lock);
		opt_running = false;
		g_mutex_unlock(&opt_lock);
		g_free(job);
		return false;
	}
	g_thread_unref(th);
	return true;
}

bool audio_opt_is_running(void)
{
	bool r;

	g_mutex_lock(&opt_lock);
	r = opt_running;
	g_mutex_unlock(&opt_lock);
	return r;
}

void audio_opt_request_stop(void)
{
	g_mutex_lock(&opt_lock);
	opt_stop_req = true;
	opt_rescan_req = false;
	g_mutex_unlock(&opt_lock);
}
