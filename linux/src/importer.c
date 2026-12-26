/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 端视频链接导入引擎：
 * - B 站视频走原生 HTTP API 直连快路径（view + playurl + DASH 纯音轨直下 + 可选 CC 字幕）；
 * - 抖音走原生 iesdouyin 移动端分享页直连快路径（免 Cookies，提取无水印流与封面）；
 * - 快手走原生 m.gifshow 移动端直连快路径（免 Cookies/免验证码，提取直链流与封面）；
 * - YouTube、TikTok 或受限/番剧链接无缝回退至提速配置后的 yt-dlp（自动转 JPEG 封面 + 字幕）；
 * - 支持任意阶段即时取消，取消时曲库保持干净、临时目录留于缓存区供“清缓存”统计与清理。
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_opt.h"
#include "common.h"
#include "covers.h"
#include "importer.h"
#include "lyrics.h"

#define BILI_UA		"Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 " \
			"(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
#define MOBILE_UA	"Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) " \
			"AppleWebKit/605.1.15 (KHTML, like Gecko) " \
			"Version/17.0 Mobile/15E148 Safari/604.1"
#define BILI_REF	"https://www.bilibili.com/"
#define DY_REF		"https://www.iesdouyin.com/"
#define KS_REF		"https://m.gifshow.com/"

static const char *const supported_hosts[] = {
	"bilibili.com", "b23.tv",
	"douyin.com", "iesdouyin.com",
	"kuaishou.com", "chenzhongtv.com", "chenzhongtech.com",
	"gifshow.com", "kwai.com",
	"youtube.com", "youtu.be",
	"tiktok.com",
	NULL,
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
	(void)len;
	return host_matches_domain(host, domain);
}

static bool host_supported(const char *url)
{
	GUri *uri;
	const char *scheme;
	const char *host;
	const unsigned char *p;
	size_t i;
	bool ok = false;

	if (!url || !*url || strlen(url) > 2048)
		return false;
	for (p = (const unsigned char *)url; *p; ++p) {
		if (*p <= 0x20 || *p == '\\')
			return false;
	}
	uri = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
	if (!uri)
		return false;
	scheme = g_uri_get_scheme(uri);
	host = g_uri_get_host(uri);
	if (!scheme ||
	    (g_ascii_strcasecmp(scheme, "https") != 0 &&
	     g_ascii_strcasecmp(scheme, "http") != 0))
		goto out;
	if (g_uri_get_userinfo(uri) != NULL || !is_public_hostname_syntax(host))
		goto out;
	for (i = 0; supported_hosts[i]; ++i) {
		if (host_matches_domain(host, supported_hosts[i])) {
			ok = true;
			break;
		}
	}
out:
	g_uri_unref(uri);
	return ok;
}

static char *normalize_https(const char *url)
{
	if (url && strncmp(url, "//", 2) == 0)
		return g_strdup_printf("https:%s", url);
	if (url && g_ascii_strncasecmp(url, "http://", 7) == 0)
		return g_strdup_printf("https://%s", url + 7);
	return g_strdup(url ? url : "");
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
		if (host_supported(url)) {
			char *safe = normalize_https(url);

			g_free(url);
			return safe;
		}
		g_free(url);
		if (pos == start)
			++pos;
	}
	return NULL;
}

char **importer_extract_all_urls(const char *text, int *out_count)
{
	const char *pos = text;
	GPtrArray *arr = g_ptr_array_new();

	*out_count = 0;
	while (pos && *pos && arr->len < 30) {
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
			break;
		s = g_string_new(NULL);
		pos = start;
		while (url_char((unsigned char)*pos))
			g_string_append_c(s, *pos++);
		url = g_string_free(s, FALSE);
		if (host_supported(url)) {
			char *safe = normalize_https(url);
			bool dup = false;
			guint i;

			for (i = 0; i < arr->len; ++i) {
				if (g_ascii_strcasecmp(
					    g_ptr_array_index(arr, i),
					    safe) == 0) {
					dup = true;
					break;
				}
			}
			if (!dup)
				g_ptr_array_add(arr, safe);
			else
				g_free(safe);
		}
		g_free(url);
		if (pos == start)
			++pos;
	}
	if (arr->len == 0) {
		g_ptr_array_unref(arr);
		return NULL;
	}
	*out_count = (int)arr->len;
	return (char **)g_ptr_array_free(arr, FALSE);
}

