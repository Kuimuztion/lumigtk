/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 轻量灵活歌词引擎（零本地 AI 模型，对纯音乐/BGM 友好）：
 * - 解析标准 .lrc 时间轴歌词，支持多时间戳合并与排序
 * - 导入视频时可宽松转换平台自带 SRT/VTT 字幕（无字幕或纯音乐安静跳过）
 * - 支持用户手动导入/清除 .lrc，及按需通过 WinHTTP 查询 LRCLIB 公开同步歌词
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_lyrics.h"
#include "win_messages.h"

struct fetch_job {
	HWND	hwnd;
	wchar_t	track_fname[WIN_PATH_CAP];
	wchar_t	title[WIN_PATH_CAP];
};

bool win_lyrics_dir(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	n = _snwprintf(out, cap, L"%ls\\lyrics", base);
	if (n <= 0 || (size_t)n >= cap)
		return false;
	return win_ensure_dir(out);
}

static void extract_stem(const wchar_t *fname, wchar_t *stem, size_t cap)
{
	const wchar_t *dot;

	_snwprintf(stem, cap, L"%ls", fname ? fname : L"");
	stem[cap - 1] = L'\0';
	dot = wcsrchr(stem, L'.');
	if (dot && dot > stem)
		*(wchar_t *)dot = L'\0';
}

static bool managed_lrc_path(const wchar_t *track_fname, wchar_t *out,
			     size_t cap)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t stem[WIN_PATH_CAP];
	wchar_t safe[WIN_PATH_CAP];
	const wchar_t *s1;
	const wchar_t *s2;
	const wchar_t *base;
	int n;

	if (!track_fname || !*track_fname || !win_lyrics_dir(dir, WIN_PATH_CAP))
		return false;
	base = track_fname;
	s1 = wcsrchr(track_fname, L'\\');
	s2 = wcsrchr(track_fname, L'/');
	if (s1 && s1 + 1 > base)
		base = s1 + 1;
	if (s2 && s2 + 1 > base)
		base = s2 + 1;
	extract_stem(base, stem, WIN_PATH_CAP);
	win_sanitize_filename(stem, safe, WIN_PATH_CAP);
	if (!win_is_safe_basename(safe))
		return false;
	n = _snwprintf(out, cap, L"%ls\\%ls.lrc", dir, safe);
	return n > 0 && (size_t)n < cap;
}

void win_lyrics_free(struct win_lyrics_doc *doc)
{
	if (!doc)
		return;
	free(doc->lines);
	doc->lines = NULL;
	doc->count = 0;
	doc->cap = 0;
}

static void doc_push(struct win_lyrics_doc *doc, int64_t time_ms,
		     const wchar_t *text)
{
	struct win_lyric_line *ln;

	if (!text || !*text)
		return;
	if (doc->count >= doc->cap) {
		int ncap = doc->cap ? doc->cap * 2 : 64;
		struct win_lyric_line *nl = realloc(
			doc->lines, (size_t)ncap * sizeof(*nl));

		if (!nl)
			return;
		doc->lines = nl;
		doc->cap = ncap;
	}
	ln = &doc->lines[doc->count++];
	ln->time_ms = time_ms;
	_snwprintf(ln->text, 256, L"%ls", text);
	ln->text[255] = L'\0';
}

static int cmp_lyric_lines(const void *a, const void *b)
{
	const struct win_lyric_line *la = a;
	const struct win_lyric_line *lb = b;

	if (la->time_ms < lb->time_ms)
		return -1;
	if (la->time_ms > lb->time_ms)
		return 1;
	return 0;
}

