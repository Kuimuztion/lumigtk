/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 视频链接导入引擎：
 * - 遍历全文查找首个受支持链接（B 站 / 抖音 / 快手及其短链）；
 * - 下载最佳音频并同步抓取封面 (--write-thumbnail) 与平台字幕 (--write-subs)；
 * - 通过 audio_opt_encode_m4a() 支持可选起止时间裁剪并输出紧凑 M4A，登记当前优化版本；
 * - 支持取消导入与后台在线更新 yt-dlp -U。
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "audio_opt.h"
#include "common.h"
#include "covers.h"
#include "importer.h"
#include "lyrics.h"

static const char *const supported_hosts[] = {
	"bilibili.com", "b23.tv", "douyin.com", "iesdouyin.com",
	"kuaishou.com", "chenzhongtv.com", NULL,
};

struct import_job {
	char			*url;
	double			start_sec;
	double			end_sec;
	char			*audio_path;
	char			*message;
	int			streams;
	bool			ok;
	import_progress_fn	progress;
	import_done_fn		done;
	void			*data;
};

struct progress_event {
	double			fraction;
	char			*text;
	import_progress_fn	fn;
	void			*data;
};

static bool url_char(unsigned char c)
{
	if (g_ascii_isalnum(c))
		return true;
	return c != '\0' && strchr("-._~:/?#&=%+@!*;,'", c) != NULL;
}

static bool host_matches(const char *host, size_t len, const char *domain)
{
	size_t dlen = strlen(domain);

	if (len < dlen ||
	    g_ascii_strncasecmp(host + len - dlen, domain, dlen) != 0)
		return false;
	return len == dlen || host[len - dlen - 1] == '.';
}

static bool host_supported(const char *url)
{
	const char *host = strstr(url, "://");
	size_t len = 0;
	size_t i;

	if (!host)
		return false;
	host += 3;
	while (host[len] && !strchr("/?#:", host[len]))
		++len;
	for (i = 0; supported_hosts[i]; ++i) {
		if (host_matches(host, len, supported_hosts[i]))
			return true;
	}
	return false;
}

char *importer_extract_url(const char *text)
{
	const char *pos = text;

	while (pos && *pos) {
		const char *p_https = strstr(pos, "https://");
		const char *p_http = strstr(pos, "http://");
		const char *start;
		GString *s;
		char *url;

		if (p_https && p_http)
			start = p_https < p_http ? p_https : p_http;
		else
			start = p_https ? p_https : p_http;
		if (!start)
			return NULL;

		s = g_string_new(NULL);
		pos = start;
		while (url_char((unsigned char)*pos))
			g_string_append_c(s, *pos++);
		url = g_string_free(s, FALSE);
		if (host_supported(url))
			return url;
		g_free(url);
		if (pos == start)
			++pos;
	}
	return NULL;
}

static bool is_short_link(const char *url)
{
	return strstr(url, "://b23.tv/") != NULL ||
	       strstr(url, "://v.douyin.com/") != NULL ||
	       strstr(url, "://v.kuaishou.com/") != NULL;
}

static gboolean deliver_progress(gpointer p)
{
	struct progress_event *ev = p;

	if (ev->fn)
		ev->fn(ev->fraction, ev->text, ev->data);
	g_free(ev->text);
	g_free(ev);
	return G_SOURCE_REMOVE;
}

static void post_progress(struct import_job *job, double frac, const char *text)
{
	struct progress_event *ev = g_new0(struct progress_event, 1);

	ev->fraction = frac;
	ev->text = g_strdup(text);
	ev->fn = job->progress;
	ev->data = job->data;
	g_idle_add(deliver_progress, ev);
}

static void resolve_short_link(struct import_job *job)
{
	const char *argv[] = {
		"curl", "-sL", "-o", "/dev/null", "-w", "%{url_effective}",
		"--max-time", "20", job->url, NULL,
	};
	char *out = NULL;
	char *err = NULL;

	if (!is_short_link(job->url))
		return;
	if (run_command(argv, &out, &err) && out && *out) {
		g_strstrip(out);
		if (host_supported(out)) {
			g_free(job->url);
			job->url = g_strdup(out);
		}
	}
	g_free(out);
	g_free(err);
}

static bool parse_percent(const char *s, double *out)
{
	char *end = NULL;
	double val;

	while (*s == ' ' || *s == '\t')
		++s;
	val = g_ascii_strtod(s, &end);
	if (!end || end == s || *end != '%')
		return false;
	*out = val;
	return true;
}

