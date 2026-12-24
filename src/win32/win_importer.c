/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Windows 端视频链接导入引擎：
 * - B 站视频优先走原生 HTTP API 直连快路径（view + playurl + 纯 DASH AAC 音轨直下
 *   + ffmpeg -c:a copy 毫秒级封装，跳过 yt-dlp 冷启动与无谓重编码）；
 * - 抖音、快手或受限/番剧链接无缝回退至提速配置后的 yt-dlp；
 * - 支持任意阶段即时取消，取消时曲库保持干净、临时残留留于 tmp 缓存目录供“清理缓存”清理。
 */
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

#define BILI_UA_W	L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) " \
			L"AppleWebKit/537.36 (KHTML, like Gecko) " \
			L"Chrome/131.0.0.0 Safari/537.36"
#define BILI_REF_W	L"https://www.bilibili.com/"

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
	int	streams;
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

/*
 * 严格解析 http(s) URL 权威段：拒绝控制字符、反斜杠与 userinfo(@)，
 * 彻底封堵 https://bilibili.com:x@127.0.0.1/ 类 SSRF 与 Cookie 泄露绕过。
 */
static bool extract_url_host(const wchar_t *url, const wchar_t **out_host,
			     size_t *out_len)
{
	const wchar_t *auth;
	const wchar_t *p;
	size_t auth_len = 0;
	size_t host_len = 0;
	size_t total = 0;

	if (!url || !*url)
		return false;
	for (p = url; *p; ++p) {
		if (*p <= 0x20 || *p == L'\\')
			return false;
		if (++total > 2048)
			return false;
	}
	if (_wcsnicmp(url, L"https://", 8) == 0)
		auth = url + 8;
	else if (_wcsnicmp(url, L"http://", 7) == 0)
		auth = url + 7;
	else
		return false;

	while (auth[auth_len] && !wcschr(L"/?#", auth[auth_len])) {
		if (auth[auth_len] == L'@')
			return false;
		++auth_len;
	}
	if (auth_len == 0)
		return false;
	while (host_len < auth_len && auth[host_len] != L':')
		++host_len;
	if (host_len == 0)
		return false;
	if (host_len < auth_len) {
		size_t k;

		for (k = host_len + 1; k < auth_len; ++k) {
			if (auth[k] < L'0' || auth[k] > L'9')
				return false;
		}
	}
	*out_host = auth;
	*out_len = host_len;
	return true;
}

static bool host_supported(const wchar_t *url)
{
	const wchar_t *host = NULL;
	size_t len = 0;
	size_t i;

	if (!extract_url_host(url, &host, &len))
		return false;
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
	const wchar_t *host = NULL;
	size_t len = 0;

	if (!extract_url_host(url, &host, &len))
		return false;
	return (len == 6 && _wcsnicmp(host, L"b23.tv", 6) == 0) ||
	       (len == 12 && _wcsnicmp(host, L"v.douyin.com", 12) == 0) ||
	       (len == 14 && _wcsnicmp(host, L"v.kuaishou.com", 14) == 0);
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
		L"--proto-redir", L"=http,https", L"--max-redirs", L"5",
		L"-o", L"NUL", L"-w", L"%{url_effective}", L"--max-time", L"12",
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

/* ---------- 轻量 JSON 提取与 B 站原生直连快路径 ---------- */

static int hex_val(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static size_t append_utf8_cp(char *dst, size_t pos, size_t cap, unsigned int cp)
{
	if (cp < 0x80 && pos + 1 < cap) {
		dst[pos++] = (char)cp;
	} else if (cp < 0x800 && pos + 2 < cap) {
		dst[pos++] = (char)(0xC0 | (cp >> 6));
		dst[pos++] = (char)(0x80 | (cp & 0x3F));
	} else if (cp < 0x10000 && pos + 3 < cap) {
		dst[pos++] = (char)(0xE0 | (cp >> 12));
		dst[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
		dst[pos++] = (char)(0x80 | (cp & 0x3F));
	}
	return pos;
}

static const char *decode_json_str(const char *q, char *out, size_t cap)
{
	const char *p = q;
	size_t n = 0;

	if (!p || *p != '"' || !out || cap == 0)
		return NULL;
	++p;
	while (*p && *p != '"') {
		if (*p != '\\') {
			if (n + 1 < cap)
				out[n++] = *p;
			++p;
			continue;
		}
		++p;
		if (!*p)
			return NULL;
		if (*p == '"' || *p == '\\' || *p == '/') {
			if (n + 1 < cap)
				out[n++] = *p;
			++p;
		} else if (*p == 'n' || *p == 'r' || *p == 't') {
			if (n + 1 < cap)
				out[n++] = ' ';
			++p;
		} else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
			int a = hex_val(p[1]);
			int b = hex_val(p[2]);
			int c = hex_val(p[3]);
			int d = hex_val(p[4]);

			if (a >= 0 && b >= 0 && c >= 0 && d >= 0) {
				unsigned int cp = (unsigned int)((a << 12) |
								 (b << 8) |
								 (c << 4) | d);

				if (cp < 0xD800 || cp > 0xDFFF)
					n = append_utf8_cp(out, n, cap, cp);
			}
			p += 5;
		} else {
			++p;
		}
	}
	out[n] = '\0';
	return *p == '"' ? p + 1 : NULL;
}

static bool json_find_str(const char *s, const char *end, const char *key,
			  char *out, size_t cap)
{
	char needle[64];
	size_t nlen;
	const char *p = s;

	snprintf(needle, sizeof(needle), "\"%s\"", key);
	nlen = strlen(needle);
	while (p && p < end) {
		const char *hit = strstr(p, needle);

		if (!hit || hit >= end)
			return false;
		p = hit + nlen;
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
				   *p == '\n'))
			++p;
		if (p >= end || *p != ':')
			continue;
		++p;
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
				   *p == '\n'))
			++p;
		if (p < end && *p == '"')
			return decode_json_str(p, out, cap) != NULL;
	}
	return false;
}

