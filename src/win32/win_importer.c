/* SPDX-License-Identifier: GPL-3.0-only */
#include <objbase.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_audio_opt.h"
#include "win_common.h"
#include "win_covers.h"
#include "win_importer.h"
#include "win_lyrics.h"
#include "win_messages.h"

static const wchar_t *const supported_hosts[] = {
	L"bilibili.com", L"b23.tv", L"douyin.com", L"iesdouyin.com",
	L"kuaishou.com", L"chenzhongtv.com", NULL,
};

struct import_job {
	HWND	hwnd;
	wchar_t	*url;
	double	start_sec;
	double	end_sec;
	wchar_t	audio_path[WIN_PATH_CAP];
	wchar_t	message[512];
	int	streams;	/* yt-dlp 已开始的流数（视频、音频各一） */
};

static bool is_url_wchar(wchar_t c)
{
	if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
	    (c >= L'0' && c <= L'9'))
		return true;
	return c != L'\0' && wcschr(L"-._~:/?#&=%+@!*;,'", c) != NULL;
}

static bool host_matches(const wchar_t *host, size_t len,
			 const wchar_t *domain)
{
	size_t dlen = wcslen(domain);

	if (len < dlen || _wcsnicmp(host + len - dlen, domain, dlen) != 0)
		return false;
	return len == dlen || host[len - dlen - 1] == L'.';
}

static bool host_supported(const wchar_t *url)
{
	const wchar_t *host = wcsstr(url, L"://");
	size_t len = 0;
	size_t i;

	if (!host)
		return false;
	host += 3;
	while (host[len] && !wcschr(L"/?#:", host[len]))
		++len;
	for (i = 0; supported_hosts[i]; ++i) {
		if (host_matches(host, len, supported_hosts[i]))
			return true;
	}
	return false;
}

wchar_t *win_importer_extract_url(const wchar_t *text)
{
	const wchar_t *pos;

	if (!text)
		return NULL;
	pos = text;
	while (*pos) {
		const wchar_t *p_https = wcsstr(pos, L"https://");
		const wchar_t *p_http = wcsstr(pos, L"http://");
		const wchar_t *p;
		size_t len = 0;
		wchar_t *url;

		if (p_https && p_http)
			p = p_https < p_http ? p_https : p_http;
		else if (p_https)
			p = p_https;
		else if (p_http)
			p = p_http;
		else
			return NULL;
		while (is_url_wchar(p[len]))
			++len;
		url = malloc((len + 1) * sizeof(*url));
		if (!url)
			return NULL;
		wmemcpy(url, p, len);
		url[len] = L'\0';
		if (host_supported(url))
			return url;
		free(url);
		pos = p + (len > 0 ? len : 1);
	}
	return NULL;
}

static bool is_short_link(const wchar_t *url)
{
	return wcsstr(url, L"://b23.tv/") != NULL ||
	       wcsstr(url, L"://v.douyin.com/") != NULL ||
	       wcsstr(url, L"://v.kuaishou.com/") != NULL;
}

static void post_progress(struct import_job *job, double frac,
			  const wchar_t *text)
{
	struct win_import_prog *ev = calloc(1, sizeof(*ev));

	if (!ev || !job->hwnd) {
		free(ev);
		return;
	}
	ev->fraction = frac;
	_snwprintf(ev->text, 128, L"%ls", text);
	if (!PostMessageW(job->hwnd, WM_APP_IMPORT_PROGRESS, 0, (LPARAM)ev))
		free(ev);
}

static void set_job_error(struct import_job *job, const wchar_t *prefix,
			  const char *err)
{
	wchar_t *msg = win_error_msg(prefix, err);

	if (msg) {
		_snwprintf(job->message, 512, L"%ls", msg);
		free(msg);
	} else {
		_snwprintf(job->message, 512, L"%ls", prefix);
	}
}