static void on_ytdlp_line(const char *line, void *data)
{
	struct import_job *job = data;
	const char *p = strstr(line, "[download]");
	double pct = 0.0;
	double frac;
	char *text;

	if (strstr(line, "[download] Destination:")) {
		++job->streams;
		return;
	}
	if (strstr(line, "[Merger]") || strstr(line, "[Fixup")) {
		post_progress(job, 0.84, "正在整理音轨");
		return;
	}
	if (p && parse_percent(p + 10, &pct)) {
		frac = 0.06 + 0.76 * (pct / 100.0);
		if (frac > 0.84)
			frac = 0.84;
		text = g_strdup_printf("下载音频 %.1f%%", pct);
		post_progress(job, frac, text);
		g_free(text);
	}
}

static bool has_ext_in(const char *name, const char *const *exts)
{
	const char *dot = strrchr(name, '.');
	size_t i;

	if (!dot)
		return false;
	for (i = 0; exts[i]; ++i) {
		if (g_ascii_strcasecmp(dot, exts[i]) == 0)
			return true;
	}
	return false;
}

static void attach_work_extras(const char *work_dir, const char *track_fname)
{
	static const char *const img_exts[] = {
		".jpg", ".jpeg", ".png", ".webp", NULL,
	};
	static const char *const sub_exts[] = { ".srt", ".vtt", NULL };
	GDir *d = g_dir_open(work_dir, 0, NULL);
	const char *name;
	bool got_img = false;
	bool got_sub = false;

	if (!d)
		return;
	while ((name = g_dir_read_name(d))) {
		char *full = g_build_filename(work_dir, name, NULL);

		if (!got_img && has_ext_in(name, img_exts))
			got_img = covers_set_auto(track_fname, full);
		if (!got_sub && has_ext_in(name, sub_exts))
			got_sub = lyrics_convert_srt_to_lrc(full, track_fname);
		g_free(full);
	}
	g_dir_close(d);
}

static void cleanup_dir_tree(const char *dir)
{
	GDir *d = g_dir_open(dir, 0, NULL);
	const char *name;

	if (!d)
		return;
	while ((name = g_dir_read_name(d))) {
		char *p = g_build_filename(dir, name, NULL);

		g_unlink(p);
		g_free(p);
	}
	g_dir_close(d);
	g_rmdir(dir);
}

static char *track_name_from_file(const char *path)
{
	char *base = g_path_get_basename(path);
	char *dot = strrchr(base, '.');
	char *tag;
	char *name;

	if (dot)
		*dot = '\0';
	tag = strrchr(base, '[');
	if (tag && tag > base && tag[-1] == ' ')
		tag[-1] = '\0';
	name = sanitize_filename(base);
	if (!*name) {
		g_free(name);
		name = g_strdup("未命名音频");
	}
	g_free(base);
	return name;
}

static char *unique_m4a_dst(const char *dir, const char *name)
{
	char *fname = g_strdup_printf("%s.m4a", name);
	char *path = g_build_filename(dir, fname, NULL);
	int n = 2;

	g_free(fname);
	while (g_file_test(path, G_FILE_TEST_EXISTS) && n < 10000) {
		g_free(path);
		fname = g_strdup_printf("%s (%d).m4a", name, n++);
		path = g_build_filename(dir, fname, NULL);
		g_free(fname);
	}
	return path;
}