static bool json_find_i64(const char *s, const char *end, const char *key,
			  int64_t *out)
{
	char needle[64];
	size_t nlen;
	const char *p = s;

	snprintf(needle, sizeof(needle), "\"%s\"", key);
	nlen = strlen(needle);
	while (p && p < end) {
		const char *hit = strstr(p, needle);
		char *ep = NULL;
		long long val;

		if (!hit || hit >= end)
			return false;
		p = hit + nlen;
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
				   *p == '\n'))
			++p;
		if (p >= end || *p != ':')
			continue;
		++p;
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
				   *p == '\n'))
			++p;
		if (p < end && (*p == '-' || (*p >= '0' && *p <= '9'))) {
			val = strtoll(p, &ep, 10);
			if (ep && ep > p) {
				*out = (int64_t)val;
				return true;
			}
		}
	}
	return false;
}

static const char *find_matching_bracket(const char *open_pos, char open_ch,
					 char close_ch)
{
	const char *p = open_pos;
	int depth = 0;
	bool in_str = false;

	while (p && *p) {
		if (in_str) {
			if (*p == '\\' && p[1]) {
				p += 2;
				continue;
			}
			if (*p == '"')
				in_str = false;
		} else {
			if (*p == '"')
				in_str = true;
			else if (*p == open_ch)
				++depth;
			else if (*p == close_ch && --depth == 0)
				return p;
		}
		++p;
	}
	return NULL;
}