static void resolve_short_link(struct import_job *job)
{
	const wchar_t *argv[] = {
		L"curl", L"-sL", L"--proto", L"=http,https",
		L"--proto-redir", L"=http,https", L"-o", L"NUL",
		L"-w", L"%{url_effective}", L"--max-time", L"20",
		L"--", job->url, NULL,
	};
	char *out = NULL;
	char *line = NULL;
	wchar_t *wurl = NULL;

	if (!is_short_link(job->url))
		return;
	if (win_run_command_cancelable(argv, &out) && out && *out) {
		line = win_last_line_utf8(out);
		wurl = line && *line ? win_utf8_to_wide(line) : NULL;
		if (wurl &&
		    (_wcsnicmp(wurl, L"https://", 8) == 0 ||
		     _wcsnicmp(wurl, L"http://", 7) == 0) &&
		    host_supported(wurl)) {
			free(job->url);
			job->url = wurl;
			wurl = NULL;
		}
	}
	free(wurl);
	free(line);
	free(out);
}

static bool parse_percent(const char *s, double *out)
{
	char *end = NULL;
	double val;

	while (*s == ' ' || *s == '\t')
		++s;
	val = strtod(s, &end);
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
	int idx;
	wchar_t text[128];

	if (strstr(line, "[download] Destination:")) {
		++job->streams;
		return;
	}
	if (strstr(line, "[Merger]")) {
		post_progress(job, 0.86, L"正在合并音视频");
		return;
	}
	if (p && parse_percent(p + 10, &pct)) {
		idx = job->streams > 0 ? job->streams : 1;
		/* 两条流各占一半进度，下载阶段落在 5% ~ 85% */
		frac = 0.05 + 0.75 * ((idx - 1 + pct / 100.0) / 2.0);
		if (frac > 0.85)
			frac = 0.85;
		_snwprintf(text, 128, L"下载视频 %.1f%%", pct);
		post_progress(job, frac, text);
	}
}

static char *read_file_utf8(const wchar_t *path)
{
	FILE *fp = _wfopen(path, L"rb");
	long sz;
	char *buf;

	if (!fp)
		return NULL;
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return NULL;
	}
	sz = ftell(fp);
	if (sz <= 0 || sz > 1024 * 1024) {
		fclose(fp);
		return NULL;
	}
	rewind(fp);
	buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(fp);
		return NULL;
	}
	if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
		free(buf);
		fclose(fp);
		return NULL;
	}
	buf[sz] = '\0';
	fclose(fp);
	return buf;
}

static bool download_video(struct import_job *job, wchar_t *video, size_t cap)
{
	wchar_t vdir[WIN_PATH_CAP];
	wchar_t wdir[WIN_PATH_CAP];
	wchar_t tmpl[WIN_PATH_CAP];
	wchar_t pathfile[WIN_PATH_CAP];
	wchar_t cookies[WIN_PATH_CAP];
	const wchar_t *argv[32];
	char *tail = NULL;
	char *content = NULL;
	char *vutf8 = NULL;
	wchar_t *vw = NULL;
	bool has_cookies;
	bool ok = false;
	int n = 0;

	if (!win_tmp_video_dir(vdir, WIN_PATH_CAP) ||
	    !win_tmp_work_dir(wdir, WIN_PATH_CAP)) {
		_snwprintf(job->message, 512, L"无法创建临时目录");
		return false;
	}
	/* 仅在模板内截断标题，避免 --trim-filenames 误截断 pathfile */
	_snwprintf(tmpl, WIN_PATH_CAP, L"%ls\\%%(title).60s [%%(id)s].%%(ext)s",
		   vdir);
	_snwprintf(pathfile, WIN_PATH_CAP, L"%ls\\%08lx_%08lx.path", wdir,
		   (unsigned long)GetCurrentProcessId(),
		   (unsigned long)GetTickCount());
	DeleteFileW(pathfile);
	has_cookies = win_cookies_path(cookies, WIN_PATH_CAP);

	argv[n++] = L"yt-dlp";
	argv[n++] = L"--no-playlist";
	argv[n++] = L"--newline";
	argv[n++] = L"--no-colors";
	argv[n++] = L"--write-thumbnail";
	argv[n++] = L"--convert-thumbnails";
	argv[n++] = L"jpg";
	argv[n++] = L"--write-subs";
	argv[n++] = L"--sub-langs";
	argv[n++] = L"zh-Hans,zh-CN,zh,ja,en";
	argv[n++] = L"--convert-subs";
	argv[n++] = L"srt";
	argv[n++] = L"-f";
	argv[n++] = L"ba/bv*+ba/b";
	argv[n++] = L"--print-to-file";
	argv[n++] = L"after_move:filepath";
	argv[n++] = pathfile;
	argv[n++] = L"-o";
	argv[n++] = tmpl;
	if (has_cookies) {
		argv[n++] = L"--cookies";
		argv[n++] = cookies;
	}
	argv[n++] = L"--";
	argv[n++] = job->url;
	argv[n] = NULL;

	if (!win_run_streamed(argv, on_ytdlp_line, job, &tail)) {
		if (win_run_is_cancelled())
			_snwprintf(job->message, 512, L"已取消导入");
		else
			set_job_error(job, L"下载失败", tail);
		/* 跳到 out：yt-dlp 退出码非零 */
		goto out;
	}
	content = read_file_utf8(pathfile);
	if (!content) {
		_snwprintf(job->message, 512, L"下载完成，但未能获取视频路径");
		/* 跳到 out：路径记录文件缺失 */
		goto out;
	}
	vutf8 = win_last_line_utf8(content);
	vw = vutf8 ? win_utf8_to_wide(vutf8) : NULL;
	if (!vw || !win_is_regular_file(vw)) {
		_snwprintf(job->message, 512, L"下载完成，但未找到视频文件");
		/* 跳到 out：下载产物文件不存在 */
		goto out;
	}
	_snwprintf(video, cap, L"%ls", vw);
	ok = true;
out:
	/* 清理临时路径记录文件与缓冲 */
	DeleteFileW(pathfile);
	free(vw);
	free(vutf8);
	free(content);
	free(tail);
	return ok;
}

