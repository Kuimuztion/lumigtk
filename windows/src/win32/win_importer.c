/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Windows 端视频链接导入引擎：
 * - B 站视频走原生 HTTP API 直连快路径（view + playurl + DASH 纯音轨直下 + 可选 CC 字幕）；
 * - 抖音走原生 iesdouyin 移动端分享页直连快路径（免 Cookies，自动提取无水印音视频与封面）；
 * - 快手走原生 m.gifshow 移动端直连快路径（免 Cookies/免验证码，提取直链音视频与封面）；
 * - YouTube、TikTok 或受限/番剧链接无缝回退至提速配置后的 yt-dlp（自动转 JPEG 封面 + 字幕）；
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
#define MOBILE_UA_W	L"Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) " \
			L"AppleWebKit/605.1.15 (KHTML, like Gecko) " \
			L"Version/17.0 Mobile/15E148 Safari/604.1"
#define BILI_REF_W	L"https://www.bilibili.com/"
#define DY_REF_W	L"https://www.iesdouyin.com/"
#define KS_REF_W	L"https://m.gifshow.com/"

static const wchar_t *const supported_hosts[] = {
	L"bilibili.com", L"b23.tv",
	L"douyin.com", L"iesdouyin.com",
	L"kuaishou.com", L"chenzhongtv.com", L"chenzhongtech.com",
	L"gifshow.com", L"kwai.com",
	L"youtube.com", L"youtu.be",
	L"tiktok.com",
	NULL,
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
	return win_host_matches_domain(host, len, domain);
}