char **importer_expand_playlist(const char *url, int *out_count)
{
	GPtrArray *arr = g_ptr_array_new();
	const char *bv;

	*out_count = 0;
	if (!url || !*url || !host_supported(url)) {
		g_ptr_array_unref(arr);
		return NULL;
	}
	bv = strstr(url, "BV1");
	if (bv && !strstr(url, "?p=") && !strstr(url, "&p=")) {
		char bvid[24];
		size_t blen = 0;

		while (blen < 12 && g_ascii_isalnum(bv[blen])) {
			bvid[blen] = bv[blen];
			++blen;
		}
		bvid[blen] = '\0';
		if (blen == 12) {
			char *api = g_strdup_printf(
				"https://api.bilibili.com/x/player/pagelist?bvid=%s",
				bvid);
			const char *argv[] = {
				"curl", "-fsSL", "--max-redirs", "0",
				"--max-time", "8", "-A", BILI_UA, api, NULL,
			};
			char *out = NULL;
			char *err = NULL;

			if (run_command(argv, &out, &err) && out) {
				const char *q = out;
				int pages = 0;
				int i;

				while ((q = strstr(q, "\"cid\":")) != NULL) {
					++pages;
					q += 6;
				}
				if (pages > 1) {
					if (pages > 30)
						pages = 30;
					for (i = 0; i < pages; ++i)
						g_ptr_array_add(
							arr,
							g_strdup_printf(
								"https://www.bilibili.com/video/%s?p=%d",
								bvid, i + 1));
				}
			}
			g_free(out);
			g_free(err);
			g_free(api);
		}
	} else if (strstr(url, "list=") &&
		   (strstr(url, "youtube.com") || strstr(url, "youtu.be"))) {
		const char *argv[] = {
			"yt-dlp", "--flat-playlist", "--playlist-end", "30",
			"--print", "webpage_url", "--no-warnings", "--", url,
			NULL,
		};
		char *out = NULL;
		char *err = NULL;

		if (run_command(argv, &out, &err) && out) {
			gchar **lines = g_strsplit(out, "\n", -1);
			guint i;

			for (i = 0; lines[i] && arr->len < 30; ++i) {
				char *s = g_strstrip(lines[i]);

				if (*s && host_supported(s))
					g_ptr_array_add(arr, normalize_https(s));
			}
			g_strfreev(lines);
		}
		g_free(out);
		g_free(err);
	}
	if (arr->len <= 1) {
		guint i;

		for (i = 0; i < arr->len; ++i)
			g_free(g_ptr_array_index(arr, i));
		g_ptr_array_unref(arr);
		return NULL;
	}
	*out_count = (int)arr->len;
	return (char **)g_ptr_array_free(arr, FALSE);
}

void importer_free_urls(char **urls, int count)
{
	int i;

	if (!urls)
		return;
	for (i = 0; i < count; ++i)
		g_free(urls[i]);
	g_free(urls);
}