static void extract_track_name(const wchar_t *video, wchar_t *out, size_t cap)
{
	const wchar_t *slash1 = wcsrchr(video, L'\\');
	const wchar_t *slash2 = wcsrchr(video, L'/');
	const wchar_t *base = video;
	wchar_t raw[WIN_PATH_CAP];
	wchar_t *dot;
	wchar_t *tag;

	if (slash1 && slash1 + 1 > base)
		base = slash1 + 1;
	if (slash2 && slash2 + 1 > base)
		base = slash2 + 1;
	_snwprintf(raw, WIN_PATH_CAP, L"%ls", base);
	dot = wcsrchr(raw, L'.');
	if (dot)
		*dot = L'\0';
	/* 去掉 yt-dlp 追加的 " [BVxxxx]" 后缀 */
	tag = wcsrchr(raw, L'[');
	if (tag && tag > raw && tag[-1] == L' ')
		tag[-1] = L'\0';
	win_sanitize_filename(raw, out, cap);
	if (!out[0])
		_snwprintf(out, cap, L"未命名音频");
}

static void harvest_sidecars_and_cleanup(const wchar_t *video_path,
					 const wchar_t *audio_path)
{
	wchar_t base[WIN_PATH_CAP];
	wchar_t dir[WIN_PATH_CAP];
	wchar_t pat[WIN_PATH_CAP];
	wchar_t stem[WIN_PATH_CAP];
	const wchar_t *audio_fname = audio_path;
	const wchar_t *slash1;
	const wchar_t *slash2;
	wchar_t *dot;
	WIN32_FIND_DATAW fd;
	HANDLE h;
	bool got_cover = false;
	bool got_lyrics = false;
	size_t slen;

	if (!video_path || !*video_path || !audio_path || !*audio_path)
		return;
	slash1 = wcsrchr(audio_path, L'\\');
	slash2 = wcsrchr(audio_path, L'/');
	if (slash1 && slash1 + 1 > audio_fname)
		audio_fname = slash1 + 1;
	if (slash2 && slash2 + 1 > audio_fname)
		audio_fname = slash2 + 1;

	_snwprintf(base, WIN_PATH_CAP, L"%ls", video_path);
	base[WIN_PATH_CAP - 1] = L'\0';
	slash1 = wcsrchr(base, L'\\');
	if (!slash1)
		return;
	_snwprintf(dir, WIN_PATH_CAP, L"%.*ls", (int)(slash1 - base), base);
	dir[WIN_PATH_CAP - 1] = L'\0';
	_snwprintf(stem, WIN_PATH_CAP, L"%ls", slash1 + 1);
	stem[WIN_PATH_CAP - 1] = L'\0';
	dot = wcsrchr(stem, L'.');
	if (dot)
		*dot = L'\0';
	slen = wcslen(stem);
	if (slen == 0)
		return;

	_snwprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
	pat[WIN_PATH_CAP - 1] = L'\0';
	h = FindFirstFileW(pat, &fd);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		wchar_t full[WIN_PATH_CAP];
		const wchar_t *ext;

		if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
			continue;
		if (_wcsnicmp(fd.cFileName, stem, slen) != 0 ||
		    fd.cFileName[slen] != L'.')
			continue;
		_snwprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir, fd.cFileName);
		full[WIN_PATH_CAP - 1] = L'\0';
		if (_wcsicmp(full, video_path) == 0)
			continue;

		ext = wcsrchr(fd.cFileName, L'.');
		if (ext) {
			if (!got_cover &&
			    (_wcsicmp(ext, L".jpg") == 0 ||
			     _wcsicmp(ext, L".jpeg") == 0 ||
			     _wcsicmp(ext, L".png") == 0 ||
			     _wcsicmp(ext, L".webp") == 0)) {
				got_cover = win_covers_set_auto(audio_fname,
								full);
			} else if (!got_lyrics &&
				   (_wcsicmp(ext, L".srt") == 0 ||
				    _wcsicmp(ext, L".vtt") == 0)) {
				/* 仅当未做起止裁剪时自动转存字幕，避免时间轴错位 */
				got_lyrics = win_lyrics_convert_srt_to_lrc(
					full, audio_fname);
			}
		}
		DeleteFileW(full);
	} while (FindNextFileW(h, &fd));
	FindClose(h);
}