static bool extract_url_host(const wchar_t *url, const wchar_t **out_host,
			     size_t *out_len)
{
	return win_extract_public_url_host(url, false, out_host, out_len);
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

void win_importer_extract_all_urls(const wchar_t *text, wchar_t ***out_urls,
				   int *out_count)
{
	const wchar_t *pos = text;
	wchar_t **res = NULL;
	int cnt = 0;

	*out_urls = NULL;
	*out_count = 0;
	if (!text)
		return;
	res = calloc(30, sizeof(*res));
	if (!res)
		return;
	while (*pos && cnt < 30) {
		const wchar_t *p_https = wcsstr(pos, L"https://");
		const wchar_t *p_http = wcsstr(pos, L"http://");
		const wchar_t *p;
		size_t len = 0;
		wchar_t *url;
		bool dup = false;
		int i;

		if (p_https && p_http)
			p = p_https < p_http ? p_https : p_http;
		else if (p_https)
			p = p_https;
		else if (p_http)
			p = p_http;
		else
			break;
		while (is_url_wchar(p[len]))
			++len;
		url = malloc((len + 1) * sizeof(*url));
		if (!url)
			break;
		wmemcpy(url, p, len);
		url[len] = L'\0';
		if (host_supported(url)) {
			for (i = 0; i < cnt; ++i) {
				if (_wcsicmp(res[i], url) == 0) {
					dup = true;
					break;
				}
			}
			if (!dup) {
				res[cnt++] = url;
				url = NULL;
			}
		}
		free(url);
		pos = p + (len > 0 ? len : 1);
	}
	if (cnt == 0) {
		free(res);
		return;
	}
	*out_urls = res;
	*out_count = cnt;
}

void win_importer_expand_playlist(const wchar_t *url, wchar_t ***out_urls,
				  int *out_count)
{
	wchar_t **res = NULL;
	int cnt = 0;
	const wchar_t *bv;

	*out_urls = NULL;
	*out_count = 0;
	if (!url || !*url || !host_supported(url))
		return;

	/* B 站多 P 视频：通过官方 pagelist API 检测分 P 数量并展开 */
	bv = wcsstr(url, L"BV1");
	if (bv && wcsstr(url, L"?p=") == NULL && wcsstr(url, L"&p=") == NULL) {
		wchar_t bvid[24];
		wchar_t api[160];
		const wchar_t *argv[12];
		char *out = NULL;
		size_t blen = 0;

		while (blen < 12 && iswalnum(bv[blen])) {
			bvid[blen] = bv[blen];
			++blen;
		}
		bvid[blen] = L'\0';
		if (blen == 12) {
			win_swprintf(api, 160,
				     L"https://api.bilibili.com/x/player/pagelist?bvid=%ls",
				     bvid);
			argv[0] = L"curl";
			argv[1] = L"-fsSL";
			argv[2] = L"--max-redirs";
			argv[3] = L"0";
			argv[4] = L"--max-time";
			argv[5] = L"8";
			argv[6] = L"-A";
			argv[7] = BILI_UA_W;
			argv[8] = api;
			argv[9] = NULL;
			if (win_run_command(argv, &out) && out) {
				const char *q = out;
				int pages = 0;

				while ((q = strstr(q, "\"cid\":")) != NULL) {
					++pages;
					q += 6;
				}
				if (pages > 1) {
					int i;

					if (pages > 30)
						pages = 30;
					res = calloc((size_t)pages,
						     sizeof(*res));
					if (res) {
						for (i = 0; i < pages; ++i) {
							wchar_t *u = malloc(
								128 *
								sizeof(*u));

							if (u) {
								win_swprintf(
									u, 128,
									L"https://www.bilibili.com/video/%ls?p=%d",
									bvid,
									i + 1);
								res[cnt++] = u;
							}
						}
					}
				}
			}
			free(out);
		}
	} else if (wcsstr(url, L"list=") != NULL &&
		   (wcsstr(url, L"youtube.com") != NULL ||
		    wcsstr(url, L"youtu.be") != NULL)) {
		/* YouTube 播放列表：通过 yt-dlp --flat-playlist 展开前 30 项 */
		const wchar_t *argv[] = {
			L"yt-dlp", L"--flat-playlist", L"--playlist-end",
			L"30", L"--print", L"webpage_url", L"--no-warnings",
			L"--", url, NULL,
		};
		char *out = NULL;

		if (win_run_command(argv, &out) && out) {
			const char *p = out;

			res = calloc(30, sizeof(*res));
			while (res && *p && cnt < 30) {
				const char *eol = strchr(p, '\n');
				size_t len = eol ? (size_t)(eol - p)
						 : strlen(p);
				char line[512];

				if (len > 0 && len < sizeof(line)) {
					wchar_t *wu;

					memcpy(line, p, len);
					line[len] = '\0';
					while (len > 0 &&
					       (line[len - 1] == '\r' ||
						line[len - 1] == ' '))
						line[--len] = '\0';
					wu = win_utf8_to_wide(line);
					if (wu && host_supported(wu))
						res[cnt++] = wu;
					else
						free(wu);
				}
				if (!eol)
					break;
				p = eol + 1;
			}
		}
		free(out);
	}

	if (cnt <= 1) {
		win_importer_free_urls(res, cnt);
		return;
	}
	*out_urls = res;
	*out_count = cnt;
}

void win_importer_free_urls(wchar_t **urls, int count)
{
	int i;

	if (!urls)
		return;
	for (i = 0; i < count; ++i)
		free(urls[i]);
	free(urls);
}

static bool is_short_link(const wchar_t *url)
{
	const wchar_t *host = NULL;
	size_t len = 0;

	if (!extract_url_host(url, &host, &len))
		return false;
	return (len == 6 && _wcsnicmp(host, L"b23.tv", 6) == 0) ||
	       (len == 12 && _wcsnicmp(host, L"v.douyin.com", 12) == 0) ||
	       (len == 14 && _wcsnicmp(host, L"v.kuaishou.com", 14) == 0) ||
	       (len == 13 && _wcsnicmp(host, L"vm.tiktok.com", 13) == 0) ||
	       (len == 13 && _wcsnicmp(host, L"vt.tiktok.com", 13) == 0);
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
	win_swprintf(ev->text, 128, L"%ls", text ? text : L"");
	if (!PostMessageW(job->hwnd, WM_APP_IMPORT_PROGRESS, 0, (LPARAM)ev))
		free(ev);
}

static void set_job_error(struct import_job *job, const wchar_t *prefix,
			  const char *err)
{
	wchar_t *msg = win_error_msg(prefix, err);

	if (msg) {
		win_swprintf(job->message, 512, L"%ls", msg);
		free(msg);
	} else {
		win_swprintf(job->message, 512, L"%ls", prefix);
	}
}

/* 逐跳解析短链重定向，每跳校验公网主机与平台白名单，封堵中间跳 SSRF */
static void resolve_short_link(struct import_job *job)
{
	int hop;

	if (!is_short_link(job->url))
		return;
	for (hop = 0; hop < 5; ++hop) {
		const wchar_t *argv[] = {
			L"curl", L"-sS", L"--proto", L"=http,https",
			L"--max-redirs", L"0", L"-o", L"NUL",
			L"-w", L"%{redirect_url}", L"--max-time", L"10",
			L"-A", MOBILE_UA_W, L"--", job->url, NULL,
		};
		char *out = NULL;
		char *line = NULL;
		wchar_t *wurl = NULL;
		bool moved = false;

		if (win_run_is_cancelled())
			return;
		if (win_run_command_cancelable(argv, &out) && out && *out) {
			line = win_last_line_utf8(out);
			if (line && *line) {
				if (_strnicmp(line, "http://", 7) == 0) {
					char https_u[2048];

					snprintf(https_u, sizeof(https_u),
						 "https://%s", line + 7);
					wurl = win_utf8_to_wide(https_u);
				} else {
					wurl = win_utf8_to_wide(line);
				}
			}
			if (wurl && host_supported(wurl)) {
				free(job->url);
				job->url = wurl;
				wurl = NULL;
				moved = true;
			}
		}
		free(wurl);
		free(line);
		free(out);
		if (!moved)
			break;
	}
}

/* ---------- 轻量 JSON 提取与通用安全下载辅助 ---------- */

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

				if (cp >= 0xD800 && cp <= 0xDBFF &&
				    p[5] == '\\' && p[6] == 'u' &&
				    p[7] && p[8] && p[9] && p[10]) {
					int a2 = hex_val(p[7]);
					int b2 = hex_val(p[8]);
					int c2 = hex_val(p[9]);
					int d2 = hex_val(p[10]);

					if (a2 >= 0 && b2 >= 0 &&
					    c2 >= 0 && d2 >= 0) {
						unsigned int lo = (unsigned int)(
							(a2 << 12) | (b2 << 8) |
							(c2 << 4) | d2);

						if (lo >= 0xDC00 &&
						    lo <= 0xDFFF) {
							cp = 0x10000U +
							     (((cp - 0xD800U)
							       << 10) |
							      (lo - 0xDC00U));
							p += 6;
						}
					}
				}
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

static bool safe_https_url(const char *raw, wchar_t *out, size_t cap)
{
	char tmp[2048];
	wchar_t *w;
	const wchar_t *host = NULL;
	size_t hlen = 0;

	if (!raw || !*raw)
		return false;
	if (strncmp(raw, "//", 2) == 0)
		snprintf(tmp, sizeof(tmp), "https:%s", raw);
	else if (_strnicmp(raw, "http://", 7) == 0)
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
	win_swprintf(out, cap, L"%ls", w);
	out[cap - 1] = L'\0';
	free(w);
	return true;
}

static bool curl_fetch_text(const wchar_t *url, const wchar_t *ua,
			    const wchar_t *ref, const wchar_t *cookies,
			    char **out_text)
{
	struct win_http_opts opts = {
		.ua = ua ? ua : BILI_UA_W,
		.referer = ref,
		.cookies = cookies,
		.cookie_domain = L"bilibili.com",
		.max_bytes = 4U * 1024U * 1024U,
		.max_hops = 5,
		.timeout_sec = 14,
		.cancelable = true,
		.show_progress = false,
		.compressed = true,
	};

	return win_http_fetch_text(url, &opts, out_text);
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
	win_swprintf(text, 128, L"下载音频 %.1f%%", pct);
	post_progress(job, frac, text);
}

static bool curl_download_stream(struct import_job *job, const wchar_t *url,
				 const wchar_t *dst_path, const wchar_t *ua,
				 const wchar_t *ref, const wchar_t *cookies)
{
	struct win_http_opts opts = {
		.ua = ua ? ua : BILI_UA_W,
		.referer = ref,
		.cookies = cookies,
		.cookie_domain = L"bilibili.com",
		.max_bytes = 200U * 1024U * 1024U,
		.max_hops = 5,
		.timeout_sec = 180,
		.cancelable = true,
		.show_progress = true,
		.compressed = false,
	};

	if (!win_http_download_file(url, dst_path, &opts, on_curl_prog_line,
				    job))
		return false;
	if (!win_is_valid_media_file(dst_path)) {
		if (!win_run_is_cancelled())
			DeleteFileW(dst_path);
		return false;
	}
	return true;
}

static void download_cover_best_effort(const char *raw_url,
				       const wchar_t *vdir,
				       const wchar_t *prefix,
				       const wchar_t *ua,
				       const wchar_t *ref,
				       wchar_t *out_cover, size_t ccap)
{
	wchar_t pic_url[2048] = { 0 };
	wchar_t cpath[WIN_PATH_CAP];
	struct win_http_opts opts = {
		.ua = ua ? ua : BILI_UA_W,
		.referer = ref,
		.cookies = NULL,
		.cookie_domain = NULL,
		.max_bytes = 8U * 1024U * 1024U,
		.max_hops = 4,
		.timeout_sec = 10,
		.cancelable = true,
		.show_progress = false,
		.compressed = false,
	};

	if (!raw_url || !*raw_url || !safe_https_url(raw_url, pic_url, 2048))
		return;
	win_swprintf(cpath, WIN_PATH_CAP, L"%ls\\%ls_%08lx_cov.img",
		     vdir, prefix, (unsigned long)GetTickCount());
	if (win_http_download_file(pic_url, cpath, &opts, NULL, NULL) &&
	    win_is_safe_image_file(cpath)) {
		win_swprintf(out_cover, ccap, L"%ls", cpath);
	} else {
		DeleteFileW(cpath);
	}
}

/* ---------- 1. B 站原生直连快路径（音轨 + 封面 + 可选 CC 字幕） ---------- */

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

#define BILI_CAND_MAX	8

struct bili_url_list {
	wchar_t	*urls[BILI_CAND_MAX];
	int	count;
};

static void url_list_free(struct bili_url_list *list)
{
	int i;

	if (!list)
		return;
	for (i = 0; i < list->count; ++i) {
		free(list->urls[i]);
		list->urls[i] = NULL;
	}
	list->count = 0;
}

static bool is_pcdn_url_w(const wchar_t *url)
{
	const wchar_t *host = NULL;
	size_t hlen = 0;

	if (!extract_url_host(url, &host, &hlen))
		return false;
	return win_host_matches_domain(host, hlen, L"mcdn.bilivideo.cn") ||
	       win_host_matches_domain(host, hlen, L"mcdn.bilivideo.com") ||
	       win_host_matches_domain(host, hlen, L"szbdyd.com");
}

static void url_list_add_unique(struct bili_url_list *list, const char *raw)
{
	wchar_t safe[2048];
	wchar_t *dup;
	int i;

	if (!list || list->count >= BILI_CAND_MAX || !raw || !*raw)
		return;
	if (!safe_https_url(raw, safe, 2048))
		return;
	for (i = 0; i < list->count; ++i) {
		if (wcscmp(list->urls[i], safe) == 0)
			return;
	}
	dup = _wcsdup(safe);
	if (!dup)
		return;
	list->urls[list->count++] = dup;
}

static void extract_json_str_array(const char *s, const char *end,
				   const char *key, struct bili_url_list *out)
{
	char needle[64];
	const char *hit;
	const char *arr;
	const char *aend;
	const char *p;

	snprintf(needle, sizeof(needle), "\"%s\"", key);
	hit = strstr(s, needle);
	if (!hit || hit >= end)
		return;
	arr = strchr(hit + strlen(needle), '[');
	if (!arr || arr >= end)
		return;
	aend = find_matching_bracket(arr, '[', ']');
	if (!aend || aend > end)
		return;
	p = arr + 1;
	while (p < aend && out->count < BILI_CAND_MAX) {
		const char *q = strchr(p, '"');
		char item[2048] = { 0 };
		const char *next;

		if (!q || q >= aend)
			break;
		next = decode_json_str(q, item, sizeof(item));
		if (!next || next > aend)
			break;
		if (item[0])
			url_list_add_unique(out, item);
		p = next;
	}
}

static void collect_bili_stream_urls(const char *obj, const char *oend,
				     struct bili_url_list *out)
{
	struct bili_url_list raw = { 0 };
	char base[2048] = { 0 };
	int i;

	if (json_find_str(obj, oend, "baseUrl", base, sizeof(base)) ||
	    json_find_str(obj, oend, "base_url", base, sizeof(base)))
		url_list_add_unique(&raw, base);
	extract_json_str_array(obj, oend, "backupUrl", &raw);
	extract_json_str_array(obj, oend, "backup_url", &raw);

	/* 官方 CDN 优先，PCDN（mcdn.bilivideo.cn）作为兜底 */
	for (i = 0; i < raw.count && out->count < BILI_CAND_MAX; ++i) {
		if (!is_pcdn_url_w(raw.urls[i])) {
			char *u8 = win_wide_to_utf8(raw.urls[i]);

			if (u8) {
				url_list_add_unique(out, u8);
				free(u8);
			}
		}
	}
	for (i = 0; i < raw.count && out->count < BILI_CAND_MAX; ++i) {
		if (is_pcdn_url_w(raw.urls[i])) {
			char *u8 = win_wide_to_utf8(raw.urls[i]);

			if (u8) {
				url_list_add_unique(out, u8);
				free(u8);
			}
		}
	}
	url_list_free(&raw);
}

static bool pick_bili_audio_urls(const char *play_json, int target_kbps,
				 struct bili_url_list *out)
{
	const char *dash = strstr(play_json, "\"dash\"");
	const char *akey = dash ? strstr(dash, "\"audio\"") : NULL;
	const char *arr = akey ? strchr(akey, '[') : NULL;
	const char *arr_end = arr ? find_matching_bracket(arr, '[', ']') : NULL;
	const char *p;
	const char *best_in_s = NULL, *best_in_e = NULL;
	const char *best_any_s = NULL, *best_any_e = NULL;
	int64_t budget = (int64_t)target_kbps * 1000LL + 56000LL;
	int64_t best_in_bw = -1;
	int64_t best_any_bw = -1;

	memset(out, 0, sizeof(*out));
	if (!arr_end)
		return false;
	p = arr + 1;
	while (p < arr_end) {
		const char *obj = strchr(p, '{');
		const char *oend;
		int64_t bw = 0;

		if (!obj || obj >= arr_end)
			break;
		oend = find_matching_bracket(obj, '{', '}');
		if (!oend || oend > arr_end)
			break;
		json_find_i64(obj, oend, "bandwidth", &bw);
		if (bw > 0 && bw <= budget && bw > best_in_bw) {
			best_in_bw = bw;
			best_in_s = obj;
			best_in_e = oend;
		}
		if (best_any_bw < 0 || (bw > 0 && bw < best_any_bw)) {
			best_any_bw = bw > 0 ? bw : 1;
			best_any_s = obj;
			best_any_e = oend;
		}
		p = oend + 1;
	}
	if (best_in_s)
		collect_bili_stream_urls(best_in_s, best_in_e, out);
	if (best_any_s && best_any_s != best_in_s)
		collect_bili_stream_urls(best_any_s, best_any_e, out);
	/* 追加其余码率流节点作为最终兜底 */
	p = arr + 1;
	while (p < arr_end && out->count < BILI_CAND_MAX) {
		const char *obj = strchr(p, '{');
		const char *oend;

		if (!obj || obj >= arr_end)
			break;
		oend = find_matching_bracket(obj, '{', '}');
		if (!oend || oend > arr_end)
			break;
		if (obj != best_in_s && obj != best_any_s)
			collect_bili_stream_urls(obj, oend, out);
		p = oend + 1;
	}
	return out->count > 0;
}

static bool extract_first_bili_sub_url(const char *json, wchar_t *out_url,
				       size_t cap)
{
	const char *skey = strstr(json, "\"subtitles\"");
	const char *arr;
	const char *aend;
	const char *p;

	if (!skey)
		skey = strstr(json, "\"subtitle\"");
	arr = skey ? strchr(skey, '[') : NULL;
	aend = arr ? find_matching_bracket(arr, '[', ']') : NULL;
	if (!aend)
		return false;
	p = arr + 1;
	while (p < aend) {
		const char *obj = strchr(p, '{');
		const char *oend;
		char surl[1024] = { 0 };

		if (!obj || obj >= aend)
			break;
		oend = find_matching_bracket(obj, '{', '}');
		if (!oend || oend > aend)
			break;
		if (json_find_str(obj, oend, "subtitle_url", surl,
				  sizeof(surl)) && surl[0]) {
			if (safe_https_url(surl, out_url, cap))
				return true;
		}
		p = oend + 1;
	}
	return false;
}

static bool try_bilibili_fast_import(struct import_job *job,
				     wchar_t *out_media, size_t mcap,
				     wchar_t *out_name, size_t ncap,
				     wchar_t *out_cover, size_t ccap,
				     char **out_bili_sub_json)
{
	wchar_t bvid[16] = { 0 };
	wchar_t cookies[WIN_PATH_CAP] = { 0 };
	wchar_t api_url[512];
	struct bili_url_list audio_urls = { 0 };
	wchar_t sub_url[1024] = { 0 };
	wchar_t vdir[WIN_PATH_CAP];
	char *view_json = NULL;
	char *play_json = NULL;
	char *p2_json = NULL;
	char title_u8[512] = { 0 };
	char pic_u8[2048] = { 0 };
	wchar_t *wtitle = NULL;
	int page = 1;
	int ui;
	int64_t code = -1;
	int64_t cid = 0;
	bool has_cookies;
	bool downloaded = false;
	bool ok = false;

	if (!extract_bvid_and_page(job->url, bvid, &page))
		return false;
	if (!win_tmp_video_dir(vdir, WIN_PATH_CAP))
		return false;
	has_cookies = win_cookies_path(cookies, WIN_PATH_CAP);

	post_progress(job, 0.06, L"极速解析 B 站音轨");
	win_swprintf(api_url, 512,
		   L"https://api.bilibili.com/x/web-interface/view?bvid=%ls",
		   bvid);
	if (!curl_fetch_text(api_url, BILI_UA_W, BILI_REF_W,
			     has_cookies ? cookies : NULL, &view_json))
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

	win_swprintf(api_url, 512,
		   L"https://api.bilibili.com/x/player/playurl"
		   L"?bvid=%ls&cid=%lld&fnval=16&fnver=0&fourk=1",
		   bvid, (long long)cid);
	if (!curl_fetch_text(api_url, BILI_UA_W, BILI_REF_W,
			     has_cookies ? cookies : NULL, &play_json))
		goto out;
	if (win_run_is_cancelled())
		goto out;
	if (!pick_bili_audio_urls(play_json, win_audio_opt_get_bitrate(),
				  &audio_urls))
		goto out;

	win_swprintf(out_media, mcap, L"%ls\\bili_%ls_%08lx.m4s", vdir, bvid,
		   (unsigned long)GetTickCount());
	out_media[mcap - 1] = L'\0';
	for (ui = 0; ui < audio_urls.count; ++ui) {
		if (win_run_is_cancelled())
			goto out;
		if (curl_download_stream(job, audio_urls.urls[ui], out_media,
					 BILI_UA_W, BILI_REF_W,
					 has_cookies ? cookies : NULL)) {
			downloaded = true;
			break;
		}
	}
	if (!downloaded || win_run_is_cancelled())
		goto out;

	download_cover_best_effort(pic_u8, vdir, L"bili", BILI_UA_W, BILI_REF_W,
				   out_cover, ccap);

	/* 尝试顺带拉取 B 站 CC 字幕 JSON（非裁剪模式，失败静默跳过） */
	if (out_bili_sub_json && job->start_sec <= 0.0 && !win_run_is_cancelled()) {
		if (!extract_first_bili_sub_url(view_json, sub_url, 1024)) {
			win_swprintf(api_url, 512,
				   L"https://api.bilibili.com/x/player/v2"
				   L"?bvid=%ls&cid=%lld",
				   bvid, (long long)cid);
			if (curl_fetch_text(api_url, BILI_UA_W, BILI_REF_W,
					    has_cookies ? cookies : NULL,
					    &p2_json))
				extract_first_bili_sub_url(p2_json, sub_url,
							   1024);
		}
		if (sub_url[0]) {
			char *sj = NULL;

			if (curl_fetch_text(sub_url, BILI_UA_W, BILI_REF_W,
					    NULL, &sj))
				*out_bili_sub_json = sj;
			else
				free(sj);
		}
	}

	wtitle = win_utf8_to_wide(title_u8);
	if (wtitle)
		win_sanitize_filename(wtitle, out_name, ncap);
	if (!out_name[0])
		win_swprintf(out_name, ncap, L"%ls", bvid);
	ok = true;
out:
	if (!ok && !win_run_is_cancelled() && out_media[0]) {
		DeleteFileW(out_media);
		out_media[0] = L'\0';
	}
	url_list_free(&audio_urls);
	free(wtitle);
	free(p2_json);
	free(play_json);
	free(view_json);
	return ok;
}

/* ---------- 2. 抖音原生免 Cookies 直连快路径（iesdouyin _ROUTER_DATA） ---------- */

static bool extract_douyin_id(const wchar_t *url, wchar_t id_out[32])
{
	const wchar_t *host = NULL;
	size_t hlen = 0;
	const wchar_t *p = NULL;
	size_t n = 0;

	if (!extract_url_host(url, &host, &hlen))
		return false;
	if (!host_matches(host, hlen, L"douyin.com") &&
	    !host_matches(host, hlen, L"iesdouyin.com"))
		return false;
	p = wcsstr(url, L"/video/");
	if (p)
		p += 7;
	else if ((p = wcsstr(url, L"/note/")) != NULL)
		p += 6;
	else if ((p = wcsstr(url, L"modal_id=")) != NULL)
		p += 9;
	else
		return false;
	while (p[n] >= L'0' && p[n] <= L'9' && n < 30) {
		id_out[n] = p[n];
		++n;
	}
	id_out[n] = L'\0';
	return n >= 10;
}

static bool extract_first_array_str(const char *s, const char *end,
				    const char *key, char *out, size_t cap)
{
	char needle[64];
	const char *hit;
	const char *arr;
	const char *aend;
	const char *q;

	snprintf(needle, sizeof(needle), "\"%s\"", key);
	hit = strstr(s, needle);
	if (!hit || hit >= end)
		return false;
	arr = strchr(hit + strlen(needle), '[');
	if (!arr || arr >= end)
		return false;
	aend = find_matching_bracket(arr, '[', ']');
	if (!aend || aend > end)
		return false;
	q = strchr(arr + 1, '"');
	if (!q || q >= aend)
		return false;
	return decode_json_str(q, out, cap) != NULL;
}

static void clean_social_title(char *s)
{
	char *hash = strstr(s, " #");

	if (hash && hash > s + 2)
		*hash = '\0';
}

static bool try_douyin_fast_import(struct import_job *job,
				   wchar_t *out_media, size_t mcap,
				   wchar_t *out_name, size_t ncap,
				   wchar_t *out_cover, size_t ccap)
{
	wchar_t dy_id[32] = { 0 };
	wchar_t page_url[256];
	struct bili_url_list raw_urls = { 0 };
	struct bili_url_list media_urls = { 0 };
	wchar_t vdir[WIN_PATH_CAP];
	char *html = NULL;
	const char *rd;
	const char *obj;
	const char *oend;
	const char *pa;
	const char *cov;
	char pic_u8[2048] = { 0 };
	char desc_u8[512] = { 0 };
	wchar_t *wtitle = NULL;
	int ui;
	bool downloaded = false;
	bool ok = false;

	if (!extract_douyin_id(job->url, dy_id))
		return false;
	if (!win_tmp_video_dir(vdir, WIN_PATH_CAP))
		return false;

	post_progress(job, 0.08, L"解析抖音视频流");
	win_swprintf(page_url, 256,
		   L"https://www.iesdouyin.com/share/video/%ls/", dy_id);
	if (!curl_fetch_text(page_url, MOBILE_UA_W, DY_REF_W, NULL, &html))
		goto out;
	if (win_run_is_cancelled())
		goto out;

	rd = strstr(html, "_ROUTER_DATA");
	obj = rd ? strchr(rd, '{') : NULL;
	oend = obj ? find_matching_bracket(obj, '{', '}') : NULL;
	if (!oend)
		goto out;

	pa = strstr(obj, "\"play_addr\"");
	if (!pa || pa >= oend)
		goto out;
	extract_json_str_array(pa, oend, "url_list", &raw_urls);
	for (ui = 0; ui < raw_urls.count; ++ui) {
		char *u8 = win_wide_to_utf8(raw_urls.urls[ui]);
		char fixed_u8[2048] = { 0 };
		const char *wm;

		if (!u8)
			continue;
		wm = strstr(u8, "/playwm/");
		if (wm) {
			size_t pre = (size_t)(wm - u8);

			snprintf(fixed_u8, sizeof(fixed_u8), "%.*s/play/%s",
				 (int)pre, u8, wm + 8);
		} else {
			snprintf(fixed_u8, sizeof(fixed_u8), "%s", u8);
		}
		url_list_add_unique(&media_urls, fixed_u8);
		free(u8);
	}
	if (media_urls.count == 0)
		goto out;

	json_find_str(obj, oend, "desc", desc_u8, sizeof(desc_u8));
	clean_social_title(desc_u8);
	cov = strstr(obj, "\"cover\"");
	if (cov && cov < oend)
		extract_first_array_str(cov, oend, "url_list", pic_u8,
					sizeof(pic_u8));

	win_swprintf(out_media, mcap, L"%ls\\dy_%ls_%08lx.mp4", vdir, dy_id,
		   (unsigned long)GetTickCount());
	out_media[mcap - 1] = L'\0';
	for (ui = 0; ui < media_urls.count; ++ui) {
		if (win_run_is_cancelled())
			goto out;
		if (curl_download_stream(job, media_urls.urls[ui], out_media,
					 MOBILE_UA_W, DY_REF_W, NULL)) {
			downloaded = true;
			break;
		}
	}
	if (!downloaded || win_run_is_cancelled())
		goto out;

	download_cover_best_effort(pic_u8, vdir, L"dy", MOBILE_UA_W, DY_REF_W,
				   out_cover, ccap);

	wtitle = desc_u8[0] ? win_utf8_to_wide(desc_u8) : NULL;
	if (wtitle)
		win_sanitize_filename(wtitle, out_name, ncap);
	if (!out_name[0])
		win_swprintf(out_name, ncap, L"抖音_%ls", dy_id);
	ok = true;
out:
	if (!ok && !win_run_is_cancelled() && out_media[0]) {
		DeleteFileW(out_media);
		out_media[0] = L'\0';
	}
	url_list_free(&media_urls);
	url_list_free(&raw_urls);
	free(wtitle);
	free(html);
	return ok;
}

/* ---------- 3. 快手原生免 Cookies 直连快路径（m.gifshow.com） ---------- */

static bool extract_kuaishou_id(const wchar_t *url, wchar_t id_out[64])
{
	const wchar_t *host = NULL;
	size_t hlen = 0;
	const wchar_t *p = NULL;
	size_t n = 0;

	if (!extract_url_host(url, &host, &hlen))
		return false;
	if (!host_matches(host, hlen, L"kuaishou.com") &&
	    !host_matches(host, hlen, L"gifshow.com") &&
	    !host_matches(host, hlen, L"chenzhongtech.com") &&
	    !host_matches(host, hlen, L"chenzhongtv.com") &&
	    !host_matches(host, hlen, L"kwai.com"))
		return false;
	if ((p = wcsstr(url, L"/short-video/")) != NULL)
		p += 13;
	else if ((p = wcsstr(url, L"/fw/photo/")) != NULL)
		p += 10;
	else if ((p = wcsstr(url, L"photoId=")) != NULL)
		p += 8;
	else
		return false;
	while (p[n] && n < 60 &&
	       ((p[n] >= L'0' && p[n] <= L'9') ||
		(p[n] >= L'A' && p[n] <= L'Z') ||
		(p[n] >= L'a' && p[n] <= L'z') ||
		p[n] == L'_' || p[n] == L'-')) {
		id_out[n] = p[n];
		++n;
	}
	id_out[n] = L'\0';
	return n >= 6;
}

static bool try_kuaishou_fast_import(struct import_job *job,
				     wchar_t *out_media, size_t mcap,
				     wchar_t *out_name, size_t ncap,
				     wchar_t *out_cover, size_t ccap)
{
	wchar_t ks_id[64] = { 0 };
	wchar_t page_url[256];
	struct bili_url_list media_urls = { 0 };
	wchar_t vdir[WIN_PATH_CAP];
	char *html = NULL;
	const char *hend;
	const char *mv;
	const char *cv;
	char mv_u8[2048] = { 0 };
	char pic_u8[2048] = { 0 };
	char cap_u8[512] = { 0 };
	wchar_t *wtitle = NULL;
	int ui;
	bool downloaded = false;
	bool ok = false;

	if (!extract_kuaishou_id(job->url, ks_id))
		return false;
	if (!win_tmp_video_dir(vdir, WIN_PATH_CAP))
		return false;

	post_progress(job, 0.08, L"解析快手视频流");
	win_swprintf(page_url, 256,
		   L"https://m.gifshow.com/fw/photo/%ls", ks_id);
	if (!curl_fetch_text(page_url, MOBILE_UA_W, KS_REF_W, NULL, &html))
		goto out;
	if (win_run_is_cancelled())
		goto out;

	hend = html + strlen(html);
	mv = strstr(html, "\"mainMvUrls\"");
	if (mv && mv < hend) {
		const char *arr = strchr(mv, '[');
		const char *aend = arr ? find_matching_bracket(arr, '[', ']')
				       : NULL;
		const char *p = arr ? arr + 1 : NULL;

		while (p && aend && p < aend &&
		       media_urls.count < BILI_CAND_MAX) {
			const char *obj = strchr(p, '{');
			const char *oend;

			if (!obj || obj >= aend)
				break;
			oend = find_matching_bracket(obj, '{', '}');
			if (!oend || oend > aend)
				break;
			mv_u8[0] = '\0';
			if (json_find_str(obj, oend, "url", mv_u8,
					  sizeof(mv_u8)) && mv_u8[0])
				url_list_add_unique(&media_urls, mv_u8);
			p = oend + 1;
		}
	}
	mv_u8[0] = '\0';
	if (json_find_str(html, hend, "photoUrl", mv_u8, sizeof(mv_u8)) &&
	    mv_u8[0])
		url_list_add_unique(&media_urls, mv_u8);
	if (media_urls.count == 0)
		goto out;

	json_find_str(html, hend, "caption", cap_u8, sizeof(cap_u8));
	clean_social_title(cap_u8);
	cv = strstr(html, "\"coverUrls\"");
	if (cv && cv < hend) {
		const char *arr = strchr(cv, '[');
		const char *aend = arr ? find_matching_bracket(arr, '[', ']')
				       : NULL;

		if (aend)
			json_find_str(arr, aend, "url", pic_u8, sizeof(pic_u8));
	}

	win_swprintf(out_media, mcap, L"%ls\\ks_%ls_%08lx.mp4", vdir, ks_id,
		   (unsigned long)GetTickCount());
	out_media[mcap - 1] = L'\0';
	for (ui = 0; ui < media_urls.count; ++ui) {
		if (win_run_is_cancelled())
			goto out;
		if (curl_download_stream(job, media_urls.urls[ui], out_media,
					 MOBILE_UA_W, KS_REF_W, NULL)) {
			downloaded = true;
			break;
		}
	}
	if (!downloaded || win_run_is_cancelled())
		goto out;

	download_cover_best_effort(pic_u8, vdir, L"ks", MOBILE_UA_W, KS_REF_W,
				   out_cover, ccap);

	wtitle = cap_u8[0] ? win_utf8_to_wide(cap_u8) : NULL;
	if (wtitle)
		win_sanitize_filename(wtitle, out_name, ncap);
	if (!out_name[0])
		win_swprintf(out_name, ncap, L"快手_%ls", ks_id);
	ok = true;
out:
	if (!ok && !win_run_is_cancelled() && out_media[0]) {
		DeleteFileW(out_media);
		out_media[0] = L'\0';
	}
	url_list_free(&media_urls);
	free(wtitle);
	free(html);
	return ok;
}

/* ---------- 4. yt-dlp 通用链路（YouTube / TikTok / 番剧 / 受限链接） ---------- */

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
		win_swprintf(text, 128, L"下载音频 %.1f%%", pct);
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
	const wchar_t *argv[48];
	char *tail = NULL;
	char *content = NULL;
	char *vutf8 = NULL;
	wchar_t *vw = NULL;
	bool has_cookies;
	bool ok = false;
	int n = 0;

	if (!win_tmp_video_dir(vdir, WIN_PATH_CAP) ||
	    !win_tmp_work_dir(wdir, WIN_PATH_CAP)) {
		win_swprintf(job->message, 512, L"无法创建临时目录");
		return false;
	}
	win_swprintf(tmpl, WIN_PATH_CAP, L"%ls\\%%(title).60s [%%(id)s].%%(ext)s",
		   vdir);
	win_swprintf(pathfile, WIN_PATH_CAP, L"%ls\\%08lx_%08lx.path", wdir,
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
	argv[n++] = L"--convert-thumbnails";
	argv[n++] = L"jpg";
	argv[n++] = L"--write-subs";
	argv[n++] = L"--sub-langs";
	argv[n++] = L"zh-Hans,zh-CN,zh,ja,en,ko";
	argv[n++] = L"--sub-format";
	argv[n++] = L"vtt/srt/best";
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

	{
		int attempt;
		bool run_ok = false;

		for (attempt = 0; attempt < 2; ++attempt) {
			free(tail);
			tail = NULL;
			DeleteFileW(pathfile);
			run_ok = win_run_streamed(argv, on_ytdlp_line, job,
						  &tail);
			if (run_ok || win_run_is_cancelled() ||
			    win_is_regular_file(pathfile))
				break;
			if (!tail || !strstr(tail, "403"))
				break;
			post_progress(job, 0.10, L"节点返回 403，正在重试");
		}
		if (!run_ok &&
		    (win_run_is_cancelled() || !win_is_regular_file(pathfile))) {
			if (win_run_is_cancelled())
				win_swprintf(job->message, 512, L"已取消导入");
			else
				set_job_error(job, L"下载失败", tail);
			goto out;
		}
	}
	content = read_file_utf8(pathfile);
	if (!content) {
		win_swprintf(job->message, 512, L"下载完成，但未能获取视频路径");
		goto out;
	}
	vutf8 = win_last_line_utf8(content);
	vw = vutf8 ? win_utf8_to_wide(vutf8) : NULL;
	if (!vw || !win_is_regular_file(vw)) {
		win_swprintf(job->message, 512, L"下载完成，但未找到视频文件");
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
			win_swprintf(job->message, 512, L"下载产物路径校验失败");
			goto out;
		}
	}
	win_swprintf(video, cap, L"%ls", vw);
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
	win_swprintf(raw, WIN_PATH_CAP, L"%ls", base);
	dot = wcsrchr(raw, L'.');
	if (dot)
		*dot = L'\0';
	tag = wcsrchr(raw, L'[');
	if (tag && tag > raw && tag[-1] == L' ')
		tag[-1] = L'\0';
	win_sanitize_filename(raw, out, cap);
	if (!out[0])
		win_swprintf(out, cap, L"未命名音频");
}