static bool extract_bvid_and_page(const wchar_t *url, wchar_t bvid[16],
				  int *page_out)
{
	const wchar_t *host = NULL;
	size_t hlen = 0;
	const wchar_t *v;
	const wchar_t *pq;
	int i;

	if (!extract_url_host(url, &host, &hlen) ||
	    !host_matches(host, hlen, L"bilibili.com"))
		return false;
	v = wcsstr(url, L"/video/BV");
	if (!v)
		return false;
	v += 7;
	for (i = 0; i < 12; ++i) {
		wchar_t c = v[i];

		if (!((c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') ||
		      (c >= L'a' && c <= L'z')))
			return false;
		bvid[i] = c;
	}
	bvid[12] = L'\0';
	*page_out = 1;
	pq = wcsstr(v, L"?p=");
	if (!pq)
		pq = wcsstr(v, L"&p=");
	if (pq) {
		int p = _wtoi(pq + 3);

		if (p > 1)
			*page_out = p;
	}
	return true;
}

static bool safe_https_url(const char *raw, wchar_t *out, size_t cap)
{
	char tmp[2048];
	wchar_t *w;
	const wchar_t *host = NULL;
	size_t hlen = 0;

	if (!raw || !*raw)
		return false;
	if (_strnicmp(raw, "http://", 7) == 0)
		snprintf(tmp, sizeof(tmp), "https://%s", raw + 7);
	else if (_strnicmp(raw, "https://", 8) == 0)
		snprintf(tmp, sizeof(tmp), "%s", raw);
	else
		return false;
	w = win_utf8_to_wide(tmp);
	if (!w)
		return false;
	if (!extract_url_host(w, &host, &hlen)) {
		free(w);
		return false;
	}
	_snwprintf(out, cap, L"%ls", w);
	out[cap - 1] = L'\0';
	free(w);
	return true;
}

static bool curl_fetch_json(const wchar_t *url, const wchar_t *cookies,
			    char **out_json)
{
	const wchar_t *argv[28];
	int n = 0;

	argv[n++] = L"curl";
	argv[n++] = L"-sS";
	argv[n++] = L"--compressed";
	argv[n++] = L"--proto";
	argv[n++] = L"=https";
	argv[n++] = L"--proto-redir";
	argv[n++] = L"=https";
	argv[n++] = L"--max-redirs";
	argv[n++] = L"3";
	argv[n++] = L"--connect-timeout";
	argv[n++] = L"8";
	argv[n++] = L"--max-time";
	argv[n++] = L"12";
	argv[n++] = L"-A";
	argv[n++] = BILI_UA_W;
	argv[n++] = L"-e";
	argv[n++] = BILI_REF_W;
	if (cookies && *cookies) {
		argv[n++] = L"-b";
		argv[n++] = cookies;
	}
	argv[n++] = L"--";
	argv[n++] = url;
	argv[n] = NULL;
	return win_run_command_cancelable(argv, out_json) && *out_json &&
	       **out_json;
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

static void on_curl_prog_line(const char *line, void *data)
{
	struct import_job *job = data;
	const char *pct_pos = strchr(line, '%');
	const char *num;
	double pct = 0.0;
	double frac;
	wchar_t text[128];

	if (!pct_pos || pct_pos == line)
		return;
	num = pct_pos;
	while (num > line &&
	       ((num[-1] >= '0' && num[-1] <= '9') || num[-1] == '.'))
		--num;
	if (!parse_percent(num, &pct))
		return;
	if (pct < 0.0)
		pct = 0.0;
	if (pct > 100.0)
		pct = 100.0;
	frac = 0.14 + 0.72 * (pct / 100.0);
	_snwprintf(text, 128, L"下载音频 %.1f%%", pct);
	post_progress(job, frac, text);
}

static bool pick_bili_audio_url(const char *play_json, int target_kbps,
				wchar_t *out_url, size_t cap)
{
	const char *dash = strstr(play_json, "\"dash\"");
	const char *akey = dash ? strstr(dash, "\"audio\"") : NULL;
	const char *arr = akey ? strchr(akey, '[') : NULL;
	const char *arr_end = arr ? find_matching_bracket(arr, '[', ']') : NULL;
	const char *p;
	int64_t budget = (int64_t)target_kbps * 1000LL + 56000LL;
	int64_t best_in_bw = -1;
	int64_t best_any_bw = -1;
	char best_in[2048] = { 0 };
	char best_any[2048] = { 0 };

	if (!arr_end)
		return false;
	p = arr + 1;
	while (p < arr_end) {
		const char *obj = strchr(p, '{');
		const char *oend;
		int64_t bw = 0;
		char url_u8[2048] = { 0 };

		if (!obj || obj >= arr_end)
			break;
		oend = find_matching_bracket(obj, '{', '}');
		if (!oend || oend > arr_end)
			break;
		json_find_i64(obj, oend, "bandwidth", &bw);
		if (!json_find_str(obj, oend, "baseUrl", url_u8,
				   sizeof(url_u8)))
			json_find_str(obj, oend, "base_url", url_u8,
				      sizeof(url_u8));
		if (url_u8[0]) {
			if (bw > 0 && bw <= budget && bw > best_in_bw) {
				best_in_bw = bw;
				snprintf(best_in, sizeof(best_in), "%s",
					 url_u8);
			}
			if (best_any_bw < 0 || (bw > 0 && bw < best_any_bw)) {
				best_any_bw = bw > 0 ? bw : 1;
				snprintf(best_any, sizeof(best_any), "%s",
					 url_u8);
			}
		}
		p = oend + 1;
	}
	if (best_in[0])
		return safe_https_url(best_in, out_url, cap);
	if (best_any[0])
		return safe_https_url(best_any, out_url, cap);
	return false;
}

static bool try_bilibili_fast_import(struct import_job *job,
				     wchar_t *out_media, size_t mcap,
				     wchar_t *out_name, size_t ncap,
				     wchar_t *out_cover, size_t ccap)
{
	wchar_t bvid[16] = { 0 };
	wchar_t cookies[WIN_PATH_CAP] = { 0 };
	wchar_t api_url[512];
	wchar_t audio_url[2048] = { 0 };
	wchar_t pic_url[2048] = { 0 };
	wchar_t vdir[WIN_PATH_CAP];
	char *view_json = NULL;
	char *play_json = NULL;
	char *tail = NULL;
	char title_u8[512] = { 0 };
	char pic_u8[2048] = { 0 };
	wchar_t *wtitle = NULL;
	int page = 1;
	int64_t code = -1;
	int64_t cid = 0;
	bool has_cookies;
	bool ok = false;

	if (!extract_bvid_and_page(job->url, bvid, &page))
		return false;
	if (!win_tmp_video_dir(vdir, WIN_PATH_CAP))
		return false;
	has_cookies = win_cookies_path(cookies, WIN_PATH_CAP);

	post_progress(job, 0.06, L"极速解析 B 站音轨");
	_snwprintf(api_url, 512,
		   L"https://api.bilibili.com/x/web-interface/view?bvid=%ls",
		   bvid);
	if (!curl_fetch_json(api_url, has_cookies ? cookies : NULL, &view_json))
		goto out;
	if (win_run_is_cancelled())
		goto out;
	{
		const char *vend = view_json + strlen(view_json);

		if (!json_find_i64(view_json, vend, "code", &code) || code != 0)
			goto out;
		if (!json_find_str(view_json, vend, "title", title_u8,
				   sizeof(title_u8)) || !title_u8[0])
			goto out;
		json_find_str(view_json, vend, "pic", pic_u8, sizeof(pic_u8));
		if (page > 1) {
			const char *pages = strstr(view_json, "\"pages\"");
			const char *arr = pages ? strchr(pages, '[') : NULL;
			const char *aend = arr
					   ? find_matching_bracket(arr, '[', ']')
					   : NULL;
			const char *p = arr ? arr + 1 : NULL;

			while (p && aend && p < aend) {
				const char *obj = strchr(p, '{');
				const char *oend;
				int64_t pnum = 0;

				if (!obj || obj >= aend)
					break;
				oend = find_matching_bracket(obj, '{', '}');
				if (!oend || oend > aend)
					break;
				if (json_find_i64(obj, oend, "page", &pnum) &&
				    pnum == (int64_t)page) {
					json_find_i64(obj, oend, "cid", &cid);
					break;
				}
				p = oend + 1;
			}
		}
		if (cid <= 0)
			json_find_i64(view_json, vend, "cid", &cid);
		if (cid <= 0)
			goto out;
	}

	_snwprintf(api_url, 512,
		   L"https://api.bilibili.com/x/player/playurl"
		   L"?bvid=%ls&cid=%lld&fnval=16&fnver=0&fourk=1",
		   bvid, (long long)cid);
	if (!curl_fetch_json(api_url, has_cookies ? cookies : NULL, &play_json))
		goto out;
	if (win_run_is_cancelled())
		goto out;
	if (!pick_bili_audio_url(play_json, win_audio_opt_get_bitrate(),
				 audio_url, 2048))
		goto out;

	_snwprintf(out_media, mcap, L"%ls\\bili_%ls_%08lx.m4s", vdir, bvid,
		   (unsigned long)GetTickCount());
	out_media[mcap - 1] = L'\0';
	{
		const wchar_t *argv[28];
		int n = 0;

		argv[n++] = L"curl";
		argv[n++] = L"-#";
		argv[n++] = L"--fail";
		argv[n++] = L"--proto";
		argv[n++] = L"=https";
		argv[n++] = L"--proto-redir";
		argv[n++] = L"=https";
		argv[n++] = L"--max-redirs";
		argv[n++] = L"5";
		argv[n++] = L"--connect-timeout";
		argv[n++] = L"10";
		argv[n++] = L"--max-time";
		argv[n++] = L"180";
		argv[n++] = L"-A";
		argv[n++] = BILI_UA_W;
		argv[n++] = L"-e";
		argv[n++] = BILI_REF_W;
		if (has_cookies) {
			argv[n++] = L"-b";
			argv[n++] = cookies;
		}
		argv[n++] = L"-o";
		argv[n++] = out_media;
		argv[n++] = L"--";
		argv[n++] = audio_url;
		argv[n] = NULL;

		if (!win_run_streamed(argv, on_curl_prog_line, job, &tail) ||
		    !win_is_regular_file(out_media))
			goto out;
	}
	if (win_run_is_cancelled())
		goto out;

	/* 顺带直下封面图（失败不影响音频导入） */
	if (pic_u8[0] && safe_https_url(pic_u8, pic_url, 2048)) {
		wchar_t cpath[WIN_PATH_CAP];
		const wchar_t *cargv[] = {
			L"curl", L"-sS", L"--fail", L"--proto", L"=https",
			L"--proto-redir", L"=https", L"--max-redirs", L"3",
			L"--max-time", L"8", L"--max-filesize", L"8388608",
			L"-A", BILI_UA_W, L"-e", BILI_REF_W,
			L"-o", cpath, L"--", pic_url, NULL,
		};
		char *cout = NULL;

		_snwprintf(cpath, WIN_PATH_CAP, L"%ls\\bili_%ls_cov.jpg",
			   vdir, bvid);
		cpath[WIN_PATH_CAP - 1] = L'\0';
		if (win_run_command_cancelable(cargv, &cout) &&
		    win_is_regular_file(cpath)) {
			_snwprintf(out_cover, ccap, L"%ls", cpath);
			out_cover[ccap - 1] = L'\0';
		} else {
			DeleteFileW(cpath);
		}
		free(cout);
	}

	wtitle = win_utf8_to_wide(title_u8);
	if (wtitle)
		win_sanitize_filename(wtitle, out_name, ncap);
	if (!out_name[0])
		_snwprintf(out_name, ncap, L"%ls", bvid);
	ok = true;
out:
	if (!ok && !win_run_is_cancelled() && out_media[0]) {
		DeleteFileW(out_media);
		out_media[0] = L'\0';
	}
	free(wtitle);
	free(tail);
	free(play_json);
	free(view_json);
	return ok;
}

/* ---------- yt-dlp 回退链路（抖音 / 快手 / 番剧 / 受限链接） ---------- */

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
		frac = 0.08 + 0.76 * ((idx - 1 + pct / 100.0) / 2.0);
		if (frac > 0.85)
			frac = 0.85;
		_snwprintf(text, 128, L"下载音频 %.1f%%", pct);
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
	const wchar_t *argv[40];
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
	argv[n++] = L"--no-warnings";
	argv[n++] = L"--no-check-formats";
	argv[n++] = L"--concurrent-fragments";
	argv[n++] = L"4";
	argv[n++] = L"--extractor-retries";
	argv[n++] = L"1";
	argv[n++] = L"--fragment-retries";
	argv[n++] = L"2";
	argv[n++] = L"--socket-timeout";
	argv[n++] = L"15";
	argv[n++] = L"--write-thumbnail";
	argv[n++] = L"-f";
	argv[n++] = L"ba[ext=m4a]/ba/bv*+ba/b";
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
		goto out;
	}
	content = read_file_utf8(pathfile);
	if (!content) {
		_snwprintf(job->message, 512, L"下载完成，但未能获取视频路径");
		goto out;
	}
	vutf8 = win_last_line_utf8(content);
	vw = vutf8 ? win_utf8_to_wide(vutf8) : NULL;
	if (!vw || !win_is_regular_file(vw)) {
		_snwprintf(job->message, 512, L"下载完成，但未找到视频文件");
		goto out;
	}
	{
		wchar_t full_vdir[WIN_PATH_CAP];
		wchar_t full_vw[WIN_PATH_CAP];
		DWORD l1 = GetFullPathNameW(vdir, WIN_PATH_CAP, full_vdir, NULL);
		DWORD l2 = GetFullPathNameW(vw, WIN_PATH_CAP, full_vw, NULL);

		if (l1 == 0 || l1 >= WIN_PATH_CAP ||
		    l2 == 0 || l2 >= WIN_PATH_CAP ||
		    _wcsnicmp(full_vw, full_vdir, l1) != 0 ||
		    (full_vw[l1] != L'\\' && full_vw[l1] != L'/')) {
			_snwprintf(job->message, 512, L"下载产物路径校验失败");
			goto out;
		}
	}
	_snwprintf(video, cap, L"%ls", vw);
	ok = true;
out:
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
				got_lyrics = win_lyrics_convert_srt_to_lrc(
					full, audio_fname);
			}
		}
		DeleteFileW(full);
	} while (FindNextFileW(h, &fd));
	FindClose(h);
}