static bool convert_audio(struct import_job *job, const wchar_t *video,
			  const wchar_t *audio)
{
	char *out = NULL;
	bool ok = win_audio_opt_encode_m4a_range_cancelable(
		video, audio, job->start_sec, job->end_sec, &out);

	if (!ok) {
		if (win_run_is_cancelled())
			_snwprintf(job->message, 512, L"已取消导入");
		else
			set_job_error(job, L"转换失败", out);
	}
	free(out);
	return ok;
}

static bool run_import(struct import_job *job)
{
	wchar_t video[WIN_PATH_CAP] = { 0 };
	wchar_t name[WIN_PATH_CAP] = { 0 };
	wchar_t dir[WIN_PATH_CAP] = { 0 };

	post_progress(job, 0.02, L"解析链接");
	if (win_run_is_cancelled()) {
		_snwprintf(job->message, 512, L"已取消导入");
		return false;
	}
	resolve_short_link(job);
	if (win_run_is_cancelled()) {
		_snwprintf(job->message, 512, L"已取消导入");
		return false;
	}

	if (!download_video(job, video, WIN_PATH_CAP))
		return false;
	if (win_run_is_cancelled()) {
		DeleteFileW(video);
		_snwprintf(job->message, 512, L"已取消导入");
		return false;
	}

	extract_track_name(video, name, WIN_PATH_CAP);
	if (!win_audio_dir(dir, WIN_PATH_CAP)) {
		DeleteFileW(video);
		_snwprintf(job->message, 512, L"无法创建音频目录");
		return false;
	}
	win_unique_audio_path(dir, name, L"m4a", job->audio_path,
			      WIN_PATH_CAP);

	post_progress(job, 0.90, L"优化并转换音频");
	if (!convert_audio(job, video, job->audio_path)) {
		DeleteFileW(video);
		job->audio_path[0] = L'\0';
		return false;
	}
	if (win_run_is_cancelled()) {
		DeleteFileW(job->audio_path);
		DeleteFileW(video);
		job->audio_path[0] = L'\0';
		_snwprintf(job->message, 512, L"已取消导入");
		return false;
	}
	/* 回收视频封面与可选字幕（纯音乐自动静默跳过），并清理临时文件 */
	if (job->start_sec <= 0.0) {
		harvest_sidecars_and_cleanup(video, job->audio_path);
	} else {
		/* 裁剪了开头时仅保留封面、跳过可能错位的原始字幕 */
		wchar_t dir_tmp[WIN_PATH_CAP];
		wchar_t base_tmp[WIN_PATH_CAP];
		wchar_t *dot_tmp;
		const wchar_t *s1 = wcsrchr(video, L'\\');

		if (s1) {
			wchar_t jpg[WIN_PATH_CAP];
			const wchar_t *af = wcsrchr(job->audio_path, L'\\');

			_snwprintf(dir_tmp, WIN_PATH_CAP, L"%.*ls",
				   (int)(s1 - video), video);
			_snwprintf(base_tmp, WIN_PATH_CAP, L"%ls", s1 + 1);
			dot_tmp = wcsrchr(base_tmp, L'.');
			if (dot_tmp)
				*dot_tmp = L'\0';
			_snwprintf(jpg, WIN_PATH_CAP, L"%ls\\%ls.jpg",
				   dir_tmp, base_tmp);
			if (win_is_regular_file(jpg) && af) {
				win_covers_set_auto(af + 1, jpg);
				DeleteFileW(jpg);
			}
		}
	}
	DeleteFileW(video);
	win_audio_opt_mark_current(job->audio_path);
	_snwprintf(job->message, 512, L"已导入: %ls", name);
	return true;
}