static bool run_import(struct import_job *job)
{
	char *root_work = tmp_work_dir();
	char *job_dir = g_strdup_printf("%s/imp_%08x", root_work, g_random_int());
	char *tmpl = g_build_filename(job_dir, "%(title).60s [%(id)s].%(ext)s",
				      NULL);
	char *pathfile = g_build_filename(job_dir, "out.path", NULL);
	char *cookies = cookies_path();
	const char *argv[40];
	char *tail = NULL;
	char *content = NULL;
	char *media = NULL;
	char *name = NULL;
	char *adir = NULL;
	char *dst = NULL;
	char *enc_err = NULL;
	int n = 0;
	bool ok = false;

	g_mkdir_with_parents(job_dir, 0755);
	post_progress(job, 0.02, "解析链接");
	resolve_short_link(job);

	argv[n++] = "yt-dlp";
	argv[n++] = "--no-playlist";
	argv[n++] = "--newline";
	argv[n++] = "--no-colors";
	argv[n++] = "-f";
	argv[n++] = "ba[ext=m4a]/ba/bv*+ba/b";
	argv[n++] = "--write-thumbnail";
	argv[n++] = "--write-subs";
	argv[n++] = "--write-auto-subs";
	argv[n++] = "--sub-langs";
	argv[n++] = "zh-Hans,zh-CN,zh,ja,en";
	argv[n++] = "--sub-format";
	argv[n++] = "srt/vtt/best";
	argv[n++] = "--print-to-file";
	argv[n++] = "after_move:filepath";
	argv[n++] = pathfile;
	argv[n++] = "-o";
	argv[n++] = tmpl;
	if (cookies) {
		argv[n++] = "--cookies";
		argv[n++] = cookies;
	}
	argv[n++] = "--";
	argv[n++] = job->url;
	argv[n] = NULL;

	if (!run_streamed(argv, on_ytdlp_line, job, &tail) &&
	    !g_file_test(pathfile, G_FILE_TEST_IS_REGULAR)) {
		job->message = error_message("下载失败", tail);
		goto out;
	}
	if (!g_file_get_contents(pathfile, &content, NULL, NULL)) {
		job->message = g_strdup("下载完成，但未能获取媒体路径");
		goto out;
	}
	media = last_line(content);
	if (!g_file_test(media, G_FILE_TEST_IS_REGULAR)) {
		job->message = g_strdup("下载完成，但未找到媒体文件");
		goto out;
	}

	name = track_name_from_file(media);
	adir = audio_dir();
	dst = unique_m4a_dst(adir, name);
	post_progress(job, 0.88, "优化音频体积");
	if (!audio_opt_encode_m4a(media, dst, job->start_sec, job->end_sec,
				  &enc_err)) {
		job->message = error_message("音频转码失败", enc_err);
		g_unlink(dst);
		goto out;
	}
	audio_opt_mark_current(dst);
	{
		char *fname = g_path_get_basename(dst);

		attach_work_extras(job_dir, fname);
		g_free(fname);
	}
	job->audio_path = dst;
	dst = NULL;
	job->message = g_strdup_printf("已导入: %s", name);
	ok = true;
out:
	cleanup_dir_tree(job_dir);
	g_free(enc_err);
	g_free(dst);
	g_free(adir);
	g_free(name);
	g_free(media);
	g_free(content);
	g_free(tail);
	g_free(cookies);
	g_free(pathfile);
	g_free(tmpl);
	g_free(job_dir);
	g_free(root_work);
	return ok;
}

static gboolean deliver_result(gpointer p)
{
	struct import_job *job = p;

	if (job->done)
		job->done(job->ok, job->message ? job->message : "导入失败",
			  job->audio_path, job->data);
	g_free(job->url);
	g_free(job->audio_path);
	g_free(job->message);
	g_free(job);
	return G_SOURCE_REMOVE;
}

static gpointer import_worker(gpointer p)
{
	struct import_job *job = p;

	job->ok = run_import(job);
	if (job->ok)
		post_progress(job, 1.0, "导入完成");
	g_idle_add(deliver_result, job);
	return NULL;
}

void importer_start_ex(const char *url, double start_sec, double end_sec,
		       import_progress_fn progress, import_done_fn done,
		       void *data)
{
	struct import_job *job = g_new0(struct import_job, 1);
	GThread *thread;

	job->url = g_strdup(url);
	job->start_sec = start_sec;
	job->end_sec = end_sec;
	job->progress = progress;
	job->done = done;
	job->data = data;
	thread = g_thread_try_new("import", import_worker, job, NULL);
	if (!thread) {
		job->message = g_strdup("无法创建后台线程");
		g_idle_add(deliver_result, job);
		return;
	}
	g_thread_unref(thread);
}

void importer_start(const char *url, import_progress_fn progress,
		    import_done_fn done, void *data)
{
	importer_start_ex(url, -1.0, -1.0, progress, done, data);
}

void importer_cancel(void)
{
	run_cancel_active();
}

struct ytdl_ctx {
	ytdl_update_done_fn	done;
	void			*data;
	bool			ok;
	char			*message;
};

static gboolean deliver_ytdl(gpointer p)
{
	struct ytdl_ctx *c = p;

	if (c->done)
		c->done(c->ok, c->message, c->data);
	g_free(c->message);
	g_free(c);
	return G_SOURCE_REMOVE;
}

static gpointer ytdl_worker(gpointer p)
{
	struct ytdl_ctx *c = p;
	const char *argv[] = { "yt-dlp", "-U", NULL };
	char *out = NULL;
	char *err = NULL;

	c->ok = run_command(argv, &out, &err);
	if (c->ok) {
		char *line = last_line(out ? out : "");

		c->message = *line ? g_strdup_printf("yt-dlp: %s", line)
				   : g_strdup("yt-dlp 更新完成");
		g_free(line);
	} else {
		c->message = error_message("更新 yt-dlp 失败",
					   (err && *err) ? err : out);
	}
	g_free(out);
	g_free(err);
	g_idle_add(deliver_ytdl, c);
	return NULL;
}

bool importer_update_ytdl(ytdl_update_done_fn done, void *data)
{
	struct ytdl_ctx *c = g_new0(struct ytdl_ctx, 1);
	GThread *th;

	c->done = done;
	c->data = data;
	th = g_thread_try_new("ytdl-upd", ytdl_worker, c, NULL);
	if (!th) {
		g_free(c);
		return false;
	}
	g_thread_unref(th);
	return true;
}