static bool parse_lrc_tag(const char *s, int64_t *out_ms, const char **out_end)
{
	int min = 0;
	int sec = 0;
	int frac = 0;
	int fdigits = 0;
	const char *p = s;

	if (*p != '[')
		return false;
	++p;
	if (!isdigit((unsigned char)*p))
		return false;
	while (isdigit((unsigned char)*p)) {
		if (min > 99999)
			return false;
		min = min * 10 + (*p++ - '0');
	}
	if (*p != ':')
		return false;
	++p;
	if (!isdigit((unsigned char)*p))
		return false;
	while (isdigit((unsigned char)*p)) {
		if (sec > 999)
			return false;
		sec = sec * 10 + (*p++ - '0');
	}
	if (*p == '.' || *p == ':') {
		++p;
		while (isdigit((unsigned char)*p)) {
			if (fdigits < 3) {
				frac = frac * 10 + (*p - '0');
				++fdigits;
			}
			++p;
		}
	}
	if (*p != ']')
		return false;
	++p;
	if (fdigits == 1)
		frac *= 100;
	else if (fdigits == 2)
		frac *= 10;
	*out_ms = (int64_t)min * 60000LL + (int64_t)sec * 1000LL + frac;
	*out_end = p;
	return true;
}

static bool parse_lrc_file(const wchar_t *path, struct win_lyrics_doc *out)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;
	FILE *fp;
	char line[2048];
	bool first = true;

	if (!path || !GetFileAttributesExW(path, GetFileExInfoStandard, &fad) ||
	    (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
		return false;
	/* 限制单个歌词文件上限 4 MB，防异常超大文件导致高内存占用 */
	if (fad.nFileSizeHigh != 0 || fad.nFileSizeLow > 4U * 1024U * 1024U)
		return false;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return false;
	while (fgets(line, sizeof(line), fp)) {
		char *p = line;
		int64_t tags[16];
		int ntags = 0;
		size_t len;
		wchar_t *wt;
		int i;

		if (first && (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB &&
		    (unsigned char)p[2] == 0xBF)
			p += 3;
		first = false;

		len = strlen(p);
		while (len > 0 && (p[len - 1] == '\n' || p[len - 1] == '\r' ||
				   p[len - 1] == ' ' || p[len - 1] == '\t'))
			p[--len] = '\0';

		while (*p == '[' && ntags < 16) {
			int64_t ms = 0;
			const char *next = NULL;

			if (!parse_lrc_tag(p, &ms, &next))
				break;
			tags[ntags++] = ms;
			p = (char *)next;
		}
		if (ntags == 0)
			continue;
		while (*p == ' ' || *p == '\t')
			++p;
		if (!*p)
			continue;
		wt = win_utf8_to_wide(p);
		if (!wt)
			continue;
		for (i = 0; i < ntags; ++i)
			doc_push(out, tags[i], wt);
		free(wt);
	}
	fclose(fp);
	if (out->count < 2) {
		win_lyrics_free(out);
		return false;
	}
	qsort(out->lines, (size_t)out->count, sizeof(*out->lines),
	      cmp_lyric_lines);
	return true;
}

bool win_lyrics_load(const wchar_t *audio_path, const wchar_t *track_fname,
		     struct win_lyrics_doc *out)
{
	wchar_t lrc[WIN_PATH_CAP];

	if (!out)
		return false;
	win_lyrics_free(out);

	if (managed_lrc_path(track_fname, lrc, WIN_PATH_CAP) &&
	    win_is_regular_file(lrc) && parse_lrc_file(lrc, out))
		return true;

	/* 回退检查音频同目录同名 .lrc（支持用户直接放入音频目录） */
	if (audio_path && *audio_path) {
		wchar_t *dot;

		_snwprintf(lrc, WIN_PATH_CAP, L"%ls", audio_path);
		lrc[WIN_PATH_CAP - 1] = L'\0';
		dot = wcsrchr(lrc, L'.');
		if (dot && (size_t)(dot - lrc) + 5 < WIN_PATH_CAP) {
			wcscpy(dot, L".lrc");
			if (win_is_regular_file(lrc) &&
			    parse_lrc_file(lrc, out))
				return true;
		}
	}
	return false;
}

int win_lyrics_active_index(const struct win_lyrics_doc *doc, int64_t pos_ms)
{
	int lo = 0;
	int hi;
	int ans = -1;

	if (!doc || doc->count <= 0 || pos_ms < 0)
		return -1;
	hi = doc->count - 1;
	while (lo <= hi) {
		int mid = lo + (hi - lo) / 2;

		if (doc->lines[mid].time_ms <= pos_ms) {
			ans = mid;
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	return ans;
}

bool win_lyrics_import_lrc(const wchar_t *track_fname,
			   const wchar_t *src_lrc_path)
{
	struct win_lyrics_doc test = { 0 };
	wchar_t dst[WIN_PATH_CAP];

	if (!track_fname || !src_lrc_path || !*src_lrc_path)
		return false;
	if (!parse_lrc_file(src_lrc_path, &test))
		return false;
	win_lyrics_free(&test);
	if (!managed_lrc_path(track_fname, dst, WIN_PATH_CAP))
		return false;
	if (_wcsicmp(src_lrc_path, dst) == 0)
		return true;
	return CopyFileW(src_lrc_path, dst, FALSE) != FALSE;
}

bool win_lyrics_clear(const wchar_t *track_fname)
{
	wchar_t dst[WIN_PATH_CAP];

	if (!managed_lrc_path(track_fname, dst, WIN_PATH_CAP))
		return false;
	return DeleteFileW(dst) != FALSE;
}

void win_lyrics_on_rename(const wchar_t *old_fname, const wchar_t *new_fname)
{
	wchar_t old_lrc[WIN_PATH_CAP];
	wchar_t new_lrc[WIN_PATH_CAP];

	if (!managed_lrc_path(old_fname, old_lrc, WIN_PATH_CAP) ||
	    !managed_lrc_path(new_fname, new_lrc, WIN_PATH_CAP))
		return;
	if (_wcsicmp(old_lrc, new_lrc) == 0)
		return;
	if (win_is_regular_file(old_lrc))
		MoveFileExW(old_lrc, new_lrc, MOVEFILE_REPLACE_EXISTING);
}

void win_lyrics_on_delete(const wchar_t *track_fname)
{
	win_lyrics_clear(track_fname);
}

/* ---------- SRT / VTT 视频字幕宽松转 LRC ---------- */

static bool parse_srt_timestamp(const char *s, int64_t *out_ms)
{
	int a = 0;
	int b = 0;
	int c = 0;
	int ms = 0;

	if (sscanf(s, "%d:%d:%d,%d", &a, &b, &c, &ms) == 4 ||
	    sscanf(s, "%d:%d:%d.%d", &a, &b, &c, &ms) == 4) {
		if (a < 0 || b < 0 || c < 0 || ms < 0 || a > 999 || b > 59 ||
		    c > 59 || ms > 999)
			return false;
		*out_ms = ((int64_t)a * 3600LL + (int64_t)b * 60LL + c) *
			  1000LL + ms;
		return true;
	}
	if (sscanf(s, "%d:%d.%d", &b, &c, &ms) == 3 ||
	    sscanf(s, "%d:%d,%d", &b, &c, &ms) == 3) {
		if (b < 0 || c < 0 || ms < 0 || b > 999 || c > 59 || ms > 999)
			return false;
		*out_ms = ((int64_t)b * 60LL + c) * 1000LL + ms;
		return true;
	}
	return false;
}

static void strip_subtitle_markup(const char *src, char *dst, size_t cap)
{
	size_t o = 0;
	bool in_tag = false;
	bool in_brace = false;

	while (*src && o + 1 < cap) {
		if (*src == '<') {
			in_tag = true;
		} else if (*src == '>' && in_tag) {
			in_tag = false;
		} else if (*src == '{') {
			in_brace = true;
		} else if (*src == '}' && in_brace) {
			in_brace = false;
		} else if (!in_tag && !in_brace) {
			char ch = *src;

			if (ch == '\r' || ch == '\n')
				ch = ' ';
			dst[o++] = ch;
		}
		++src;
	}
	dst[o] = '\0';
}

bool win_lyrics_convert_srt_to_lrc(const wchar_t *srt_path,
				   const wchar_t *track_fname)
{
	FILE *in;
	FILE *out;
	wchar_t dst[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	char line[1024];
	int64_t cur_ms = -1;
	int written = 0;

	if (!srt_path || !track_fname || !managed_lrc_path(track_fname, dst,
							   WIN_PATH_CAP))
		return false;
	/* 若已有歌词则不覆盖 */
	if (win_is_regular_file(dst))
		return false;
	in = _wfopen(srt_path, L"rb");
	if (!in)
		return false;
	_snwprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", dst);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	out = _wfopen(tmp, L"wb");
	if (!out) {
		fclose(in);
		return false;
	}

	while (fgets(line, sizeof(line), in)) {
		size_t len = strlen(line);
		char *p = line;

		while (len > 0 && (p[len - 1] == '\n' || p[len - 1] == '\r'))
			p[--len] = '\0';
		if (strstr(p, "-->") != NULL) {
			parse_srt_timestamp(p, &cur_ms);
			continue;
		}
		if (!*p) {
			cur_ms = -1;
			continue;
		}
		if (cur_ms >= 0) {
			char clean[512];
			char *s;
			int min;
			int sec;
			int cs;

			strip_subtitle_markup(p, clean, sizeof(clean));
			s = clean;
			while (*s == ' ' || *s == '\t')
				++s;
			if (!*s || strlen(s) > 220)
				continue;
			min = (int)(cur_ms / 60000LL);
			sec = (int)((cur_ms % 60000LL) / 1000LL);
			cs = (int)((cur_ms % 1000LL) / 10LL);
			fprintf(out, "[%02d:%02d.%02d]%s\n", min, sec, cs, s);
			++written;
			cur_ms = -1;
		}
	}
	fclose(in);
	fclose(out);

	/* 少于 3 行有效时间轴时大概率不是完整歌词/可能为纯音乐水印，安静丢弃 */
	if (written < 3) {
		DeleteFileW(tmp);
		return false;
	}
	if (!MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING)) {
		DeleteFileW(tmp);
		return false;
	}
	return true;
}

/* ---------- 可选在线歌词轻量查询（LRCLIB 公开只读接口，零本地模型） ---------- */

static void clean_query_title(const wchar_t *src, wchar_t *dst, size_t cap)
{
	size_t o = 0;
	int depth = 0;
	size_t i;

	for (i = 0; src && src[i] && o + 1 < cap; ++i) {
		wchar_t c = src[i];

		if (c == L'(' || c == L'[' || c == L'【' || c == L'（' ||
		    c == L'「') {
			++depth;
			continue;
		}
		if (c == L')' || c == L']' || c == L'】' || c == L'）' ||
		    c == L'」') {
			if (depth > 0)
				--depth;
			continue;
		}
		if (depth > 0)
			continue;
		if (c == L'|')
			break;
		dst[o++] = c;
	}
	while (o > 0 && (dst[o - 1] == L' ' || dst[o - 1] == L'-'))
		--o;
	dst[o] = L'\0';
	if (o < 2 && src) {
		_snwprintf(dst, cap, L"%ls", src);
		dst[cap - 1] = L'\0';
	}
}

static void url_encode_utf8(const char *s, wchar_t *out, size_t cap)
{
	static const wchar_t hex[] = L"0123456789ABCDEF";
	size_t o = 0;

	while (s && *s && o + 4 < cap) {
		unsigned char c = (unsigned char)*s++;

		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		    (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		    c == '.' || c == '~') {
			out[o++] = (wchar_t)c;
		} else {
			out[o++] = L'%';
			out[o++] = hex[c >> 4];
			out[o++] = hex[c & 0x0F];
		}
	}
	out[o] = L'\0';
}

static bool extract_json_synced_lyrics(const char *json, char **out_lrc)
{
	const char *p = json;

	*out_lrc = NULL;
	while (p && (p = strstr(p, "\"syncedLyrics\"")) != NULL) {
		const char *q;
		char *buf;
		size_t cap = 4096;
		size_t len = 0;

		p += 14;
		while (*p && (*p == ' ' || *p == ':' || *p == '\t'))
			++p;
		if (strncmp(p, "null", 4) == 0)
			continue;
		if (*p != '"')
			continue;
		++p;
		buf = malloc(cap);
		if (!buf)
			return false;
		for (q = p; *q && *q != '"'; ++q) {
			if (len + 8 >= cap) {
				char *nb;

				cap *= 2;
				if (cap > 512 * 1024) {
					free(buf);
					return false;
				}
				nb = realloc(buf, cap);
				if (!nb) {
					free(buf);
					return false;
				}
				buf = nb;
			}
			if (*q == '\\' && q[1]) {
				++q;
				if (*q == 'n') {
					buf[len++] = '\n';
				} else if (*q == 'r') {
					buf[len++] = '\r';
				} else if (*q == 't') {
					buf[len++] = '\t';
				} else if (*q == 'u' && isxdigit((unsigned char)q[1]) &&
					   isxdigit((unsigned char)q[2]) &&
					   isxdigit((unsigned char)q[3]) &&
					   isxdigit((unsigned char)q[4])) {
					unsigned int cp = 0;
					char hex4[5] = { q[1], q[2], q[3], q[4], '\0' };

					cp = (unsigned int)strtoul(hex4, NULL, 16);
					q += 4;
					/* 跳过孤立 UTF-16 代理码点，避免写入非法 UTF-8 序列 */
					if (cp >= 0xD800 && cp <= 0xDFFF)
						continue;
					if (cp < 0x80) {
						buf[len++] = (char)cp;
					} else if (cp < 0x800) {
						buf[len++] = (char)(0xC0 | (cp >> 6));
						buf[len++] = (char)(0x80 | (cp & 0x3F));
					} else {
						buf[len++] = (char)(0xE0 | (cp >> 12));
						buf[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
						buf[len++] = (char)(0x80 | (cp & 0x3F));
					}
				} else {
					buf[len++] = *q;
				}
			} else {
				buf[len++] = *q;
			}
		}
		buf[len] = '\0';
		if (len >= 16 && strchr(buf, '[') && strchr(buf, ']')) {
			*out_lrc = buf;
			return true;
		}
		free(buf);
	}
	return false;
}

static char *http_get_lrclib(const wchar_t *query_title)
{
	char *u8 = win_wide_to_utf8(query_title);
	wchar_t enc[1024];
	wchar_t path[1200];
	HINTERNET h_sess = NULL;
	HINTERNET h_conn = NULL;
	HINTERNET h_req = NULL;
	char *body = NULL;
	size_t len = 0;
	size_t cap = 0;
	DWORD status = 0;
	DWORD status_sz = sizeof(status);

	if (!u8 || !*u8) {
		free(u8);
		return NULL;
	}
	url_encode_utf8(u8, enc, 1024);
	free(u8);
	_snwprintf(path, 1200, L"/api/search?q=%ls", enc);
	path[1199] = L'\0';

	h_sess = WinHttpOpen(L"LumiGTK/" WIN_APP_VERSION,
			     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
			     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!h_sess)
		return NULL;
	WinHttpSetTimeouts(h_sess, 6000, 6000, 8000, 8000);
	h_conn = WinHttpConnect(h_sess, L"lrclib.net",
				INTERNET_DEFAULT_HTTPS_PORT, 0);
	if (!h_conn)
		goto out;
	h_req = WinHttpOpenRequest(h_conn, L"GET", path, NULL,
				   WINHTTP_NO_REFERER,
				   WINHTTP_DEFAULT_ACCEPT_TYPES,
				   WINHTTP_FLAG_SECURE);
	if (!h_req)
		goto out;
	if (!WinHttpSendRequest(h_req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
				WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
	    !WinHttpReceiveResponse(h_req, NULL))
		goto out;
	if (!WinHttpQueryHeaders(h_req,
				 WINHTTP_QUERY_STATUS_CODE |
				 WINHTTP_QUERY_FLAG_NUMBER,
				 WINHTTP_HEADER_NAME_BY_INDEX, &status,
				 &status_sz, WINHTTP_NO_HEADER_INDEX) ||
	    status != 200)
		goto out;

	for (;;) {
		DWORD avail = 0;
		DWORD got = 0;
		char *nb;

		if (!WinHttpQueryDataAvailable(h_req, &avail) || avail == 0)
			break;
		if (len + avail + 1 > 512 * 1024)
			break;
		if (len + avail + 1 > cap) {
			size_t ncap = cap ? cap * 2 : 8192;

			while (ncap < len + avail + 1)
				ncap *= 2;
			nb = realloc(body, ncap);
			if (!nb) {
				free(body);
				body = NULL;
				goto out;
			}
			body = nb;
			cap = ncap;
		}
		if (!WinHttpReadData(h_req, body + len, avail, &got) ||
		    got == 0)
			break;
		len += got;
		body[len] = '\0';
	}

out:
	if (h_req)
		WinHttpCloseHandle(h_req);
	if (h_conn)
		WinHttpCloseHandle(h_conn);
	if (h_sess)
		WinHttpCloseHandle(h_sess);
	return body;
}

static DWORD WINAPI lyrics_fetch_worker(LPVOID arg)
{
	struct fetch_job *job = arg;
	struct win_lyrics_fetch_res *res = calloc(1, sizeof(*res));
	wchar_t query[WIN_PATH_CAP];
	wchar_t dst[WIN_PATH_CAP];
	char *json = NULL;
	char *lrc = NULL;
	bool ok = false;

	if (!res)
		goto out;
	_snwprintf(res->track_fname, WIN_PATH_CAP, L"%ls", job->track_fname);
	res->track_fname[WIN_PATH_CAP - 1] = L'\0';

	clean_query_title(job->title, query, WIN_PATH_CAP);
	json = http_get_lrclib(query);
	if (json && extract_json_synced_lyrics(json, &lrc) && lrc &&
	    managed_lrc_path(job->track_fname, dst, WIN_PATH_CAP)) {
		wchar_t tmp[WIN_PATH_CAP];
		FILE *fp;

		_snwprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", dst);
		tmp[WIN_PATH_CAP - 1] = L'\0';
		fp = _wfopen(tmp, L"wb");
		if (fp) {
			fwrite(lrc, 1, strlen(lrc), fp);
			fclose(fp);
			if (MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING))
				ok = true;
			else
				DeleteFileW(tmp);
		}
	}
	free(lrc);
	free(json);

	res->ok = ok;
	_snwprintf(res->message, 256, L"%ls",
		   ok ? L"已匹配到同步歌词"
		      : L"未匹配到在线歌词（纯音乐或小众曲目可手动导入 .lrc）");
	res->message[255] = L'\0';
	if (!PostMessageW(job->hwnd, WM_APP_LYRICS_FETCH_DONE,
			  (WPARAM)(ok ? 1 : 0), (LPARAM)res))
		free(res);
out:
	free(job);
	return 0;
}

bool win_lyrics_fetch_online_async(HWND hwnd, const wchar_t *track_fname,
				   const wchar_t *title)
{
	struct fetch_job *job;
	HANDLE th;

	if (!hwnd || !track_fname || !*track_fname || !title || !*title)
		return false;
	job = calloc(1, sizeof(*job));
	if (!job)
		return false;
	job->hwnd = hwnd;
	_snwprintf(job->track_fname, WIN_PATH_CAP, L"%ls", track_fname);
	job->track_fname[WIN_PATH_CAP - 1] = L'\0';
	_snwprintf(job->title, WIN_PATH_CAP, L"%ls", title);
	job->title[WIN_PATH_CAP - 1] = L'\0';
	th = CreateThread(NULL, 0, lyrics_fetch_worker, job, 0, NULL);
	if (!th) {
		free(job);
		return false;
	}
	CloseHandle(th);
	return true;
}