static bool convert_audio(struct import_job *job, const wchar_t *video,
			  const wchar_t *audio, bool allow_fast_remux)
{
	char *out = NULL;
	bool ok = false;

	if (allow_fast_remux && job->start_sec < 0.0 && job->end_sec < 0.0) {
		ok = win_audio_opt_remux_m4a_cancelable(video, audio, &out);
		free(out);
		out = NULL;
		if (ok)
			return true;
		if (win_run_is_cancelled()) {
			_snwprintf(job->message, 512, L"已取消导入");
			return false;
		}
	}
	ok = win_audio_opt_encode_m4a_range_cancelable(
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
	wchar_t fast_cover[WIN_PATH_CAP] = { 0 };
	wchar_t dir[WIN_PATH_CAP] = { 0 };
	bool used_fast = false;
	bool fast_remux = false;

	post_progress(job, 0.02, L"解析链接");
	if (!host_supported(job->url)) {
		_snwprintf(job->message, 512, L"不受支持或不安全的视频链接");
		return false;
	}
	if (win_run_is_cancelled()) {
		_snwprintf(job->message, 512, L"已取消导入");
		return false;
	}
	resolve_short_link(job);
	if (!host_supported(job->url)) {
		_snwprintf(job->message, 512, L"短链重定向目标不受支持");
		return false;
	}
	if (win_run_is_cancelled()) {
		_snwprintf(job->message, 512, L"已取消导入");
		return false;
	}

	used_fast = try_bilibili_fast_import(job, video, WIN_PATH_CAP,
					     name, WIN_PATH_CAP,
					     fast_cover, WIN_PATH_CAP);
	if (win_run_is_cancelled()) {
		/* 取消导入时保留 tmp\video 残留作为缓存供设置页清理 */
		_snwprintf(job->message, 512, L"已取消导入");
		return false;
	}
	if (used_fast) {
		fast_remux = true;
	} else {
		if (!download_video(job, video, WIN_PATH_CAP))
			return false;
		if (win_run_is_cancelled()) {
			_snwprintf(job->message, 512, L"已取消导入");
			return false;
		}
		extract_track_name(video, name, WIN_PATH_CAP);
		{
			const wchar_t *dot = wcsrchr(video, L'.');

			fast_remux = dot && (_wcsicmp(dot, L".m4a") == 0 ||
					     _wcsicmp(dot, L".m4s") == 0);
		}
	}

	if (!win_audio_dir(dir, WIN_PATH_CAP)) {
		DeleteFileW(video);
		if (fast_cover[0])
			DeleteFileW(fast_cover);
		_snwprintf(job->message, 512, L"无法创建音频目录");
		return false;
	}
	win_unique_audio_path(dir, name, L"m4a", job->audio_path,
			      WIN_PATH_CAP);

	post_progress(job, 0.90,
		      fast_remux && job->start_sec < 0.0 && job->end_sec < 0.0
			? L"快速封装 M4A" : L"优化并转换音频");
	if (!convert_audio(job, video, job->audio_path, fast_remux)) {
		DeleteFileW(job->audio_path);
		job->audio_path[0] = L'\0';
		if (!win_run_is_cancelled()) {
			DeleteFileW(video);
			if (fast_cover[0])
				DeleteFileW(fast_cover);
		}
		return false;
	}
	if (win_run_is_cancelled()) {
		DeleteFileW(job->audio_path);
		job->audio_path[0] = L'\0';
		_snwprintf(job->message, 512, L"已取消导入");
		return false;
	}

	if (used_fast) {
		if (fast_cover[0]) {
			const wchar_t *af = wcsrchr(job->audio_path, L'\\');

			if (af)
				win_covers_set_auto(af + 1, fast_cover);
			DeleteFileW(fast_cover);
		}
	} else if (job->start_sec <= 0.0) {
		harvest_sidecars_and_cleanup(video, job->audio_path);
	} else {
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