static DWORD WINAPI import_worker(LPVOID p)
{
	struct import_job *job = p;
	struct win_import_res *res = calloc(1, sizeof(*res));
	HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	bool ok = run_import(job);

	if (SUCCEEDED(hr))
		CoUninitialize();
	if (ok)
		post_progress(job, 1.0, L"导入完成");
	if (res && job->hwnd) {
		res->ok = ok;
		_snwprintf(res->message, 512, L"%ls",
			   job->message[0] ? job->message : L"导入失败");
		_snwprintf(res->audio_path, WIN_PATH_CAP, L"%ls",
			   job->audio_path);
		if (!PostMessageW(job->hwnd, WM_APP_IMPORT_DONE, 0,
				  (LPARAM)res))
			free(res);
	} else {
		free(res);
	}
	free(job->url);
	free(job);
	return 0;
}

bool win_importer_start_ex(HWND hwnd, const wchar_t *url, double start_sec,
			   double end_sec)
{
	struct import_job *job;
	size_t len;
	HANDLE th;

	if (!hwnd || !url || !*url)
		return false;
	win_run_cancel_reset();
	job = calloc(1, sizeof(*job));
	if (!job)
		return false;
	len = wcslen(url);
	job->url = malloc((len + 1) * sizeof(*job->url));
	if (!job->url) {
		free(job);
		return false;
	}
	wmemcpy(job->url, url, len + 1);
	job->hwnd = hwnd;
	job->start_sec = start_sec;
	job->end_sec = end_sec;
	th = CreateThread(NULL, 0, import_worker, job, 0, NULL);
	if (!th) {
		free(job->url);
		free(job);
		return false;
	}
	CloseHandle(th);
	return true;
}

bool win_importer_start(HWND hwnd, const wchar_t *url)
{
	return win_importer_start_ex(hwnd, url, -1.0, -1.0);
}

void win_importer_cancel(void)
{
	win_run_cancel();
}

static DWORD WINAPI ytdl_update_worker(LPVOID arg)
{
	HWND hwnd = (HWND)arg;
	const wchar_t *argv[] = { L"yt-dlp", L"-U", NULL };
	char *out = NULL;
	bool ok = win_run_command(argv, &out);
	wchar_t *msg;

	if (ok) {
		if (out && strstr(out, "up to date"))
			msg = _wcsdup(L"yt-dlp 已经是最新版本");
		else
			msg = _wcsdup(L"yt-dlp 已更新至最新版本");
	} else {
		msg = win_error_msg(L"yt-dlp 更新失败", out);
	}
	free(out);
	if (!msg)
		msg = _wcsdup(ok ? L"yt-dlp 更新完成" : L"yt-dlp 更新失败");
	if (!hwnd || !PostMessageW(hwnd, WM_APP_YTDL_UPDATE_DONE,
				   (WPARAM)(ok ? 1 : 0), (LPARAM)msg))
		free(msg);
	return 0;
}

bool win_importer_update_ytdl(HWND hwnd)
{
	HANDLE th;

	if (!hwnd)
		return false;
	th = CreateThread(NULL, 0, ytdl_update_worker, (LPVOID)hwnd, 0, NULL);
	if (!th)
		return false;
	CloseHandle(th);
	return true;
}