static bool is_short_link(const char *url)
{
	GUri *uri = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
	const char *host;
	bool hit = false;

	if (!uri)
		return false;
	host = g_uri_get_host(uri);
	if (host) {
		hit = g_ascii_strcasecmp(host, "b23.tv") == 0 ||
		      g_ascii_strcasecmp(host, "v.douyin.com") == 0 ||
		      g_ascii_strcasecmp(host, "v.kuaishou.com") == 0 ||
		      g_ascii_strcasecmp(host, "vm.tiktok.com") == 0 ||
		      g_ascii_strcasecmp(host, "vt.tiktok.com") == 0;
	}
	g_uri_unref(uri);
	return hit;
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

/* 逐跳解析短链并校验证书与白名单主机，防中间跳 SSRF */
static void resolve_short_link(struct import_job *job)
{
	int hop;

	if (!is_short_link(job->url))
		return;
	for (hop = 0; hop < 5; ++hop) {
		const char *argv[] = {
			"curl", "-sS", "--proto", "=http,https",
			"--max-redirs", "0", "-o", "/dev/null",
			"-w", "%{redirect_url}", "--max-time", "10",
			"-A", MOBILE_UA, "--", job->url, NULL,
		};
		char *out = NULL;
		char *err = NULL;
		bool moved = false;

		if (run_is_cancelled())
			return;
		if (run_command_cancelable(argv, &out, &err) && out && *out) {
			g_strstrip(out);
			if (*out && host_supported(out)) {
				g_free(job->url);
				job->url = normalize_https(out);
				moved = true;
			}
		}
		g_free(out);
		g_free(err);
		if (!moved)
			break;
	}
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

/* ---------- 轻量 JSON 提取与通用安全下载 ---------- */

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

static const char *decode_json_str(const char *q, char *out, size_t cap)
{
	const char *p = q;
	GString *g;

	if (!p || *p != '"' || !out || cap == 0)
		return NULL;
	g = g_string_new(NULL);
	++p;
	while (*p && *p != '"') {
		if (*p != '\\') {
			g_string_append_c(g, *p++);
			continue;
		}
		++p;
		if (!*p) {
			g_string_free(g, TRUE);
			return NULL;
		}
		if (*p == '"' || *p == '\\' || *p == '/') {
			g_string_append_c(g, *p++);
		} else if (*p == 'n' || *p == 'r' || *p == 't') {
			g_string_append_c(g, ' ');
			++p;
		} else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
			int a = hex_val(p[1]), b = hex_val(p[2]);
			int c = hex_val(p[3]), d = hex_val(p[4]);

			if (a >= 0 && b >= 0 && c >= 0 && d >= 0) {
				gunichar cp = (gunichar)((a << 12) | (b << 8) |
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
						gunichar lo = (gunichar)(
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
				if (g_unichar_validate(cp))
					g_string_append_unichar(g, cp);
			}
			p += 5;
		} else {
			++p;
		}
	}
	g_strlcpy(out, g->str, cap);
	g_string_free(g, TRUE);
	return *p == '"' ? p + 1 : NULL;
}

static bool json_find_str(const char *s, const char *end, const char *key,
			  char *out, size_t cap)
{
	char needle[64];
	size_t nlen;
	const char *p = s;

	g_snprintf(needle, sizeof(needle), "\"%s\"", key);
	nlen = strlen(needle);
	while (p && p < end) {
		const char *hit = strstr(p, needle);

		if (!hit || hit >= end)
			return false;
		p = hit + nlen;
		while (p < end && g_ascii_isspace(*p))
			++p;
		if (p >= end || *p != ':')
			continue;
		++p;
		while (p < end && g_ascii_isspace(*p))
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

	g_snprintf(needle, sizeof(needle), "\"%s\"", key);
	nlen = strlen(needle);
	while (p && p < end) {
		const char *hit = strstr(p, needle);
		char *ep = NULL;

		if (!hit || hit >= end)
			return false;
		p = hit + nlen;
		while (p < end && g_ascii_isspace(*p))
			++p;
		if (p >= end || *p != ':')
			continue;
		++p;
		while (p < end && g_ascii_isspace(*p))
			++p;
		if (p < end && (*p == '-' || g_ascii_isdigit(*p))) {
			long long val = strtoll(p, &ep, 10);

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

static bool safe_https_url(const char *raw, char *out, size_t cap)
{
	char *norm = normalize_https(raw);
	bool ok = false;

	if (norm && is_public_https_url(norm, true, NULL, 0) &&
	    g_strlcpy(out, norm, cap) < cap)
		ok = true;
	g_free(norm);
	return ok;
}

static bool curl_fetch_text(const char *url, const char *ua, const char *ref,
			    const char *cookies, char **out_text)
{
	char safe[2048];
	struct http_opts opts = {
		.ua = ua ? ua : BILI_UA,
		.referer = ref,
		.cookies = cookies,
		.cookie_domain = "bilibili.com",
		.max_bytes = 4U * 1024U * 1024U,
		.max_hops = 5,
		.timeout_sec = 14,
		.cancelable = true,
		.show_progress = false,
		.compressed = true,
	};

	if (!safe_https_url(url, safe, sizeof(safe)))
		return false;
	return http_fetch_text(safe, &opts, out_text);
}

static void on_curl_prog_line(const char *line, void *data)
{
	struct import_job *job = data;
	const char *pct_pos = strchr(line, '%');
	const char *num;
	double pct = 0.0;
	double frac;
	char *text;

	if (!pct_pos || pct_pos == line)
		return;
	num = pct_pos;
	while (num > line && (g_ascii_isdigit(num[-1]) || num[-1] == '.'))
		--num;
	if (!parse_percent(num, &pct))
		return;
	if (pct < 0.0)
		pct = 0.0;
	if (pct > 100.0)
		pct = 100.0;
	frac = 0.14 + 0.72 * (pct / 100.0);
	text = g_strdup_printf("下载音频 %.1f%%", pct);
	post_progress(job, frac, text);
	g_free(text);
}

static bool curl_download_stream(struct import_job *job, const char *url,
				 const char *dst_path, const char *ua,
				 const char *ref, const char *cookies)
{
	char safe[2048];
	struct http_opts opts = {
		.ua = ua ? ua : BILI_UA,
		.referer = ref,
		.cookies = cookies,
		.cookie_domain = "bilibili.com",
		.max_bytes = 200U * 1024U * 1024U,
		.max_hops = 5,
		.timeout_sec = 180,
		.cancelable = true,
		.show_progress = true,
		.compressed = false,
	};

	if (!safe_https_url(url, safe, sizeof(safe)))
		return false;
	if (!http_download_file(safe, dst_path, &opts, on_curl_prog_line, job))
		return false;
	if (!is_valid_media_file(dst_path)) {
		if (!run_is_cancelled())
			g_unlink(dst_path);
		return false;
	}
	return true;
}

static void download_cover_best_effort(const char *raw_url,
				       const char *job_dir,
				       const char *ua, const char *ref)
{
	char pic_url[2048] = { 0 };
	char *cpath;
	struct http_opts opts = {
		.ua = ua ? ua : BILI_UA,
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

	if (!raw_url || !*raw_url ||
	    !safe_https_url(raw_url, pic_url, sizeof(pic_url)))
		return;
	cpath = g_build_filename(job_dir, "cover.jpg", NULL);
	if (!http_download_file(pic_url, cpath, &opts, NULL, NULL) ||
	    !is_safe_image_file(cpath))
		g_unlink(cpath);
	g_free(cpath);
}

/* ---------- 1. B 站原生直连快路径（音轨 + 封面 + 可选 CC 字幕） ---------- */

static bool extract_bvid_and_page(const char *url, char bvid[16], int *page_out)
{
	GUri *uri = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
	const char *host;
	const char *path;
	const char *v;
	const char *pq;
	int i;
	bool ok = false;

	if (!uri)
		return false;
	host = g_uri_get_host(uri);
	path = g_uri_get_path(uri);
	if (!host || !path || !host_matches_domain(host, "bilibili.com"))
		goto out;
	v = strstr(path, "/video/BV");
	if (!v)
		goto out;
	v += 7;
	for (i = 0; i < 12; ++i) {
		if (!g_ascii_isalnum(v[i]))
			goto out;
		bvid[i] = v[i];
	}
	bvid[12] = '\0';
	*page_out = 1;
	pq = strstr(url, "?p=");
	if (!pq)
		pq = strstr(url, "&p=");
	if (pq) {
		int p = atoi(pq + 3);

		if (p > 1)
			*page_out = p;
	}
	ok = true;
out:
	g_uri_unref(uri);
	return ok;
}

#define BILI_CAND_MAX	8

struct url_cand_list {
	char	*urls[BILI_CAND_MAX];
	int	count;
};

static void cand_list_free(struct url_cand_list *list)
{
	int i;

	if (!list)
		return;
	for (i = 0; i < list->count; ++i) {
		g_free(list->urls[i]);
		list->urls[i] = NULL;
	}
	list->count = 0;
}

static bool is_pcdn_url(const char *url)
{
	char host[256];

	if (!is_public_https_url(url, false, host, sizeof(host)))
		return false;
	return host_matches_domain(host, "mcdn.bilivideo.cn") ||
	       host_matches_domain(host, "mcdn.bilivideo.com") ||
	       host_matches_domain(host, "szbdyd.com");
}

static void cand_list_add_unique(struct url_cand_list *list, const char *raw)
{
	char safe[2048];
	int i;

	if (!list || list->count >= BILI_CAND_MAX || !raw || !*raw)
		return;
	if (!safe_https_url(raw, safe, sizeof(safe)))
		return;
	for (i = 0; i < list->count; ++i) {
		if (strcmp(list->urls[i], safe) == 0)
			return;
	}
	list->urls[list->count++] = g_strdup(safe);
}

static void extract_json_str_array(const char *s, const char *end,
				   const char *key, struct url_cand_list *out)
{
	char needle[64];
	const char *hit;
	const char *arr;
	const char *aend;
	const char *p;

	g_snprintf(needle, sizeof(needle), "\"%s\"", key);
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
			cand_list_add_unique(out, item);
		p = next;
	}
}

static void collect_bili_stream_urls(const char *obj, const char *oend,
				     struct url_cand_list *out)
{
	struct url_cand_list raw = { 0 };
	char base[2048] = { 0 };
	int i;

	if (json_find_str(obj, oend, "baseUrl", base, sizeof(base)) ||
	    json_find_str(obj, oend, "base_url", base, sizeof(base)))
		cand_list_add_unique(&raw, base);
	extract_json_str_array(obj, oend, "backupUrl", &raw);
	extract_json_str_array(obj, oend, "backup_url", &raw);

	/* 官方 CDN 优先，PCDN（mcdn.bilivideo.cn）作为兜底 */
	for (i = 0; i < raw.count && out->count < BILI_CAND_MAX; ++i) {
		if (!is_pcdn_url(raw.urls[i]))
			cand_list_add_unique(out, raw.urls[i]);
	}
	for (i = 0; i < raw.count && out->count < BILI_CAND_MAX; ++i) {
		if (is_pcdn_url(raw.urls[i]))
			cand_list_add_unique(out, raw.urls[i]);
	}
	cand_list_free(&raw);
}

static bool pick_bili_audio_urls(const char *play_json, int target_kbps,
				 struct url_cand_list *out)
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

static bool extract_first_bili_sub_url(const char *json, char *out_url,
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
				     const char *job_dir,
				     const char *cookies,
				     char **out_media, char **out_name,
				     char **out_bili_sub_json)
{
	char bvid[16] = { 0 };
	char api_url[512];
	struct url_cand_list audio_urls = { 0 };
	char sub_url[1024] = { 0 };
	char title[512] = { 0 };
	char pic_raw[2048] = { 0 };
	char *view_json = NULL;
	char *play_json = NULL;
	char *p2_json = NULL;
	char *m4s_path = NULL;
	int page = 1;
	int ui;
	int64_t code = -1;
	int64_t cid = 0;
	bool downloaded = false;
	bool ok = false;

	if (!extract_bvid_and_page(job->url, bvid, &page))
		return false;

	post_progress(job, 0.06, "极速解析 B 站音轨");
	g_snprintf(api_url, sizeof(api_url),
		   "https://api.bilibili.com/x/web-interface/view?bvid=%s",
		   bvid);
	if (!curl_fetch_text(api_url, BILI_UA, BILI_REF, cookies, &view_json) ||
	    run_is_cancelled())
		goto out;
	{
		const char *vend = view_json + strlen(view_json);

		if (!json_find_i64(view_json, vend, "code", &code) || code != 0)
			goto out;
		if (!json_find_str(view_json, vend, "title", title,
				   sizeof(title)) || !title[0])
			goto out;
		json_find_str(view_json, vend, "pic", pic_raw, sizeof(pic_raw));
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

	g_snprintf(api_url, sizeof(api_url),
		   "https://api.bilibili.com/x/player/playurl"
		   "?bvid=%s&cid=%lld&fnval=16&fnver=0&fourk=1",
		   bvid, (long long)cid);
	if (!curl_fetch_text(api_url, BILI_UA, BILI_REF, cookies, &play_json) ||
	    run_is_cancelled())
		goto out;
	if (!pick_bili_audio_urls(play_json, audio_opt_get_bitrate(),
				  &audio_urls))
		goto out;

	m4s_path = g_build_filename(job_dir, "bili_audio.m4s", NULL);
	for (ui = 0; ui < audio_urls.count; ++ui) {
		if (run_is_cancelled())
			goto out;
		if (curl_download_stream(job, audio_urls.urls[ui], m4s_path,
					 BILI_UA, BILI_REF, cookies)) {
			downloaded = true;
			break;
		}
	}
	if (!downloaded || run_is_cancelled())
		goto out;

	download_cover_best_effort(pic_raw, job_dir, BILI_UA, BILI_REF);

	if (out_bili_sub_json && job->start_sec <= 0.0 && !run_is_cancelled()) {
		if (!extract_first_bili_sub_url(view_json, sub_url,
						sizeof(sub_url))) {
			g_snprintf(api_url, sizeof(api_url),
				   "https://api.bilibili.com/x/player/v2"
				   "?bvid=%s&cid=%lld",
				   bvid, (long long)cid);
			if (curl_fetch_text(api_url, BILI_UA, BILI_REF, cookies,
					    &p2_json))
				extract_first_bili_sub_url(p2_json, sub_url,
							   sizeof(sub_url));
		}
		if (sub_url[0]) {
			char *sj = NULL;

			if (curl_fetch_text(sub_url, BILI_UA, BILI_REF, NULL,
					    &sj))
				*out_bili_sub_json = sj;
			else
				g_free(sj);
		}
	}

	*out_media = m4s_path;
	m4s_path = NULL;
	*out_name = sanitize_filename(title);
	if (!*out_name || !**out_name) {
		g_free(*out_name);
		*out_name = g_strdup(bvid);
	}
	ok = true;
out:
	if (!ok && !run_is_cancelled() && m4s_path)
		g_unlink(m4s_path);
	cand_list_free(&audio_urls);
	g_free(m4s_path);
	g_free(p2_json);
	g_free(play_json);
	g_free(view_json);
	return ok;
}

/* ---------- 2. 抖音原生免 Cookies 直连快路径 ---------- */

static bool extract_douyin_id(const char *url, char id_out[32])
{
	GUri *uri = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
	const char *host;
	const char *p = NULL;
	size_t n = 0;
	bool ok = false;

	if (!uri)
		return false;
	host = g_uri_get_host(uri);
	if (!host || (!host_matches(host, strlen(host), "douyin.com") &&
		      !host_matches(host, strlen(host), "iesdouyin.com")))
		goto out;
	if ((p = strstr(url, "/video/")) != NULL)
		p += 7;
	else if ((p = strstr(url, "/note/")) != NULL)
		p += 6;
	else if ((p = strstr(url, "modal_id=")) != NULL)
		p += 9;
	else
		goto out;
	while (g_ascii_isdigit(p[n]) && n < 30) {
		id_out[n] = p[n];
		++n;
	}
	id_out[n] = '\0';
	ok = n >= 10;
out:
	g_uri_unref(uri);
	return ok;
}

static bool extract_first_array_str(const char *s, const char *end,
				    const char *key, char *out, size_t cap)
{
	char needle[64];
	const char *hit;
	const char *arr;
	const char *aend;
	const char *q;

	g_snprintf(needle, sizeof(needle), "\"%s\"", key);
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
				   const char *job_dir,
				   char **out_media, char **out_name)
{
	char dy_id[32] = { 0 };
	char page_url[256];
	struct url_cand_list raw_urls = { 0 };
	struct url_cand_list media_urls = { 0 };
	char pic_u8[2048] = { 0 };
	char desc_u8[512] = { 0 };
	char *html = NULL;
	char *mp4_path = NULL;
	const char *rd;
	const char *obj;
	const char *oend;
	const char *pa;
	const char *cov;
	int ui;
	bool downloaded = false;
	bool ok = false;

	if (!extract_douyin_id(job->url, dy_id))
		return false;
	post_progress(job, 0.08, "解析抖音视频流");
	g_snprintf(page_url, sizeof(page_url),
		   "https://www.iesdouyin.com/share/video/%s/", dy_id);
	if (!curl_fetch_text(page_url, MOBILE_UA, DY_REF, NULL, &html) ||
	    run_is_cancelled())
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
		char fixed_u8[2048] = { 0 };
		const char *wm = strstr(raw_urls.urls[ui], "/playwm/");

		if (wm) {
			size_t pre = (size_t)(wm - raw_urls.urls[ui]);

			g_snprintf(fixed_u8, sizeof(fixed_u8), "%.*s/play/%s",
				   (int)pre, raw_urls.urls[ui], wm + 8);
		} else {
			g_strlcpy(fixed_u8, raw_urls.urls[ui],
				  sizeof(fixed_u8));
		}
		cand_list_add_unique(&media_urls, fixed_u8);
	}
	if (media_urls.count == 0)
		goto out;

	json_find_str(obj, oend, "desc", desc_u8, sizeof(desc_u8));
	clean_social_title(desc_u8);
	cov = strstr(obj, "\"cover\"");
	if (cov && cov < oend)
		extract_first_array_str(cov, oend, "url_list", pic_u8,
					sizeof(pic_u8));

	mp4_path = g_build_filename(job_dir, "dy_video.mp4", NULL);
	for (ui = 0; ui < media_urls.count; ++ui) {
		if (run_is_cancelled())
			goto out;
		if (curl_download_stream(job, media_urls.urls[ui], mp4_path,
					 MOBILE_UA, DY_REF, NULL)) {
			downloaded = true;
			break;
		}
	}
	if (!downloaded || run_is_cancelled())
		goto out;

	download_cover_best_effort(pic_u8, job_dir, MOBILE_UA, DY_REF);

	*out_media = mp4_path;
	mp4_path = NULL;
	*out_name = sanitize_filename(desc_u8);
	if (!*out_name || !**out_name) {
		g_free(*out_name);
		*out_name = g_strdup_printf("抖音_%s", dy_id);
	}
	ok = true;
out:
	if (!ok && !run_is_cancelled() && mp4_path)
		g_unlink(mp4_path);
	cand_list_free(&media_urls);
	cand_list_free(&raw_urls);
	g_free(mp4_path);
	g_free(html);
	return ok;
}

/* ---------- 3. 快手原生免 Cookies 直连快路径 ---------- */

static bool extract_kuaishou_id(const char *url, char id_out[64])
{
	GUri *uri = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
	const char *host;
	const char *p = NULL;
	size_t n = 0;
	bool ok = false;

	if (!uri)
		return false;
	host = g_uri_get_host(uri);
	if (!host || (!host_matches(host, strlen(host), "kuaishou.com") &&
		      !host_matches(host, strlen(host), "gifshow.com") &&
		      !host_matches(host, strlen(host), "chenzhongtech.com") &&
		      !host_matches(host, strlen(host), "chenzhongtv.com") &&
		      !host_matches(host, strlen(host), "kwai.com")))
		goto out;
	if ((p = strstr(url, "/short-video/")) != NULL)
		p += 13;
	else if ((p = strstr(url, "/fw/photo/")) != NULL)
		p += 10;
	else if ((p = strstr(url, "photoId=")) != NULL)
		p += 8;
	else
		goto out;
	while (p[n] && n < 60 &&
	       (g_ascii_isalnum(p[n]) || p[n] == '_' || p[n] == '-')) {
		id_out[n] = p[n];
		++n;
	}
	id_out[n] = '\0';
	ok = n >= 6;
out:
	g_uri_unref(uri);
	return ok;
}

static bool try_kuaishou_fast_import(struct import_job *job,
				     const char *job_dir,
				     char **out_media, char **out_name)
{
	char ks_id[64] = { 0 };
	char page_url[256];
	char mv_u8[2048] = { 0 };
	struct url_cand_list media_urls = { 0 };
	char pic_u8[2048] = { 0 };
	char cap_u8[512] = { 0 };
	char *html = NULL;
	char *mp4_path = NULL;
	const char *hend;
	const char *mv;
	const char *cv;
	int ui;
	bool downloaded = false;
	bool ok = false;

	if (!extract_kuaishou_id(job->url, ks_id))
		return false;
	post_progress(job, 0.08, "解析快手视频流");
	g_snprintf(page_url, sizeof(page_url),
		   "https://m.gifshow.com/fw/photo/%s", ks_id);
	if (!curl_fetch_text(page_url, MOBILE_UA, KS_REF, NULL, &html) ||
	    run_is_cancelled())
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
				cand_list_add_unique(&media_urls, mv_u8);
			p = oend + 1;
		}
	}
	mv_u8[0] = '\0';
	if (json_find_str(html, hend, "photoUrl", mv_u8, sizeof(mv_u8)) &&
	    mv_u8[0])
		cand_list_add_unique(&media_urls, mv_u8);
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

	mp4_path = g_build_filename(job_dir, "ks_video.mp4", NULL);
	for (ui = 0; ui < media_urls.count; ++ui) {
		if (run_is_cancelled())
			goto out;
		if (curl_download_stream(job, media_urls.urls[ui], mp4_path,
					 MOBILE_UA, KS_REF, NULL)) {
			downloaded = true;
			break;
		}
	}
	if (!downloaded || run_is_cancelled())
		goto out;

	download_cover_best_effort(pic_u8, job_dir, MOBILE_UA, KS_REF);

	*out_media = mp4_path;
	mp4_path = NULL;
	*out_name = sanitize_filename(cap_u8);
	if (!*out_name || !**out_name) {
		g_free(*out_name);
		*out_name = g_strdup_printf("快手_%s", ks_id);
	}
	ok = true;
out:
	if (!ok && !run_is_cancelled() && mp4_path)
		g_unlink(mp4_path);
	cand_list_free(&media_urls);
	g_free(mp4_path);
	g_free(html);
	return ok;
}

/* ---------- 4. yt-dlp 通用链路（YouTube / TikTok / 番剧 / 受限链接） ---------- */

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
		frac = 0.08 + 0.74 * (pct / 100.0);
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

static void attach_work_extras(const char *work_dir, const char *track_fname,
			       bool want_lyrics)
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
		if (want_lyrics && !got_sub && has_ext_in(name, sub_exts))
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
		GStatBuf st;

		if (g_lstat(p, &st) == 0 && S_ISDIR(st.st_mode))
			cleanup_dir_tree(p);
		else
			g_unlink(p);
		g_free(p);
	}
	g_dir_close(d);
	g_rmdir(dir);
}

static bool path_is_inside_dir(const char *base_dir, const char *target_path)
{
	char *rbase = realpath(base_dir, NULL);
	char *rtgt = realpath(target_path, NULL);
	size_t blen;
	bool ok = false;

	if (rbase && rtgt) {
		blen = strlen(rbase);
		ok = strncmp(rtgt, rbase, blen) == 0 &&
		     (rtgt[blen] == '/' || (blen > 0 && rbase[blen - 1] == '/'));
	}
	free(rbase);
	free(rtgt);
	return ok;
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
	char *job_tmpl = g_build_filename(root_work, "imp_XXXXXX", NULL);
	char *job_dir = g_mkdtemp_full(job_tmpl, 0700);
	char *tmpl = NULL;
	char *pathfile = NULL;
	char *cookies = cookies_path();
	const char *argv[48];
	char *tail = NULL;
	char *content = NULL;
	char *media = NULL;
	char *name = NULL;
	char *bili_sub_json = NULL;
	char *adir = NULL;
	char *dst = NULL;
	char *enc_err = NULL;
	int n = 0;
	bool used_fast = false;
	bool fast_remux = false;
	bool keep_residual = false;
	bool ok = false;

	if (!job_dir) {
		job->message = g_strdup("无法创建临时工作目录");
		goto out;
	}
	tmpl = g_build_filename(job_dir, "%(title).60s [%(id)s].%(ext)s", NULL);
	pathfile = g_build_filename(job_dir, "out.path", NULL);

	if (!host_supported(job->url)) {
		job->message = g_strdup("不受支持或不安全的视频链接");
		goto out;
	}
	post_progress(job, 0.02, "解析链接");
	resolve_short_link(job);
	if (run_is_cancelled()) {
		keep_residual = true;
		job->message = g_strdup("已取消导入");
		goto out;
	}
	if (!host_supported(job->url)) {
		job->message = g_strdup("短链重定向目标不受支持");
		goto out;
	}

	used_fast = try_bilibili_fast_import(job, job_dir, cookies,
					     &media, &name, &bili_sub_json);
	if (!used_fast && !run_is_cancelled())
		used_fast = try_douyin_fast_import(job, job_dir,
						   &media, &name);
	if (!used_fast && !run_is_cancelled())
		used_fast = try_kuaishou_fast_import(job, job_dir,
						     &media, &name);
	if (run_is_cancelled()) {
		keep_residual = true;
		job->message = g_strdup("已取消导入");
		goto out;
	}
	if (used_fast) {
		fast_remux = true;
	} else {
ytdlp_fallback:
		n = 0;
		argv[n++] = "yt-dlp";
		argv[n++] = "--no-playlist";
		argv[n++] = "--newline";
		argv[n++] = "--no-colors";
		argv[n++] = "--no-warnings";
		argv[n++] = "--no-check-formats";
		argv[n++] = "--concurrent-fragments";
		argv[n++] = "4";
		argv[n++] = "--extractor-retries";
		argv[n++] = "1";
		argv[n++] = "--fragment-retries";
		argv[n++] = "2";
		argv[n++] = "--socket-timeout";
		argv[n++] = "15";
		argv[n++] = "-f";
		argv[n++] = "ba[ext=m4a]/ba/bv*+ba/b";
		argv[n++] = "--write-thumbnail";
		argv[n++] = "--convert-thumbnails";
		argv[n++] = "jpg";
		argv[n++] = "--write-subs";
		argv[n++] = "--sub-langs";
		argv[n++] = "zh-Hans,zh-CN,zh,ja,en,ko";
		argv[n++] = "--sub-format";
		argv[n++] = "vtt/srt/best";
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

		g_clear_pointer(&tail, g_free);
		g_clear_pointer(&content, g_free);
		g_clear_pointer(&media, g_free);
		g_clear_pointer(&name, g_free);
		g_unlink(pathfile);
		{
			int attempt;
			bool run_ok = false;

			for (attempt = 0; attempt < 2; ++attempt) {
				g_clear_pointer(&tail, g_free);
				g_unlink(pathfile);
				run_ok = run_streamed(argv, on_ytdlp_line, job,
						      &tail);
				if (run_ok || run_is_cancelled() ||
				    g_file_test(pathfile,
						G_FILE_TEST_IS_REGULAR))
					break;
				if (!tail || !strstr(tail, "403"))
					break;
				post_progress(job, 0.10,
					      "节点返回 403，正在重试");
			}
			if (!run_ok &&
			    (run_is_cancelled() ||
			     !g_file_test(pathfile, G_FILE_TEST_IS_REGULAR))) {
				if (run_is_cancelled()) {
					keep_residual = true;
					job->message = g_strdup("已取消导入");
				} else {
					job->message = error_message("下载失败",
								     tail);
				}
				goto out;
			}
		}
		if (run_is_cancelled()) {
			keep_residual = true;
			job->message = g_strdup("已取消导入");
			goto out;
		}
		if (!read_file_bounded(pathfile, 65536, &content, NULL)) {
			job->message = g_strdup("下载完成，但未能获取媒体路径");
			goto out;
		}
		media = last_line(content);
		if (!g_file_test(media, G_FILE_TEST_IS_REGULAR) ||
		    !path_is_inside_dir(job_dir, media)) {
			job->message = g_strdup("下载完成，但未找到合法媒体文件");
			goto out;
		}
		name = track_name_from_file(media);
		{
			const char *dot = strrchr(media, '.');

			fast_remux = dot && (g_ascii_strcasecmp(dot, ".m4a") == 0 ||
					     g_ascii_strcasecmp(dot, ".m4s") == 0 ||
					     g_ascii_strcasecmp(dot, ".mp4") == 0);
		}
	}

	g_clear_pointer(&adir, g_free);
	g_clear_pointer(&dst, g_free);
	g_clear_pointer(&enc_err, g_free);
	adir = audio_dir();
	dst = unique_m4a_dst(adir, name);
	post_progress(job, 0.88,
		      fast_remux && job->start_sec < 0.0 && job->end_sec < 0.0
			? "快速封装 M4A" : "优化音频体积");
	if (fast_remux && job->start_sec < 0.0 && job->end_sec < 0.0 &&
	    audio_opt_remux_m4a(media, dst, NULL)) {
		/* 毫秒级无损封装成功 */
	} else if (!audio_opt_encode_m4a(media, dst, job->start_sec,
					 job->end_sec, &enc_err)) {
		g_unlink(dst);
		if (used_fast && !run_is_cancelled()) {
			/* 快路径媒体异常时自动回退至 yt-dlp */
			if (media)
				g_unlink(media);
			g_clear_pointer(&bili_sub_json, g_free);
			used_fast = false;
			post_progress(job, 0.12, "切换备用解析链路");
			goto ytdlp_fallback;
		}
		if (run_is_cancelled()) {
			keep_residual = true;
			job->message = g_strdup("已取消导入");
		} else {
			job->message = error_message("音频转码失败", enc_err);
		}
		goto out;
	}
	if (run_is_cancelled()) {
		keep_residual = true;
		g_unlink(dst);
		job->message = g_strdup("已取消导入");
		goto out;
	}
	audio_opt_mark_current(dst);
	{
		char *fname = g_path_get_basename(dst);

		lyrics_set_source(fname, job->url);
		attach_work_extras(job_dir, fname, job->start_sec <= 0.0);
		if (bili_sub_json)
			lyrics_convert_bili_json_to_lrc(bili_sub_json, fname,
							false);
		g_free(fname);
	}
	job->audio_path = dst;
	dst = NULL;
	job->message = g_strdup_printf("已导入: %s", name);
	ok = true;
out:
	if (job_dir && !keep_residual)
		cleanup_dir_tree(job_dir);
	g_free(bili_sub_json);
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
	g_free(job_tmpl);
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

	run_cancel_reset();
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