static void harvest_sidecars_and_cleanup(const wchar_t *video_path,
					 const wchar_t *audio_path,
					 bool want_lyrics)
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

	win_swprintf(base, WIN_PATH_CAP, L"%ls", video_path);
	base[WIN_PATH_CAP - 1] = L'\0';
	slash1 = wcsrchr(base, L'\\');
	if (!slash1)
		return;
	win_swprintf(dir, WIN_PATH_CAP, L"%.*ls", (int)(slash1 - base), base);
	dir[WIN_PATH_CAP - 1] = L'\0';
	win_swprintf(stem, WIN_PATH_CAP, L"%ls", slash1 + 1);
	stem[WIN_PATH_CAP - 1] = L'\0';
	dot = wcsrchr(stem, L'.');
	if (dot)
		*dot = L'\0';
	slen = wcslen(stem);
	if (slen == 0)
		return;

	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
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
		win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", dir, fd.cFileName);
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
			} else if (want_lyrics && !got_lyrics &&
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
			win_swprintf(job->message, 512, L"已取消导入");
			return false;
		}
	}
	ok = win_audio_opt_encode_m4a_range_cancelable(
		video, audio, job->start_sec, job->end_sec, &out);
	if (!ok) {
		if (win_run_is_cancelled())
			win_swprintf(job->message, 512, L"已取消导入");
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
	char *bili_sub_json = NULL;
	bool used_fast = false;
	bool fast_remux = false;

	post_progress(job, 0.02, L"解析链接");
	if (!host_supported(job->url)) {
		win_swprintf(job->message, 512, L"不受支持或不安全的视频链接");
		return false;
	}
	if (win_run_is_cancelled()) {
		win_swprintf(job->message, 512, L"已取消导入");
		return false;
	}
	resolve_short_link(job);
	if (!host_supported(job->url)) {
		win_swprintf(job->message, 512, L"短链重定向目标不受支持");
		return false;
	}
	if (win_run_is_cancelled()) {
		win_swprintf(job->message, 512, L"已取消导入");
		return false;
	}

	used_fast = try_bilibili_fast_import(job, video, WIN_PATH_CAP,
					     name, WIN_PATH_CAP,
					     fast_cover, WIN_PATH_CAP,
					     &bili_sub_json);
	if (!used_fast && !win_run_is_cancelled())
		used_fast = try_douyin_fast_import(job, video, WIN_PATH_CAP,
						   name, WIN_PATH_CAP,
						   fast_cover, WIN_PATH_CAP);
	if (!used_fast && !win_run_is_cancelled())
		used_fast = try_kuaishou_fast_import(job, video, WIN_PATH_CAP,
						     name, WIN_PATH_CAP,
						     fast_cover, WIN_PATH_CAP);
	if (win_run_is_cancelled()) {
		/* 取消导入时保留 tmp\video 残留作为缓存供设置页清理 */
		free(bili_sub_json);
		win_swprintf(job->message, 512, L"已取消导入");
		return false;
	}
	if (used_fast) {
		fast_remux = true;
	} else {
		if (!download_video(job, video, WIN_PATH_CAP)) {
			free(bili_sub_json);
			return false;
		}
		if (win_run_is_cancelled()) {
			free(bili_sub_json);
			win_swprintf(job->message, 512, L"已取消导入");
			return false;
		}
		extract_track_name(video, name, WIN_PATH_CAP);
		{
			const wchar_t *dot = wcsrchr(video, L'.');

			fast_remux = dot && (_wcsicmp(dot, L".m4a") == 0 ||
					     _wcsicmp(dot, L".m4s") == 0 ||
					     _wcsicmp(dot, L".mp4") == 0);
		}
	}

	if (!win_audio_dir(dir, WIN_PATH_CAP)) {
		DeleteFileW(video);
		if (fast_cover[0])
			DeleteFileW(fast_cover);
		free(bili_sub_json);
		win_swprintf(job->message, 512, L"无法创建音频目录");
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
		if (used_fast && !win_run_is_cancelled()) {
			/* 快路径媒体异常时清理残留并自动回退至 yt-dlp */
			DeleteFileW(video);
			video[0] = L'\0';
			if (fast_cover[0]) {
				DeleteFileW(fast_cover);
				fast_cover[0] = L'\0';
			}
			free(bili_sub_json);
			bili_sub_json = NULL;
			used_fast = false;
			job->message[0] = L'\0';
			post_progress(job, 0.12, L"切换备用解析链路");
			if (!download_video(job, video, WIN_PATH_CAP))
				return false;
			if (win_run_is_cancelled()) {
				win_swprintf(job->message, 512, L"已取消导入");
				return false;
			}
			extract_track_name(video, name, WIN_PATH_CAP);
			win_unique_audio_path(dir, name, L"m4a",
					      job->audio_path, WIN_PATH_CAP);
			{
				const wchar_t *dot = wcsrchr(video, L'.');

				fast_remux = dot &&
					     (_wcsicmp(dot, L".m4a") == 0 ||
					      _wcsicmp(dot, L".m4s") == 0 ||
					      _wcsicmp(dot, L".mp4") == 0);
			}
			post_progress(job, 0.90, L"优化并转换音频");
			if (!convert_audio(job, video, job->audio_path,
					   fast_remux)) {
				DeleteFileW(job->audio_path);
				job->audio_path[0] = L'\0';
				if (!win_run_is_cancelled())
					DeleteFileW(video);
				return false;
			}
		} else {
			if (!win_run_is_cancelled()) {
				DeleteFileW(video);
				if (fast_cover[0])
					DeleteFileW(fast_cover);
			}
			free(bili_sub_json);
			return false;
		}
	}
	if (win_run_is_cancelled()) {
		DeleteFileW(job->audio_path);
		job->audio_path[0] = L'\0';
		free(bili_sub_json);
		win_swprintf(job->message, 512, L"已取消导入");
		return false;
	}

	{
		const wchar_t *af = wcsrchr(job->audio_path, L'\\');
		const wchar_t *fname = af ? af + 1 : job->audio_path;

		/* 记录曲目来源视频链接，供后续“匹配歌词”直取平台字幕 */
		win_lyrics_set_source(fname, job->url);

		if (used_fast) {
			if (fast_cover[0]) {
				win_covers_set_auto(fname, fast_cover);
				DeleteFileW(fast_cover);
			}
			if (bili_sub_json) {
				win_lyrics_convert_bili_json_to_lrc(
					bili_sub_json, fname, false);
			}
		} else {
			harvest_sidecars_and_cleanup(video, job->audio_path,
						     job->start_sec <= 0.0);
		}
	}
	free(bili_sub_json);
	DeleteFileW(video);
	win_audio_opt_mark_current(job->audio_path);
	win_swprintf(job->message, 512, L"已导入: %ls", name);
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
		win_swprintf(res->message, 512, L"%ls",
			     job->message[0] ? job->message : L"导入失败");
		win_swprintf(res->audio_path, WIN_PATH_CAP, L"%ls",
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
