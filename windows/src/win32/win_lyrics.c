/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 轻量灵活歌词引擎（零本地 AI 模型，对纯音乐/BGM 友好）：
 * - 解析标准 .lrc 时间轴歌词，支持多时间戳合并与排序
 * - 持久化曲目来源链接（sources.tsv），导入/匹配时自动拉取 B 站/YouTube 视频字幕
 * - 兼容 1.3.0 旧版已导入曲目（无 sources.tsv 时自动检索 B 站字幕 + 网易云音乐 + LRCLIB）
 * - 支持多行 SRT/VTT 字幕与 B 站 JSON 字幕转换为标准 .lrc
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_lyrics.h"
#include "win_messages.h"

#define LYRICS_UA_W	L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) " \
			L"AppleWebKit/537.36 (KHTML, like Gecko) " \
			L"Chrome/131.0.0.0 Safari/537.36"
#define SOURCES_HEADER	"# lumigtk-sources v1"

struct fetch_job {
	HWND	hwnd;
	wchar_t	track_fname[WIN_PATH_CAP];
	wchar_t	title[WIN_PATH_CAP];
};

struct source_rec {
	wchar_t	fname[WIN_PATH_CAP];
	wchar_t	url[1024];
};

struct source_table {
	struct source_rec	*items;
	int			count;
	int			cap;
};

static CRITICAL_SECTION g_src_cs;
static INIT_ONCE g_src_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK init_src_cs(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	(void)once;
	(void)param;
	(void)ctx;
	InitializeCriticalSection(&g_src_cs);
	return TRUE;
}

static void lock_src(void)
{
	InitOnceExecuteOnce(&g_src_once, init_src_cs, NULL, NULL);
	EnterCriticalSection(&g_src_cs);
}

static void unlock_src(void)
{
	LeaveCriticalSection(&g_src_cs);
}

bool win_lyrics_dir(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	n = win_swprintf(out, cap, L"%ls\\lyrics", base);
	if (n <= 0 || (size_t)n >= cap)
		return false;
	return win_ensure_dir(out);
}

static bool sources_file_path(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	n = win_swprintf(out, cap, L"%ls\\sources.tsv", base);
	return n > 0 && (size_t)n < cap;
}

static void extract_stem(const wchar_t *fname, wchar_t *stem, size_t cap)
{
	const wchar_t *dot;

	win_swprintf(stem, cap, L"%ls", fname ? fname : L"");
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
	n = win_swprintf(out, cap, L"%ls\\%ls.lrc", dir, safe);
	return n > 0 && (size_t)n < cap;
}

/* ---------- 曲目来源链接持久化（sources.tsv） ---------- */

static void src_table_free(struct source_table *t)
{
	free(t->items);
	memset(t, 0, sizeof(*t));
}

static int src_table_find(const struct source_table *t, const wchar_t *fname)
{
	int i;

	for (i = 0; i < t->count; ++i) {
		if (_wcsicmp(t->items[i].fname, fname) == 0)
			return i;
	}
	return -1;
}

static void src_table_upsert(struct source_table *t, const wchar_t *fname,
			     const wchar_t *url)
{
	int idx = src_table_find(t, fname);
	struct source_rec *r;

	if (idx >= 0) {
		r = &t->items[idx];
	} else {
		if (t->count >= t->cap) {
			int ncap = t->cap ? t->cap * 2 : 32;
			struct source_rec *ni = realloc(
				t->items, (size_t)ncap * sizeof(*ni));

			if (!ni)
				return;
			t->items = ni;
			t->cap = ncap;
		}
		r = &t->items[t->count++];
		memset(r, 0, sizeof(*r));
		win_swprintf(r->fname, WIN_PATH_CAP, L"%ls", fname);
		r->fname[WIN_PATH_CAP - 1] = L'\0';
	}
	win_swprintf(r->url, 1024, L"%ls", url);
	r->url[1023] = L'\0';
}

static void src_table_load_locked(struct source_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	char line[WIN_PATH_CAP * 4 + 1200];
	FILE *fp;

	memset(t, 0, sizeof(*t));
	if (!sources_file_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *tab;
		size_t len = strlen(line);
		wchar_t *wf;
		wchar_t *wu;

		while (len > 0 && (line[len - 1] == '\n' ||
				   line[len - 1] == '\r'))
			line[--len] = '\0';
		if (!line[0] || line[0] == '#')
			continue;
		tab = strchr(line, '\t');
		if (!tab || !tab[1])
			continue;
		*tab++ = '\0';
		wf = win_utf8_to_wide(line);
		wu = win_utf8_to_wide(tab);
		if (wf && *wf && wu && *wu)
			src_table_upsert(t, wf, wu);
		free(wf);
		free(wu);
	}
	fclose(fp);
}

static bool src_table_save_locked(const struct source_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!sources_file_path(path, WIN_PATH_CAP))
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;
	fprintf(fp, "%s\n", SOURCES_HEADER);
	for (i = 0; i < t->count; ++i) {
		char *uf = win_wide_to_utf8(t->items[i].fname);
		char *uu = win_wide_to_utf8(t->items[i].url);

		if (uf && *uf && uu && *uu)
			fprintf(fp, "%s\t%s\n", uf, uu);
		free(uf);
		free(uu);
	}
	return win_atomic_fclose_replace(fp, tmp, path);
}

bool win_lyrics_set_source(const wchar_t *track_fname,
			   const wchar_t *source_url)
{
	struct source_table t;
	bool ok;

	if (!track_fname || !*track_fname || !source_url || !*source_url)
		return false;
	if (_wcsnicmp(source_url, L"https://", 8) != 0 &&
	    _wcsnicmp(source_url, L"http://", 7) != 0)
		return false;
	lock_src();
	src_table_load_locked(&t);
	src_table_upsert(&t, track_fname, source_url);
	ok = src_table_save_locked(&t);
	src_table_free(&t);
	unlock_src();
	return ok;
}

bool win_lyrics_get_source(const wchar_t *track_fname, wchar_t *out_url,
			   size_t cap)
{
	struct source_table t;
	int idx;
	bool found = false;

	if (!track_fname || !*track_fname || !out_url || cap == 0)
		return false;
	out_url[0] = L'\0';
	lock_src();
	src_table_load_locked(&t);
	idx = src_table_find(&t, track_fname);
	if (idx >= 0 && t.items[idx].url[0]) {
		win_swprintf(out_url, cap, L"%ls", t.items[idx].url);
		out_url[cap - 1] = L'\0';
		found = true;
	}
	src_table_free(&t);
	unlock_src();
	return found;
}

static void sources_on_rename(const wchar_t *old_fname,
			      const wchar_t *new_fname)
{
	struct source_table t;
	int idx;

	if (!old_fname || !*old_fname || !new_fname || !*new_fname ||
	    _wcsicmp(old_fname, new_fname) == 0)
		return;
	lock_src();
	src_table_load_locked(&t);
	idx = src_table_find(&t, old_fname);
	if (idx >= 0) {
		win_swprintf(t.items[idx].fname, WIN_PATH_CAP, L"%ls", new_fname);
		t.items[idx].fname[WIN_PATH_CAP - 1] = L'\0';
		src_table_save_locked(&t);
	}
	src_table_free(&t);
	unlock_src();
}

static void sources_on_delete(const wchar_t *track_fname)
{
	struct source_table t;
	int idx;
	int i;

	if (!track_fname || !*track_fname)
		return;
	lock_src();
	src_table_load_locked(&t);
	idx = src_table_find(&t, track_fname);
	if (idx >= 0) {
		for (i = idx; i + 1 < t.count; ++i)
			t.items[i] = t.items[i + 1];
		--t.count;
		src_table_save_locked(&t);
	}
	src_table_free(&t);
	unlock_src();
}

/* ---------- LRC 解析与管理 ---------- */

void win_lyrics_free(struct win_lyrics_doc *doc)
{
	if (!doc)
		return;
	free(doc->lines);
	doc->lines = NULL;
	doc->count = 0;
	doc->cap = 0;
	doc->offset_ms = 0;
}

/* 解析增强型 LRC 逐字时间戳 <mm:ss.xx> 并输出干净正文 */
static void strip_and_parse_elrc(const wchar_t *src, struct win_lyric_line *ln)
{
	size_t o = 0;
	const wchar_t *p = src;

	ln->word_count = 0;
	while (*p && o + 1 < 256) {
		if (*p == L'<' && iswdigit(p[1])) {
			const wchar_t *q = p + 1;
			int min = 0;
			int sec = 0;
			int frac = 0;
			int fdig = 0;

			while (iswdigit(*q) && min < 9999)
				min = min * 10 + (*q++ - L'0');
			if (*q == L':' && iswdigit(q[1])) {
				++q;
				while (iswdigit(*q) && sec < 999)
					sec = sec * 10 + (*q++ - L'0');
				if (*q == L'.' || *q == L':') {
					++q;
					while (iswdigit(*q)) {
						if (fdig < 3) {
							frac = frac * 10 +
							       (*q - L'0');
							++fdig;
						}
						++q;
					}
				}
				if (*q == L'>') {
					int64_t ms;

					if (fdig == 1)
						frac *= 100;
					else if (fdig == 2)
						frac *= 10;
					ms = (int64_t)min * 60000LL +
					     (int64_t)sec * 1000LL + frac;
					if (ln->word_count < WIN_LYRIC_MAX_WORDS) {
						ln->word_ms[ln->word_count] = ms;
						ln->word_pos[ln->word_count] =
							(int)o;
						++ln->word_count;
					}
					p = q + 1;
					continue;
				}
			}
		}
		ln->text[o++] = *p++;
	}
	ln->text[o] = L'\0';
}

static void doc_push(struct win_lyrics_doc *doc, int64_t time_ms,
		     const wchar_t *text)
{
	struct win_lyric_line *ln;
	const wchar_t *sep;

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
	memset(ln, 0, sizeof(*ln));
	ln->time_ms = time_ms;
	/* 支持行内 " // " 双语分隔符（原文 // 翻译） */
	sep = wcsstr(text, L" // ");
	if (sep && sep > text && sep[4]) {
		wchar_t main_raw[256];
		size_t mlen = (size_t)(sep - text);

		if (mlen >= 255)
			mlen = 255;
		wmemcpy(main_raw, text, mlen);
		main_raw[mlen] = L'\0';
		strip_and_parse_elrc(main_raw, ln);
		win_swprintf(ln->trans, 256, L"%ls", sep + 4);
	} else {
		strip_and_parse_elrc(text, ln);
	}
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

static bool parse_lrc_text(const char *text, struct win_lyrics_doc *out)
{
	const char *p = text;
	bool first = true;
	int offset_ms = 0;
	int i;

	if (!p || !*p)
		return false;
	out->offset_ms = 0;
	if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
	    (unsigned char)p[2] == 0xBF)
		p += 3;
	while (*p) {
		const char *eol = p;
		char line[2048];
		size_t len;
		char *s;
		int64_t tags[16];
		int ntags = 0;
		wchar_t *wt;

		while (*eol && *eol != '\n' && *eol != '\r')
			++eol;
		len = (size_t)(eol - p);
		if (len >= sizeof(line))
			len = sizeof(line) - 1;
		memcpy(line, p, len);
		line[len] = '\0';
		p = eol;
		while (*p == '\r' || *p == '\n')
			++p;

		s = line;
		if (first && (unsigned char)s[0] == 0xEF &&
		    (unsigned char)s[1] == 0xBB &&
		    (unsigned char)s[2] == 0xBF)
			s += 3;
		first = false;

		len = strlen(s);
		while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t'))
			s[--len] = '\0';

		if (_strnicmp(s, "[offset:", 8) == 0) {
			long v = strtol(s + 8, NULL, 10);

			if (v < -60000)
				v = -60000;
			if (v > 60000)
				v = 60000;
			offset_ms = (int)v;
			continue;
		}

		while (*s == '[' && ntags < 16) {
			int64_t ms = 0;
			const char *next = NULL;

			if (!parse_lrc_tag(s, &ms, &next))
				break;
			tags[ntags++] = ms;
			s = (char *)next;
		}
		if (ntags == 0)
			continue;
		while (*s == ' ' || *s == '\t')
			++s;
		if (!*s)
			continue;
		wt = win_utf8_to_wide(s);
		if (!wt)
			continue;
		for (i = 0; i < ntags; ++i)
			doc_push(out, tags[i], wt);
		free(wt);
	}
	if (out->count < 2) {
		win_lyrics_free(out);
		return false;
	}
	out->offset_ms = offset_ms;
	for (i = 0; i < out->count; ++i) {
		int64_t adj = out->lines[i].time_ms - (int64_t)offset_ms;
		int w;

		out->lines[i].time_ms = adj < 0 ? 0 : adj;
		for (w = 0; w < out->lines[i].word_count; ++w) {
			int64_t wadj = out->lines[i].word_ms[w] -
				       (int64_t)offset_ms;

			out->lines[i].word_ms[w] = wadj < 0 ? 0 : wadj;
		}
	}
	/* 稳定冒泡/归并保持同时间戳原文在前、译文在后，先用插入排序保序 */
	for (i = 1; i < out->count; ++i) {
		struct win_lyric_line key = out->lines[i];
		int j = i - 1;

		while (j >= 0 && out->lines[j].time_ms > key.time_ms) {
			out->lines[j + 1] = out->lines[j];
			--j;
		}
		out->lines[j + 1] = key;
	}
	/* 合并同时间戳（差值 <= 20ms）的原文与译文双行 */
	{
		int dst = 0;

		for (i = 0; i < out->count; ++i) {
			if (dst > 0 && out->lines[dst - 1].trans[0] == L'\0' &&
			    out->lines[i].trans[0] == L'\0' &&
			    llabs(out->lines[i].time_ms -
				  out->lines[dst - 1].time_ms) <= 20 &&
			    wcscmp(out->lines[i].text,
				   out->lines[dst - 1].text) != 0) {
				win_swprintf(out->lines[dst - 1].trans, 256,
					     L"%ls", out->lines[i].text);
				continue;
			}
			if (dst != i)
				out->lines[dst] = out->lines[i];
			++dst;
		}
		out->count = dst;
	}
	(void)cmp_lyric_lines;
	return out->count >= 1;
}

static bool parse_lrc_file(const wchar_t *path, struct win_lyrics_doc *out)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;
	FILE *fp;
	char *buf;
	size_t sz;
	bool ok;

	if (!path || !GetFileAttributesExW(path, GetFileExInfoStandard, &fad) ||
	    (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
		return false;
	/* 限制单个歌词文件上限 4 MB，防异常超大文件导致高内存占用 */
	if (fad.nFileSizeHigh != 0 || fad.nFileSizeLow == 0 ||
	    fad.nFileSizeLow > 4U * 1024U * 1024U)
		return false;
	sz = (size_t)fad.nFileSizeLow;
	buf = malloc(sz + 1);
	if (!buf)
		return false;
	fp = _wfopen(path, L"rb");
	if (!fp) {
		free(buf);
		return false;
	}
	if (fread(buf, 1, sz, fp) != sz) {
		fclose(fp);
		free(buf);
		return false;
	}
	fclose(fp);
	buf[sz] = '\0';
	ok = parse_lrc_text(buf, out);
	free(buf);
	return ok;
}

bool win_lyrics_shift_offset(const wchar_t *audio_path,
			     const wchar_t *track_fname, int delta_ms,
			     int *out_offset_ms)
{
	wchar_t dst[WIN_PATH_CAP];
	wchar_t src[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	WIN32_FILE_ATTRIBUTE_DATA fad;
	FILE *fp = NULL;
	char *buf = NULL;
	size_t sz = 0;
	int cur_off = 0;
	int new_off;
	const char *p;
	bool ok = false;

	if (!track_fname || !*track_fname ||
	    !managed_lrc_path(track_fname, dst, WIN_PATH_CAP))
		return false;
	if (win_is_regular_file(dst)) {
		win_swprintf(src, WIN_PATH_CAP, L"%ls", dst);
	} else if (audio_path && *audio_path) {
		wchar_t *dot;

		win_swprintf(src, WIN_PATH_CAP, L"%ls", audio_path);
		dot = wcsrchr(src, L'.');
		if (!dot)
			return false;
		win_swprintf(dot, WIN_PATH_CAP - (size_t)(dot - src), L".lrc");
		if (!win_is_regular_file(src))
			return false;
	} else {
		return false;
	}

	if (!GetFileAttributesExW(src, GetFileExInfoStandard, &fad) ||
	    fad.nFileSizeHigh != 0 || fad.nFileSizeLow == 0 ||
	    fad.nFileSizeLow > 4U * 1024U * 1024U)
		return false;
	sz = (size_t)fad.nFileSizeLow;
	buf = malloc(sz + 1);
	if (!buf)
		return false;
	fp = _wfopen(src, L"rb");
	if (!fp || fread(buf, 1, sz, fp) != sz) {
		if (fp)
			fclose(fp);
		free(buf);
		return false;
	}
	fclose(fp);
	buf[sz] = '\0';

	/* 扫描现有 [offset:...] */
	p = buf;
	if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
	    (unsigned char)p[2] == 0xBF)
		p += 3;
	while (*p) {
		const char *eol = p;

		while (*eol && *eol != '\n' && *eol != '\r')
			++eol;
		if (_strnicmp(p, "[offset:", 8) == 0) {
			cur_off = (int)strtol(p + 8, NULL, 10);
			break;
		}
		p = eol;
		while (*p == '\r' || *p == '\n')
			++p;
	}
	new_off = delta_ms == 0 ? 0 : (cur_off + delta_ms);
	if (new_off < -60000)
		new_off = -60000;
	if (new_off > 60000)
		new_off = 60000;

	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.off_tmp", dst);
	fp = _wfopen(tmp, L"wb");
	if (!fp) {
		free(buf);
		return false;
	}
	if (new_off != 0)
		fprintf(fp, "[offset:%d]\n", new_off);
	p = buf;
	if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
	    (unsigned char)p[2] == 0xBF)
		p += 3;
	while (*p) {
		const char *eol = p;

		while (*eol && *eol != '\n' && *eol != '\r')
			++eol;
		if (_strnicmp(p, "[offset:", 8) != 0) {
			fwrite(p, 1, (size_t)(eol - p), fp);
			fputc('\n', fp);
		}
		p = eol;
		while (*p == '\r' || *p == '\n')
			++p;
	}
	free(buf);
	ok = win_atomic_fclose_replace(fp, tmp, dst);
	if (ok && out_offset_ms)
		*out_offset_ms = new_off;
	return ok;
}

static bool write_managed_lrc_atomic(const wchar_t *track_fname,
				     const char *lrc_utf8, bool overwrite)
{
	wchar_t dst[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;

	if (!track_fname || !lrc_utf8 || !*lrc_utf8 ||
	    !managed_lrc_path(track_fname, dst, WIN_PATH_CAP))
		return false;
	if (!overwrite && win_is_regular_file(dst))
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", dst);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;
	fwrite(lrc_utf8, 1, strlen(lrc_utf8), fp);
	return win_atomic_fclose_replace(fp, tmp, dst);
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

		win_swprintf(lrc, WIN_PATH_CAP, L"%ls", audio_path);
		lrc[WIN_PATH_CAP - 1] = L'\0';
		dot = wcsrchr(lrc, L'.');
		if (dot && (size_t)(dot - lrc) + 5 < WIN_PATH_CAP) {
			win_swprintf(dot,
				     (size_t)(WIN_PATH_CAP - (dot - lrc)),
				     L".lrc");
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

float win_lyrics_line_progress(const struct win_lyrics_doc *doc, int idx,
			       int64_t pos_ms)
{
	const struct win_lyric_line *ln;
	int64_t end_ms;
	size_t tlen;

	if (!doc || idx < 0 || idx >= doc->count)
		return 0.0f;
	ln = &doc->lines[idx];
	end_ms = (idx + 1 < doc->count) ? doc->lines[idx + 1].time_ms
					: (ln->time_ms + 4500LL);
	if (end_ms <= ln->time_ms + 200LL)
		end_ms = ln->time_ms + 2500LL;
	if (pos_ms <= ln->time_ms)
		return 0.0f;
	if (pos_ms >= end_ms)
		return 1.0f;

	tlen = wcslen(ln->text);
	if (ln->word_count >= 2 && tlen > 0) {
		int k;

		for (k = 0; k < ln->word_count; ++k) {
			int64_t t0 = ln->word_ms[k];
			int64_t t1 = (k + 1 < ln->word_count)
				     ? ln->word_ms[k + 1] : end_ms;
			int c0 = ln->word_pos[k];
			int c1 = (k + 1 < ln->word_count)
				 ? ln->word_pos[k + 1] : (int)tlen;

			if (pos_ms <= t1) {
				float sub = t1 > t0
					    ? (float)(pos_ms - t0) /
					      (float)(t1 - t0)
					    : 1.0f;
				float ch_f;

				if (sub < 0.0f)
					sub = 0.0f;
				if (sub > 1.0f)
					sub = 1.0f;
				ch_f = (float)c0 + (float)(c1 - c0) * sub;
				return ch_f / (float)tlen;
			}
		}
		return 1.0f;
	}
	return (float)(pos_ms - ln->time_ms) / (float)(end_ms - ln->time_ms);
}

wchar_t *win_lyrics_read_raw(const wchar_t *audio_path,
			     const wchar_t *track_fname)
{
	wchar_t path[WIN_PATH_CAP];
	WIN32_FILE_ATTRIBUTE_DATA fad;
	FILE *fp;
	char *buf;
	wchar_t *wide;
	size_t sz;

	if (!track_fname || !*track_fname)
		return NULL;
	if (!managed_lrc_path(track_fname, path, WIN_PATH_CAP) ||
	    !win_is_regular_file(path)) {
		wchar_t *dot;

		if (!audio_path || !*audio_path)
			return NULL;
		win_swprintf(path, WIN_PATH_CAP, L"%ls", audio_path);
		dot = wcsrchr(path, L'.');
		if (!dot)
			return NULL;
		win_swprintf(dot, WIN_PATH_CAP - (size_t)(dot - path), L".lrc");
		if (!win_is_regular_file(path))
			return NULL;
	}
	if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad) ||
	    fad.nFileSizeHigh != 0 || fad.nFileSizeLow == 0 ||
	    fad.nFileSizeLow > 2U * 1024U * 1024U)
		return NULL;
	sz = (size_t)fad.nFileSizeLow;
	buf = malloc(sz + 1);
	if (!buf)
		return NULL;
	fp = _wfopen(path, L"rb");
	if (!fp) {
		free(buf);
		return NULL;
	}
	if (fread(buf, 1, sz, fp) != sz) {
		fclose(fp);
		free(buf);
		return NULL;
	}
	fclose(fp);
	buf[sz] = '\0';
	wide = win_utf8_to_wide(buf);
	free(buf);
	return wide;
}

bool win_lyrics_save_raw(const wchar_t *track_fname, const wchar_t *raw_lrc)
{
	wchar_t dst[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	char *u8;
	size_t len;
	FILE *fp;

	if (!win_is_safe_basename(track_fname) || !raw_lrc)
		return false;
	if (!managed_lrc_path(track_fname, dst, WIN_PATH_CAP))
		return false;
	u8 = win_wide_to_utf8(raw_lrc);
	if (!u8)
		return false;
	len = strlen(u8);
	if (len > 4U * 1024U * 1024U) {
		free(u8);
		return false;
	}
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.ed_tmp", dst);
	fp = _wfopen(tmp, L"wb");
	if (!fp) {
		free(u8);
		return false;
	}
	if (len > 0 && fwrite(u8, 1, len, fp) != len) {
		fclose(fp);
		DeleteFileW(tmp);
		free(u8);
		return false;
	}
	free(u8);
	return win_atomic_fclose_replace(fp, tmp, dst);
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

	sources_on_rename(old_fname, new_fname);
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
	sources_on_delete(track_fname);
	win_lyrics_clear(track_fname);
}

/* ---------- SRT / VTT 视频字幕转 LRC（完整保留多行字幕） ---------- */

static bool parse_frac_ms(const char *p, int *out_ms)
{
	int scale = 100;
	int ms = 0;
	int digits = 0;

	while (*p >= '0' && *p <= '9') {
		if (scale > 0) {
			ms += (*p - '0') * scale;
			scale /= 10;
		}
		++digits;
		++p;
	}
	if (digits == 0)
		return false;
	*out_ms = ms;
	return true;
}

static bool parse_srt_timestamp(const char *s, int64_t *out_ms)
{
	int a = 0;
	int b = 0;
	int c = 0;
	int ms = 0;
	int consumed = 0;

	if ((sscanf(s, "%d:%d:%d,%n", &a, &b, &c, &consumed) == 3 &&
	     consumed > 0) ||
	    (sscanf(s, "%d:%d:%d.%n", &a, &b, &c, &consumed) == 3 &&
	     consumed > 0)) {
		if (a < 0 || b < 0 || c < 0 || a > 999 || b > 59 || c > 59 ||
		    !parse_frac_ms(s + consumed, &ms))
			return false;
		*out_ms = ((int64_t)a * 3600LL + (int64_t)b * 60LL + c) *
			  1000LL + ms;
		return true;
	}
	consumed = 0;
	if ((sscanf(s, "%d:%d.%n", &b, &c, &consumed) == 2 && consumed > 0) ||
	    (sscanf(s, "%d:%d,%n", &b, &c, &consumed) == 2 && consumed > 0)) {
		if (b < 0 || c < 0 || b > 999 || c > 59 ||
		    !parse_frac_ms(s + consumed, &ms))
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

static void flush_srt_cue(FILE *out, int64_t cur_ms, char *cue,
			  int *written)
{
	char *s = cue;
	size_t len;
	int min, sec, cs;

	if (cur_ms < 0 || !cue[0])
		return;
	while (*s == ' ' || *s == '\t')
		++s;
	len = strlen(s);
	while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t'))
		s[--len] = '\0';
	if (len == 0 || len > 220) {
		cue[0] = '\0';
		return;
	}
	min = (int)(cur_ms / 60000LL);
	sec = (int)((cur_ms % 60000LL) / 1000LL);
	cs = (int)((cur_ms % 1000LL) / 10LL);
	fprintf(out, "[%02d:%02d.%02d]%s\n", min, sec, cs, s);
	++(*written);
	cue[0] = '\0';
}

bool win_lyrics_convert_srt_to_lrc_ex(const wchar_t *srt_path,
				      const wchar_t *track_fname,
				      bool overwrite)
{
	FILE *in;
	FILE *out;
	wchar_t dst[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	char line[1024];
	char cue[512] = { 0 };
	int64_t cur_ms = -1;
	int written = 0;

	if (!srt_path || !track_fname || !managed_lrc_path(track_fname, dst,
							   WIN_PATH_CAP))
		return false;
	if (!overwrite && win_is_regular_file(dst))
		return false;
	in = _wfopen(srt_path, L"rb");
	if (!in)
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", dst);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	out = _wfopen(tmp, L"wb");
	if (!out) {
		fclose(in);
		return false;
	}

	while (fgets(line, sizeof(line), in)) {
		size_t len = strlen(line);
		char *p = line;

		if (written == 0 && cur_ms < 0 &&
		    (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB &&
		    (unsigned char)p[2] == 0xBF)
			p += 3;
		while (len > 0 && (line[len - 1] == '\n' ||
				   line[len - 1] == '\r'))
			line[--len] = '\0';
		if (strstr(p, "-->") != NULL) {
			flush_srt_cue(out, cur_ms, cue, &written);
			if (!parse_srt_timestamp(p, &cur_ms))
				cur_ms = -1;
			continue;
		}
		if (!*p) {
			flush_srt_cue(out, cur_ms, cue, &written);
			cur_ms = -1;
			continue;
		}
		if (cur_ms >= 0) {
			char clean[512];
			char *s;
			size_t cur_len;

			strip_subtitle_markup(p, clean, sizeof(clean));
			s = clean;
			while (*s == ' ' || *s == '\t')
				++s;
			if (!*s)
				continue;
			cur_len = strlen(cue);
			if (cur_len > 0 && cur_len + 1 < sizeof(cue))
				cue[cur_len++] = ' ';
			snprintf(cue + cur_len, sizeof(cue) - cur_len, "%s", s);
		}
	}
	flush_srt_cue(out, cur_ms, cue, &written);
	fclose(in);
	fclose(out);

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

bool win_lyrics_convert_srt_to_lrc(const wchar_t *srt_path,
				   const wchar_t *track_fname)
{
	return win_lyrics_convert_srt_to_lrc_ex(srt_path, track_fname, false);
}

/* ---------- 轻量 JSON 提取与 B 站字幕 JSON 转 LRC ---------- */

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

static const char *decode_json_str_dyn(const char *q, char **out_buf)
{
	const char *p = q;
	size_t cap = 512;
	size_t len = 0;
	char *buf;

	*out_buf = NULL;
	if (!p || *p != '"')
		return NULL;
	buf = malloc(cap);
	if (!buf)
		return NULL;
	++p;
	while (*p && *p != '"') {
		if (len + 8 >= cap) {
			char *nb;

			cap *= 2;
			if (cap > 512 * 1024) {
				free(buf);
				return NULL;
			}
			nb = realloc(buf, cap);
			if (!nb) {
				free(buf);
				return NULL;
			}
			buf = nb;
		}
		if (*p != '\\') {
			buf[len++] = *p++;
			continue;
		}
		++p;
		if (!*p) {
			free(buf);
			return NULL;
		}
		if (*p == 'n') {
			buf[len++] = '\n';
			++p;
		} else if (*p == 'r') {
			++p;
		} else if (*p == 't') {
			buf[len++] = '\t';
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
					len = append_utf8_cp(buf, len, cap, cp);
			}
			p += 5;
		} else {
			buf[len++] = *p++;
		}
	}
	if (*p != '"') {
		free(buf);
		return NULL;
	}
	buf[len] = '\0';
	*out_buf = buf;
	return p + 1;
}

static bool json_find_str_in(const char *s, const char *end, const char *key,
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
		while (p < end && isspace((unsigned char)*p))
			++p;
		if (p >= end || *p != ':')
			continue;
		++p;
		while (p < end && isspace((unsigned char)*p))
			++p;
		if (p < end && *p == '"') {
			char *dec = NULL;
			const char *next = decode_json_str_dyn(p, &dec);

			if (!next || !dec)
				return false;
			snprintf(out, cap, "%s", dec);
			free(dec);
			return true;
		}
	}
	return false;
}

static bool json_find_num_in(const char *s, const char *end, const char *key,
			     double *out)
{
	char needle[64];
	size_t nlen;
	const char *p = s;

	snprintf(needle, sizeof(needle), "\"%s\"", key);
	nlen = strlen(needle);
	while (p && p < end) {
		const char *hit = strstr(p, needle);
		char *ep = NULL;

		if (!hit || hit >= end)
			return false;
		p = hit + nlen;
		while (p < end && isspace((unsigned char)*p))
			++p;
		if (p >= end || *p != ':')
			continue;
		++p;
		while (p < end && isspace((unsigned char)*p))
			++p;
		if (p < end && (*p == '-' || isdigit((unsigned char)*p))) {
			double v = strtod(p, &ep);

			if (ep && ep > p) {
				*out = v;
				return true;
			}
		}
	}
	return false;
}

static const char *match_bracket(const char *open_pos, char oc, char cc)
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
			else if (*p == oc)
				++depth;
			else if (*p == cc && --depth == 0)
				return p;
		}
		++p;
	}
	return NULL;
}

bool win_lyrics_convert_bili_json_to_lrc(const char *json_text,
					 const wchar_t *track_fname,
					 bool overwrite)
{
	const char *bkey;
	const char *arr;
	const char *aend;
	const char *p;
	wchar_t dst[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *out;
	int written = 0;

	if (!json_text || !*json_text || !track_fname ||
	    !managed_lrc_path(track_fname, dst, WIN_PATH_CAP))
		return false;
	if (!overwrite && win_is_regular_file(dst))
		return false;
	bkey = strstr(json_text, "\"body\"");
	arr = bkey ? strchr(bkey, '[') : NULL;
	aend = arr ? match_bracket(arr, '[', ']') : NULL;
	if (!aend)
		return false;

	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", dst);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	out = _wfopen(tmp, L"wb");
	if (!out)
		return false;

	p = arr + 1;
	while (p < aend) {
		const char *obj = strchr(p, '{');
		const char *oend;
		double from_sec = -1.0;
		char content[512] = { 0 };
		char *c;
		int64_t ms;

		if (!obj || obj >= aend)
			break;
		oend = match_bracket(obj, '{', '}');
		if (!oend || oend > aend)
			break;
		if (json_find_num_in(obj, oend, "from", &from_sec) &&
		    from_sec >= 0.0 &&
		    json_find_str_in(obj, oend, "content", content,
				     sizeof(content))) {
			for (c = content; *c; ++c) {
				if (*c == '\n' || *c == '\r')
					*c = ' ';
			}
			c = content;
			while (*c == ' ' || *c == '\t')
				++c;
			if (*c && strlen(c) <= 220) {
				ms = (int64_t)(from_sec * 1000.0 + 0.5);
				fprintf(out, "[%02d:%02d.%02d]%s\n",
					(int)(ms / 60000LL),
					(int)((ms % 60000LL) / 1000LL),
					(int)((ms % 1000LL) / 10LL), c);
				++written;
			}
		}
		p = oend + 1;
	}
	fclose(out);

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

/* ---------- 多源在线同步歌词匹配（B站字幕 / YouTube字幕 / 网易云 / LRCLIB） ---------- */

static void clean_query_title(const wchar_t *src, wchar_t *dst, size_t cap)
{
	size_t o = 0;
	int depth = 0;
	size_t i;

	for (i = 0; src && src[i] && o + 1 < cap; ++i) {
		wchar_t c = src[i];

		if (c == L'(' || c == L'[' || c == L'【' || c == L'（' ||
		    c == L'「' || c == L'『') {
			++depth;
			continue;
		}
		if (c == L')' || c == L']' || c == L'】' || c == L'）' ||
		    c == L'」' || c == L'』') {
			if (depth > 0)
				--depth;
			continue;
		}
		if (depth > 0)
			continue;
		if (c == L'|' || c == L'_')
			c = L' ';
		if (c == L' ' && (o == 0 || dst[o - 1] == L' '))
			continue;
		dst[o++] = c;
	}
	while (o > 0 && (dst[o - 1] == L' ' || dst[o - 1] == L'-'))
		--o;
	dst[o] = L'\0';
	if (o < 2 && src) {
		win_swprintf(dst, cap, L"%ls", src);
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

static bool is_safe_public_https(const wchar_t *url)
{
	return win_extract_public_url_host(url, true, NULL, NULL);
}

static char *curl_https_get(const wchar_t *url, const wchar_t *referer,
			    const wchar_t *cookies)
{
	struct win_http_opts opts = {
		.ua = LYRICS_UA_W,
		.referer = referer,
		.cookies = cookies,
		.cookie_domain = L"bilibili.com",
		.max_bytes = 2U * 1024U * 1024U,
		.max_hops = 4,
		.timeout_sec = 12,
		.cancelable = false,
		.show_progress = false,
		.compressed = true,
	};
	char *out = NULL;

	if (!win_http_fetch_text(url, &opts, &out))
		return NULL;
	return out;
}

static bool extract_bvid_from_url(const wchar_t *url, wchar_t bvid[16],
				  int *page_out)
{
	const wchar_t *v;
	const wchar_t *pq;
	int i;

	if (!url || !*url)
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

static int bili_lang_priority(const char *lan)
{
	if (!lan)
		return 100;
	if (strstr(lan, "zh-Hans") || strstr(lan, "zh-CN") ||
	    strcmp(lan, "zh") == 0)
		return 1;
	if (strstr(lan, "zh"))
		return 2;
	if (strstr(lan, "ja"))
		return 3;
	if (strstr(lan, "en"))
		return 4;
	if (strstr(lan, "ko"))
		return 5;
	return 10;
}

static bool pick_bili_subtitle_url(const char *json, wchar_t *out_url,
				   size_t cap, bool *has_locked_sub)
{
	const char *skey = strstr(json, "\"subtitles\"");
	const char *arr;
	const char *aend;
	const char *p;
	int best_prio = 999;
	char best_u[1024] = { 0 };

	if (!skey)
		skey = strstr(json, "\"subtitle\"");
	arr = skey ? strchr(skey, '[') : NULL;
	aend = arr ? match_bracket(arr, '[', ']') : NULL;
	if (!aend)
		return false;
	p = arr + 1;
	while (p < aend) {
		const char *obj = strchr(p, '{');
		const char *oend;
		char lan[64] = { 0 };
		char surl[1024] = { 0 };

		if (!obj || obj >= aend)
			break;
		oend = match_bracket(obj, '{', '}');
		if (!oend || oend > aend)
			break;
		json_find_str_in(obj, oend, "lan", lan, sizeof(lan));
		if (json_find_str_in(obj, oend, "subtitle_url", surl,
				     sizeof(surl))) {
			if (surl[0]) {
				int pr = bili_lang_priority(lan);

				if (pr < best_prio) {
					best_prio = pr;
					snprintf(best_u, sizeof(best_u), "%s",
						 surl);
				}
			} else if (has_locked_sub) {
				*has_locked_sub = true;
			}
		}
		p = oend + 1;
	}
	if (!best_u[0])
		return false;
	{
		char norm[1100];
		wchar_t *w;

		if (strncmp(best_u, "//", 2) == 0)
			snprintf(norm, sizeof(norm), "https:%s", best_u);
		else if (_strnicmp(best_u, "http://", 7) == 0)
			snprintf(norm, sizeof(norm), "https://%s", best_u + 7);
		else
			snprintf(norm, sizeof(norm), "%s", best_u);
		w = win_utf8_to_wide(norm);
		if (!w || !is_safe_public_https(w)) {
			free(w);
			return false;
		}
		win_swprintf(out_url, cap, L"%ls", w);
		out_url[cap - 1] = L'\0';
		free(w);
	}
	return true;
}

static bool try_fetch_bili_sub_by_bvid(const wchar_t *bvid, int page,
				       const wchar_t *track_fname,
				       bool *out_needs_cookie)
{
	wchar_t cookies[WIN_PATH_CAP] = { 0 };
	wchar_t url[1024];
	wchar_t sub_url[1024] = { 0 };
	char *view_json = NULL;
	char *p2_json = NULL;
	char *sub_json = NULL;
	double cid_d = 0.0;
	int64_t cid = 0;
	bool has_cookies = win_cookies_path(cookies, WIN_PATH_CAP);
	bool ok = false;

	win_swprintf(url, 1024,
		   L"https://api.bilibili.com/x/web-interface/view?bvid=%ls",
		   bvid);
	view_json = curl_https_get(url, L"https://www.bilibili.com/",
				   has_cookies ? cookies : NULL);
	if (!view_json)
		return false;

	if (!pick_bili_subtitle_url(view_json, sub_url, 1024,
				    out_needs_cookie)) {
		const char *vend = view_json + strlen(view_json);

		if (page > 1) {
			const char *pages = strstr(view_json, "\"pages\"");
			const char *arr = pages ? strchr(pages, '[') : NULL;
			const char *aend = arr ? match_bracket(arr, '[', ']')
					       : NULL;
			const char *p = arr ? arr + 1 : NULL;

			while (p && aend && p < aend) {
				const char *obj = strchr(p, '{');
				const char *oend;
				double pnum = 0.0;

				if (!obj || obj >= aend)
					break;
				oend = match_bracket(obj, '{', '}');
				if (!oend || oend > aend)
					break;
				if (json_find_num_in(obj, oend, "page", &pnum) &&
				    (int)pnum == page &&
				    json_find_num_in(obj, oend, "cid", &cid_d)) {
					cid = (int64_t)cid_d;
					break;
				}
				p = oend + 1;
			}
		}
		if (cid <= 0 &&
		    json_find_num_in(view_json, vend, "cid", &cid_d))
			cid = (int64_t)cid_d;
		if (cid > 0) {
			win_swprintf(url, 1024,
				   L"https://api.bilibili.com/x/player/v2"
				   L"?bvid=%ls&cid=%lld",
				   bvid, (long long)cid);
			p2_json = curl_https_get(url,
						 L"https://www.bilibili.com/",
						 has_cookies ? cookies : NULL);
			if (p2_json)
				pick_bili_subtitle_url(p2_json, sub_url, 1024,
						       out_needs_cookie);
		}
	}

	if (sub_url[0]) {
		sub_json = curl_https_get(sub_url, L"https://www.bilibili.com/",
					  NULL);
		if (sub_json)
			ok = win_lyrics_convert_bili_json_to_lrc(
				sub_json, track_fname, true);
	}
	free(sub_json);
	free(p2_json);
	free(view_json);
	return ok;
}

/* 兼容 1.3.0 旧版导入曲目：无 sources.tsv 时按标题检索 B 站视频字幕 */
static bool try_fetch_bili_sub_by_search(const wchar_t *query,
					 const wchar_t *track_fname,
					 bool *out_needs_cookie)
{
	char *u8 = win_wide_to_utf8(query);
	wchar_t enc[512];
	wchar_t url[1024];
	wchar_t cookies[WIN_PATH_CAP] = { 0 };
	char *sjson = NULL;
	const char *p;
	int tried = 0;
	bool has_cookies = win_cookies_path(cookies, WIN_PATH_CAP);
	bool ok = false;

	if (!u8 || !*u8) {
		free(u8);
		return false;
	}
	url_encode_utf8(u8, enc, 512);
	free(u8);
	win_swprintf(url, 1024,
		   L"https://api.bilibili.com/x/web-interface/search/type"
		   L"?search_type=video&keyword=%ls", enc);
	sjson = curl_https_get(url, L"https://www.bilibili.com/",
			       has_cookies ? cookies : NULL);
	if (!sjson)
		return false;

	p = sjson;
	while (tried < 3 && (p = strstr(p, "\"bvid\"")) != NULL) {
		char b_u8[24] = { 0 };
		wchar_t *wb;

		if (json_find_str_in(p, p + 64, "bvid", b_u8, sizeof(b_u8)) &&
		    strncmp(b_u8, "BV", 2) == 0 && strlen(b_u8) == 12) {
			wb = win_utf8_to_wide(b_u8);
			if (wb) {
				++tried;
				if (try_fetch_bili_sub_by_bvid(
					    wb, 1, track_fname,
					    out_needs_cookie)) {
					wchar_t src_u[128];

					win_swprintf(src_u, 128,
						     L"https://www.bilibili.com"
						     L"/video/%ls", wb);
					win_lyrics_set_source(track_fname,
							      src_u);
					free(wb);
					ok = true;
					break;
				}
				free(wb);
			}
		}
		p += 6;
	}
	free(sjson);
	return ok;
}

static bool try_fetch_yt_sub_by_url(const wchar_t *src_url,
				    const wchar_t *track_fname)
{
	wchar_t wdir[WIN_PATH_CAP];
	wchar_t sub_dir[WIN_PATH_CAP];
	wchar_t tmpl[WIN_PATH_CAP];
	wchar_t cookies[WIN_PATH_CAP] = { 0 };
	wchar_t pat[WIN_PATH_CAP];
	const wchar_t *argv[32];
	char *out = NULL;
	WIN32_FIND_DATAW fd;
	HANDLE h;
	int n = 0;
	bool has_cookies = win_cookies_path(cookies, WIN_PATH_CAP);
	bool ok = false;

	const wchar_t *host = NULL;
	size_t hlen = 0;

	if (!src_url ||
	    !win_extract_public_url_host(src_url, true, &host, &hlen) ||
	    (!win_host_matches_domain(host, hlen, L"youtube.com") &&
	     !win_host_matches_domain(host, hlen, L"youtu.be")))
		return false;
	if (!win_tmp_work_dir(wdir, WIN_PATH_CAP))
		return false;
	win_swprintf(sub_dir, WIN_PATH_CAP, L"%ls\\sub_%08lx_%08lx", wdir,
		     (unsigned long)GetCurrentProcessId(),
		     (unsigned long)GetTickCount());
	if (!win_ensure_dir(sub_dir))
		return false;
	win_swprintf(tmpl, WIN_PATH_CAP, L"%ls\\sub.%%(ext)s", sub_dir);

	argv[n++] = L"yt-dlp";
	argv[n++] = L"--no-playlist";
	argv[n++] = L"--skip-download";
	argv[n++] = L"--no-warnings";
	argv[n++] = L"--socket-timeout";
	argv[n++] = L"12";
	argv[n++] = L"--write-subs";
	argv[n++] = L"--write-auto-subs";
	argv[n++] = L"--sub-langs";
	argv[n++] = L"zh-Hans,zh-CN,zh,ja,en,ko";
	argv[n++] = L"--sub-format";
	argv[n++] = L"vtt/srt/best";
	argv[n++] = L"-o";
	argv[n++] = tmpl;
	if (has_cookies) {
		argv[n++] = L"--cookies";
		argv[n++] = cookies;
	}
	argv[n++] = L"--";
	argv[n++] = src_url;
	argv[n] = NULL;

	win_run_command(argv, &out);
	free(out);

	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", sub_dir);
	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			wchar_t full[WIN_PATH_CAP];
			const wchar_t *ext;

			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				continue;
			win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", sub_dir,
				   fd.cFileName);
			ext = wcsrchr(fd.cFileName, L'.');
			if (!ok && ext &&
			    (_wcsicmp(ext, L".vtt") == 0 ||
			     _wcsicmp(ext, L".srt") == 0))
				ok = win_lyrics_convert_srt_to_lrc_ex(
					full, track_fname, true);
			DeleteFileW(full);
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	RemoveDirectoryW(sub_dir);
	return ok;
}

static bool json_extract_nested_lyric(const char *json, const char *section,
				      char **out_lrc)
{
	char needle[32];
	const char *sec;
	const char *obj;
	const char *oend;
	const char *p;

	if (!json || !section || !out_lrc)
		return false;
	*out_lrc = NULL;
	snprintf(needle, sizeof(needle), "\"%s\"", section);
	sec = strstr(json, needle);
	if (!sec)
		return false;
	obj = strchr(sec + strlen(needle), '{');
	if (!obj)
		return false;
	oend = match_bracket(obj, '{', '}');
	if (!oend)
		return false;
	p = obj;
	while (p < oend) {
		const char *lk = strstr(p, "\"lyric\"");

		if (!lk || lk >= oend)
			break;
		lk += 7;
		while (lk < oend && (*lk == ' ' || *lk == ':' || *lk == '\t'))
			++lk;
		if (lk < oend && *lk == '"')
			return decode_json_str_dyn(lk, out_lrc) != NULL &&
			       *out_lrc != NULL;
		p = lk;
	}
	return false;
}

static bool is_meta_lyric_line_w(const wchar_t *s)
{
	if (!s || !*s)
		return true;
	if (wcsstr(s, L"作词") || wcsstr(s, L"作曲") || wcsstr(s, L"编曲") ||
	    wcsstr(s, L"混音") || wcsstr(s, L"母带") || wcsstr(s, L"制作人") ||
	    wcsstr(s, L"翻译") || wcsstr(s, L"演唱"))
		return true;
	if (wcsncmp(s, L"Lyric", 5) == 0 || wcsncmp(s, L"Composer", 8) == 0 ||
	    wcsncmp(s, L"Arrang", 6) == 0 || wcsncmp(s, L"Vocal", 5) == 0)
		return true;
	return false;
}

static const char *detect_foreign_lang(const struct win_lyrics_doc *doc)
{
	int total = 0;
	int foreign = 0;
	int ja_hits = 0;
	int ko_hits = 0;
	int en_hits = 0;
	int i;

	if (!doc || doc->count <= 0)
		return NULL;
	for (i = 0; i < doc->count; ++i) {
		const wchar_t *txt = doc->lines[i].text;
		const wchar_t *p;
		bool has_cjk = false;
		bool has_ja = false;
		bool has_ko = false;
		bool has_en = false;

		if (!txt || !*txt || is_meta_lyric_line_w(txt))
			continue;
		++total;
		for (p = txt; *p; ++p) {
			if (*p >= 0x4E00 && *p <= 0x9FFF)
				has_cjk = true;
			else if ((*p >= 0x3040 && *p <= 0x30FF))
				has_ja = true;
			else if ((*p >= 0xAC00 && *p <= 0xD7AF) ||
				 (*p >= 0x1100 && *p <= 0x11FF))
				has_ko = true;
			else if ((*p >= L'a' && *p <= L'z') ||
				 (*p >= L'A' && *p <= L'Z'))
				has_en = true;
		}
		if (has_cjk && !has_ja && !has_ko)
			continue;
		if (has_ja) {
			++foreign;
			++ja_hits;
		} else if (has_ko) {
			++foreign;
			++ko_hits;
		} else if (has_en && !has_cjk) {
			++foreign;
			++en_hits;
		}
	}
	if (foreign < 3 || total <= 0 || foreign * 10 < total * 5)
		return NULL;
	if (ja_hits >= ko_hits && ja_hits >= en_hits && ja_hits > 0)
		return "ja";
	if (ko_hits >= ja_hits && ko_hits >= en_hits && ko_hits > 0)
		return "ko";
	return "en";
}

static bool append_lrc_buf(char **buf, size_t *len, size_t *cap,
			   const char *s, size_t slen);

static bool should_translate_line_w(const wchar_t *txt, const char *lang)
{
	const wchar_t *p;
	bool has_cjk = false;
	bool has_ja = false;
	bool has_ko = false;
	bool has_en = false;

	if (!txt || !*txt || !lang || is_meta_lyric_line_w(txt))
		return false;
	for (p = txt; *p; ++p) {
		if (*p >= 0x4E00 && *p <= 0x9FFF)
			has_cjk = true;
		else if (*p >= 0x3040 && *p <= 0x30FF)
			has_ja = true;
		else if ((*p >= 0xAC00 && *p <= 0xD7AF) ||
			 (*p >= 0x1100 && *p <= 0x11FF))
			has_ko = true;
		else if ((*p >= L'a' && *p <= L'z') ||
			 (*p >= L'A' && *p <= L'Z'))
			has_en = true;
	}
	if (strcmp(lang, "ja") == 0)
		return has_ja;
	if (strcmp(lang, "ko") == 0)
		return has_ko && !has_ja;
	return has_en && !has_cjk && !has_ja && !has_ko;
}

static bool has_untranslated_foreign_w(const struct win_lyrics_doc *doc,
				       const char *lang)
{
	int i;

	for (i = 0; doc && i < doc->count; ++i) {
		if (doc->lines[i].trans[0] == L'\0' &&
		    should_translate_line_w(doc->lines[i].text, lang))
			return true;
	}
	return false;
}

static void strip_inline_elrc_u8(const char *src, char *dst, size_t cap)
{
	size_t o = 0;
	bool in_tag = false;
	const char *p = src;

	while (p && *p && o + 1 < cap) {
		if (*p == '<') {
			in_tag = true;
			++p;
			continue;
		}
		if (in_tag) {
			if (*p == '>')
				in_tag = false;
			++p;
			continue;
		}
		dst[o++] = *p++;
	}
	while (o > 0 && (dst[o - 1] == ' ' || dst[o - 1] == '\t'))
		--o;
	dst[o] = '\0';
}

static bool parse_raw_lrc_ts_ms(const char *s, const char *rb, int64_t *out_ms)
{
	int mins = 0;
	int secs = 0;
	int frac = 0;
	int fdiv = 1;
	const char *p = s + 1;

	if (!s || !rb || p >= rb || !isdigit((unsigned char)*p))
		return false;
	while (p < rb && isdigit((unsigned char)*p))
		mins = mins * 10 + (*p++ - '0');
	if (p >= rb || *p != ':')
		return false;
	++p;
	if (p >= rb || !isdigit((unsigned char)*p))
		return false;
	while (p < rb && isdigit((unsigned char)*p))
		secs = secs * 10 + (*p++ - '0');
	if (p < rb && (*p == '.' || *p == ':')) {
		++p;
		while (p < rb && isdigit((unsigned char)*p) && fdiv < 1000) {
			frac = frac * 10 + (*p++ - '0');
			fdiv *= 10;
		}
	}
	*out_ms = (int64_t)mins * 60000LL + (int64_t)secs * 1000LL +
		  (int64_t)frac * (1000 / fdiv);
	return true;
}

/*
 * inject_trans_into_raw_lrc - 原样保留元数据、offset、多时间戳与 ELRC 逐字标记，
 * 按时间戳与顺序游标匹配，仅在尚无 " // " 译文的对应歌词行尾追加译文。
 */
static bool inject_trans_into_raw_lrc(const char *raw_lrc,
				      const struct win_lyrics_doc *doc,
				      char **out_lrc)
{
	char *buf = NULL;
	size_t len = 0;
	size_t cap = 0;
	const char *p = raw_lrc;
	char *t_cache = NULL;
	uint8_t *used;
	int i;

	if (!raw_lrc || !doc || doc->count <= 0 || !out_lrc)
		return false;
	*out_lrc = NULL;
	used = calloc((size_t)doc->count, 1);
	if (!used)
		return false;
	if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
	    (unsigned char)p[2] == 0xBF) {
		if (!append_lrc_buf(&buf, &len, &cap, p, 3)) {
			free(used);
			return false;
		}
		p += 3;
	}
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t raw_len = nl ? (size_t)(nl - p) : strlen(p);
		size_t line_len = raw_len;
		bool had_cr = false;
		bool appended_tr = false;
		bool has_raw_ts = false;
		int64_t raw_ts = 0;

		if (line_len > 0 && p[line_len - 1] == '\r') {
			--line_len;
			had_cr = true;
		}
		if (line_len > 0 && p[0] == '[') {
			const char *cur = p;
			const char *end = p + line_len;
			bool has_ts = false;

			while (cur < end && *cur == '[') {
				const char *rb = memchr(cur, ']',
							(size_t)(end - cur));

				if (!rb || cur + 1 >= rb ||
				    !isdigit((unsigned char)cur[1]))
					break;
				if (!has_raw_ts &&
				    parse_raw_lrc_ts_ms(cur, rb, &raw_ts))
					has_raw_ts = true;
				has_ts = true;
				cur = rb + 1;
			}
			if (has_ts && cur < end) {
				size_t body_len = (size_t)(end - cur);
				char *body = malloc(body_len + 1);
				char clean[1024];

				if (body) {
					memcpy(body, cur, body_len);
					body[body_len] = '\0';
					if (!strstr(body, " // ")) {
						const char *b = body;

						while (*b == ' ' || *b == '\t')
							++b;
						strip_inline_elrc_u8(
							b, clean,
							sizeof(clean));
						if (clean[0]) {
							wchar_t *wc =
								win_utf8_to_wide(
									clean);

							if (wc) {
								int best = -1;
								int64_t adj_ts =
									raw_ts +
									doc->offset_ms;
								int64_t best_diff =
									0x7FFFFFFFFFFFFFFFLL;

								if (adj_ts < 0)
									adj_ts = 0;
								for (i = 0; i < doc->count; ++i) {
									if (used[i] ||
									    !doc->lines[i].trans[0] ||
									    wcscmp(doc->lines[i].text, wc) != 0)
										continue;
									if (has_raw_ts) {
										int64_t d = doc->lines[i].time_ms - adj_ts;

										if (d < 0)
											d = -d;
										if (d < best_diff) {
											best_diff = d;
											best = i;
										}
									} else {
										best = i;
										break;
									}
								}
								if (best >= 0) {
									used[best] = 1;
									t_cache = win_wide_to_utf8(doc->lines[best].trans);
								}
								free(wc);
							}
						}
					}
					free(body);
				}
			}
		}
		if (!append_lrc_buf(&buf, &len, &cap, p, line_len)) {
			free(t_cache);
			free(used);
			free(buf);
			return false;
		}
		if (t_cache && *t_cache) {
			appended_tr =
				append_lrc_buf(&buf, &len, &cap, " // ", 4) &&
				append_lrc_buf(&buf, &len, &cap, t_cache,
					       strlen(t_cache));
			free(t_cache);
			t_cache = NULL;
			if (!appended_tr) {
				free(used);
				free(buf);
				return false;
			}
		} else {
			free(t_cache);
			t_cache = NULL;
		}
		if (had_cr && !append_lrc_buf(&buf, &len, &cap, "\r", 1)) {
			free(used);
			free(buf);
			return false;
		}
		if (nl) {
			if (!append_lrc_buf(&buf, &len, &cap, "\n", 1)) {
				free(used);
				free(buf);
				return false;
			}
			p = nl + 1;
		} else {
			break;
		}
	}
	free(used);
	*out_lrc = buf;
	return buf != NULL;
}

static bool append_lrc_buf(char **buf, size_t *len, size_t *cap,
			   const char *s, size_t slen)
{
	if (*len + slen + 1 > *cap) {
		size_t ncap = (*cap == 0 ? 4096 : *cap * 2);
		char *nb;

		while (ncap < *len + slen + 1)
			ncap *= 2;
		nb = realloc(*buf, ncap);
		if (!nb)
			return false;
		*buf = nb;
		*cap = ncap;
	}
	memcpy(*buf + *len, s, slen);
	*len += slen;
	(*buf)[*len] = '\0';
	return true;
}

static int merge_tlyric_into_doc(struct win_lyrics_doc *orig,
				 const char *tlyric_utf8)
{
	struct win_lyrics_doc tdoc = { 0 };
	int merged = 0;
	int i;

	if (!orig || !tlyric_utf8 || !*tlyric_utf8)
		return 0;
	if (!parse_lrc_text(tlyric_utf8, &tdoc) || tdoc.count <= 0) {
		win_lyrics_free(&tdoc);
		return 0;
	}
	for (i = 0; i < orig->count; ++i) {
		int64_t lms = orig->lines[i].time_ms;
		int64_t best_diff = 201;
		int best_j = -1;
		int j;

		if (orig->lines[i].trans[0] != L'\0' ||
		    !orig->lines[i].text[0])
			continue;
		for (j = 0; j < tdoc.count; ++j) {
			int64_t diff = tdoc.lines[j].time_ms - lms;

			if (diff < 0)
				diff = -diff;
			if (!tdoc.lines[j].text[0])
				continue;
			if (diff < best_diff) {
				best_diff = diff;
				best_j = j;
				if (diff == 0)
					break;
			}
		}
		if (best_j >= 0 &&
		    wcscmp(tdoc.lines[best_j].text, orig->lines[i].text) != 0) {
			win_swprintf(orig->lines[i].trans, 256, L"%ls",
				     tdoc.lines[best_j].text);
			++merged;
		}
	}
	win_lyrics_free(&tdoc);
	return merged;
}

static bool is_bad_mymem_text(const char *s)
{
	if (!s || !*s)
		return true;
	if (strstr(s, "MYMEMORY WARNING") ||
	    strstr(s, "PLEASE SELECT TWO DISTINCT") ||
	    strstr(s, "QUERY LENGTH LIMIT"))
		return true;
	return false;
}

static bool mymem_translate_chunk(const char *lang, const char *joined_u8,
				  char **out_u8)
{
	wchar_t *enc;
	wchar_t *url;
	char *json;
	const char *rd;
	const char *obj;
	const char *oend;
	const char *tt;
	char *decoded = NULL;
	bool ok = false;

	if (!lang || !joined_u8 || !*joined_u8 || !out_u8)
		return false;
	*out_u8 = NULL;
	enc = calloc(2048, sizeof(wchar_t));
	url = calloc(2560, sizeof(wchar_t));
	if (!enc || !url) {
		free(enc);
		free(url);
		return false;
	}
	url_encode_utf8(joined_u8, enc, 2048);
	win_swprintf(url, 2560,
		     L"https://api.mymemory.translated.net/get"
		     L"?q=%ls&langpair=%hs%%7Czh-CN",
		     enc, lang);
	free(enc);
	json = curl_https_get(url, NULL, NULL);
	free(url);
	if (!json)
		return false;
	rd = strstr(json, "\"responseData\"");
	obj = rd ? strchr(rd, '{') : NULL;
	oend = obj ? match_bracket(obj, '{', '}') : NULL;
	tt = oend ? strstr(obj, "\"translatedText\"") : NULL;
	if (tt && tt < oend) {
		tt += 16;
		while (tt < oend && (*tt == ' ' || *tt == ':' || *tt == '\t'))
			++tt;
		if (tt < oend && *tt == '"' &&
		    decode_json_str_dyn(tt, &decoded) && decoded &&
		    !is_bad_mymem_text(decoded)) {
			*out_u8 = decoded;
			decoded = NULL;
			ok = true;
		}
	}
	free(decoded);
	free(json);
	return ok;
}

static int translate_doc_mymemory(struct win_lyrics_doc *doc, const char *lang)
{
	int idxs[12];
	char chunk[512];
	int total_tr = 0;
	int chunks_done = 0;
	int i = 0;

	if (!doc || !lang)
		return 0;
	while (i < doc->count && chunks_done < 25) {
		int cnt = 0;
		size_t used = 0;
		char *tr_block = NULL;

		chunk[0] = '\0';
		while (i < doc->count && cnt < 10) {
			const wchar_t *txt = doc->lines[i].text;
			char *u8;
			size_t ulen;

			if (!txt || !*txt || doc->lines[i].trans[0] != L'\0' ||
			    !should_translate_line_w(txt, lang)) {
				++i;
				continue;
			}
			u8 = win_wide_to_utf8(txt);
			if (!u8 || !*u8) {
				free(u8);
				++i;
				continue;
			}
			ulen = strlen(u8);
			if (cnt > 0 && used + ulen + 1 > 340) {
				free(u8);
				break;
			}
			if (used + ulen + 2 >= sizeof(chunk)) {
				free(u8);
				++i;
				continue;
			}
			if (cnt > 0)
				chunk[used++] = '\n';
			memcpy(chunk + used, u8, ulen);
			used += ulen;
			chunk[used] = '\0';
			free(u8);
			idxs[cnt++] = i++;
		}
		if (cnt == 0)
			break;
		++chunks_done;
		if (!mymem_translate_chunk(lang, chunk, &tr_block) || !tr_block) {
			free(tr_block);
			continue;
		}
		{
			char *lines_ptr[12];
			int nlines = 0;
			char *cur = tr_block;

			while (cur && nlines < 12) {
				char *nl = strchr(cur, '\n');

				if (nl) {
					if (nl > cur && nl[-1] == '\r')
						nl[-1] = '\0';
					*nl = '\0';
				}
				lines_ptr[nlines++] = cur;
				cur = nl ? nl + 1 : NULL;
			}
			if (nlines == cnt) {
				int k;

				for (k = 0; k < cnt; ++k) {
					wchar_t *wtr = win_utf8_to_wide(
						lines_ptr[k]);

					if (wtr && *wtr &&
					    wcscmp(wtr,
						   doc->lines[idxs[k]].text) != 0) {
						win_swprintf(
							doc->lines[idxs[k]].trans,
							256, L"%ls", wtr);
						++total_tr;
					}
					free(wtr);
				}
			}
		}
		free(tr_block);
	}
	return total_tr;
}

static bool is_title_relevant(const wchar_t *query, const char *obj,
			      const char *oend)
{
	char name_u8[256];
	wchar_t *wname;
	wchar_t ql[256];
	wchar_t nl[256];
	size_t qi = 0;
	size_t ni = 0;
	const wchar_t *p;

	if (!query || !*query)
		return false;
	if (!json_find_str_in(obj, oend, "name", name_u8, sizeof(name_u8)))
		return false;
	wname = win_utf8_to_wide(name_u8);
	if (!wname || !*wname) {
		free(wname);
		return false;
	}
	/* 归一化（去空白标点并转小写）后要求有子串包含或 >=2 字共同词元 */
	for (p = query; *p && qi + 1 < 256; ++p) {
		if (*p > 0x20 && !wcschr(L"()[]【】（）-—_·.,!?\"'", *p))
			ql[qi++] = (wchar_t)towlower(*p);
	}
	ql[qi] = L'\0';
	for (p = wname; *p && ni + 1 < 256; ++p) {
		if (*p > 0x20 && !wcschr(L"()[]【】（）-—_·.,!?\"'", *p))
			nl[ni++] = (wchar_t)towlower(*p);
	}
	nl[ni] = L'\0';
	free(wname);
	if (qi == 0 || ni == 0)
		return false;
	if (wcsstr(nl, ql) || wcsstr(ql, nl))
		return true;
	/* 长度 >= 2 时要求至少命中一个 2 字符连续切片（防止无关模糊结果覆盖本地歌词） */
	if (qi >= 2 && ni >= 2) {
		size_t i;

		for (i = 0; i + 1 < ni; ++i) {
			wchar_t bi[3] = { nl[i], nl[i + 1], L'\0' };

			if (wcsstr(ql, bi))
				return true;
		}
	}
	return false;
}

static bool is_instrumental_name(const char *obj, const char *oend)
{
	char name[256];

	if (!json_find_str_in(obj, oend, "name", name, sizeof(name)))
		return false;
	return strstr(name, "Instrumental") || strstr(name, "instrumental") ||
	       strstr(name, "\xE4\xBC\xB4\xE5\xA5\x8F") ||
	       strstr(name, "\xE7\xBA\xAF\xE9\x9F\xB3\xE4\xB9\x90");
}

static bool read_file_utf8_raw(const wchar_t *path, char **out_buf)
{
	FILE *fp = _wfopen(path, L"rb");
	long sz;
	char *buf;

	*out_buf = NULL;
	if (!fp)
		return false;
	if (fseek(fp, 0, SEEK_END) != 0 || (sz = ftell(fp)) <= 0 ||
	    sz > 4 * 1024 * 1024 || fseek(fp, 0, SEEK_SET) != 0) {
		fclose(fp);
		return false;
	}
	buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(fp);
		return false;
	}
	if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
		free(buf);
		fclose(fp);
		return false;
	}
	buf[sz] = '\0';
	fclose(fp);
	*out_buf = buf;
	return true;
}

static int ensure_managed_lrc_bilingual(const wchar_t *track_fname)
{
	wchar_t path[WIN_PATH_CAP];
	struct win_lyrics_doc doc = { 0 };
	const char *lang;
	int added;
	char *raw = NULL;
	char *merged = NULL;

	if (!managed_lrc_path(track_fname, path, WIN_PATH_CAP) ||
	    !win_is_regular_file(path) || !parse_lrc_file(path, &doc))
		return 0;
	lang = detect_foreign_lang(&doc);
	if (!lang || !has_untranslated_foreign_w(&doc, lang)) {
		win_lyrics_free(&doc);
		return 0;
	}
	added = translate_doc_mymemory(&doc, lang);
	if (added > 0 && read_file_utf8_raw(path, &raw) &&
	    inject_trans_into_raw_lrc(raw, &doc, &merged) && merged) {
		if (!write_managed_lrc_atomic(track_fname, merged, true))
			added = 0;
	} else {
		added = 0;
	}
	free(raw);
	free(merged);
	win_lyrics_free(&doc);
	return added;
}

static bool try_fetch_netease(const wchar_t *query, const wchar_t *track_fname,
			      int *out_lines, int *out_trans)
{
	char *u8 = win_wide_to_utf8(query);
	wchar_t enc[512];
	wchar_t url[1024];
	char *sjson = NULL;
	const char *songs;
	const char *arr;
	const char *aend;
	int pass;
	bool query_wants_inst;
	bool ok = false;

	if (out_trans)
		*out_trans = 0;
	if (!u8 || !*u8) {
		free(u8);
		return false;
	}
	query_wants_inst = strstr(u8, "Instrumental") != NULL ||
			   strstr(u8, "instrumental") != NULL ||
			   strstr(u8, "\xE4\xBC\xB4\xE5\xA5\x8F") != NULL ||
			   strstr(u8, "\xE7\xBA\xAF\xE9\x9F\xB3\xE4\xB9\x90") != NULL;
	url_encode_utf8(u8, enc, 512);
	free(u8);
	win_swprintf(url, 1024,
		   L"https://music.163.com/api/search/get/web"
		   L"?s=%ls&type=1&limit=5", enc);
	sjson = curl_https_get(url, L"https://music.163.com/", NULL);
	if (!sjson)
		return false;

	songs = strstr(sjson, "\"songs\"");
	arr = songs ? strchr(songs, '[') : NULL;
	aend = arr ? match_bracket(arr, '[', ']') : NULL;
	/* 第 0 轮优先非纯音乐/非伴奏版本；第 1 轮放宽兜底 */
	for (pass = 0; pass < 2 && !ok; ++pass) {
		const char *p = arr ? arr + 1 : NULL;
		int tried = 0;

		while (p && aend && p < aend && tried < 5) {
			const char *obj = strchr(p, '{');
			const char *oend;
			double id_d = 0.0;
			int64_t sid;
			char *ljson;
			char *lrc = NULL;
			char *tlrc = NULL;

			if (!obj || obj >= aend)
				break;
			oend = match_bracket(obj, '{', '}');
			if (!oend || oend > aend)
				break;
			p = oend + 1;
			if (!is_title_relevant(query, obj, oend))
				continue;
			if (pass == 0 && !query_wants_inst &&
			    is_instrumental_name(obj, oend))
				continue;
			/* 取歌曲顶层 id：跳过嵌套 album/artists 中的 id */
			if (json_find_num_in(obj, oend, "id", &id_d)) {
				const char *scan = obj;

				while (scan < oend) {
					const char *hit = strstr(scan, "\"id\"");

					if (!hit || hit >= oend)
						break;
					{
						int depth = 0;
						bool in_s = false;
						const char *q;

						for (q = obj; q < hit; ++q) {
							if (in_s) {
								if (*q == '\\' && q[1])
									++q;
								else if (*q == '"')
									in_s = false;
							} else if (*q == '"') {
								in_s = true;
							} else if (*q == '{' ||
								   *q == '[') {
								++depth;
							} else if (*q == '}' ||
								   *q == ']') {
								--depth;
							}
						}
						if (depth == 1) {
							json_find_num_in(
								hit, oend,
								"id", &id_d);
							break;
						}
					}
					scan = hit + 4;
				}
			}
			sid = (int64_t)id_d;
			if (sid <= 0)
				continue;
			++tried;

			win_swprintf(url, 1024,
				   L"https://music.163.com/api/song/lyric"
				   L"?os=pc&id=%lld&lv=-1&kv=-1&tv=-1",
				   (long long)sid);
			ljson = curl_https_get(url, L"https://music.163.com/",
					       NULL);
			if (!ljson)
				continue;
			if (json_extract_nested_lyric(ljson, "lrc", &lrc) &&
			    lrc && *lrc) {
				struct win_lyrics_doc check = { 0 };

				if (parse_lrc_text(lrc, &check) &&
				    check.count >= 3) {
					int tcnt = 0;
					char *merged = NULL;
					const char *save_txt = lrc;

					if (json_extract_nested_lyric(
						    ljson, "tlyric", &tlrc) &&
					    tlrc && *tlrc) {
						tcnt = merge_tlyric_into_doc(
							&check, tlrc);
						if (tcnt > 0 &&
						    inject_trans_into_raw_lrc(
							    lrc, &check,
							    &merged) &&
						    merged)
							save_txt = merged;
					}
					if (write_managed_lrc_atomic(
						    track_fname, save_txt,
						    true)) {
						*out_lines = check.count;
						if (out_trans)
							*out_trans = tcnt;
						ok = true;
					}
					free(merged);
					free(tlrc);
				}
				win_lyrics_free(&check);
			}
			free(lrc);
			free(ljson);
			if (ok)
				break;
		}
	}
	free(sjson);
	return ok;
}

static bool try_fetch_lrclib(const wchar_t *query, const wchar_t *track_fname,
			     int *out_lines)
{
	char *u8 = win_wide_to_utf8(query);
	wchar_t enc[512];
	wchar_t url[1024];
	char *json = NULL;
	const char *p;
	bool ok = false;

	if (!u8 || !*u8) {
		free(u8);
		return false;
	}
	url_encode_utf8(u8, enc, 512);
	free(u8);
	win_swprintf(url, 1024, L"https://lrclib.net/api/search?q=%ls", enc);
	json = curl_https_get(url, NULL, NULL);
	if (!json)
		return false;

	p = json;
	while (p && (p = strstr(p, "\"syncedLyrics\"")) != NULL) {
		const char *q = p + 14;
		char *lrc = NULL;

		while (*q == ' ' || *q == ':' || *q == '\t')
			++q;
		if (*q == '"' && decode_json_str_dyn(q, &lrc) && lrc) {
			struct win_lyrics_doc check = { 0 };

			if (parse_lrc_text(lrc, &check) && check.count >= 3 &&
			    write_managed_lrc_atomic(track_fname, lrc, true)) {
				*out_lines = check.count;
				ok = true;
			}
			win_lyrics_free(&check);
			free(lrc);
			if (ok)
				break;
		}
		p += 14;
	}
	free(json);
	return ok;
}

static DWORD WINAPI lyrics_fetch_worker(LPVOID arg)
{
	struct fetch_job *job = arg;
	struct win_lyrics_fetch_res *res = calloc(1, sizeof(*res));
	wchar_t query[WIN_PATH_CAP];
	wchar_t src_url[1024] = { 0 };
	wchar_t bvid[16] = { 0 };
	int page = 1;
	int lines = 0;
	int trans_lines = 0;
	bool ok = false;
	bool bili_needs_cookie = false;
	const wchar_t *source_label = NULL;

	if (!res)
		goto out;
	win_swprintf(res->track_fname, WIN_PATH_CAP, L"%ls", job->track_fname);
	res->track_fname[WIN_PATH_CAP - 1] = L'\0';
	clean_query_title(job->title, query, WIN_PATH_CAP);

	/* 1. 优先尝试曲目来源视频的平台字幕（B 站 CC / YouTube 字幕） */
	if (win_lyrics_get_source(job->track_fname, src_url, 1024)) {
		if (extract_bvid_from_url(src_url, bvid, &page)) {
			ok = try_fetch_bili_sub_by_bvid(
				bvid, page, job->track_fname,
				&bili_needs_cookie);
		} else {
			ok = try_fetch_yt_sub_by_url(src_url, job->track_fname);
		}
		if (ok)
			source_label = L"视频字幕";
	} else {
		/* 2. 兼容 1.3.0 旧版导入曲目：无来源记录时尝试按标题检索 B 站字幕 */
		ok = try_fetch_bili_sub_by_search(query, job->track_fname,
						  &bili_needs_cookie);
		if (ok)
			source_label = L"视频字幕";
	}

	/* 3. 网易云音乐公开同步歌词接口（含官方 tlyric 中文翻译自动合并） */
	if (!ok && try_fetch_netease(query, job->track_fname, &lines,
				     &trans_lines)) {
		ok = true;
		source_label = trans_lines > 0 ? L"网易云音乐·双语"
					       : L"网易云音乐";
	}
	if (!ok && _wcsicmp(query, job->title) != 0 &&
	    try_fetch_netease(job->title, job->track_fname, &lines,
			      &trans_lines)) {
		ok = true;
		source_label = trans_lines > 0 ? L"网易云音乐·双语"
					       : L"网易云音乐";
	}

	/* 4. 回退 LRCLIB 国际公开同步歌词库 */
	if (!ok && try_fetch_lrclib(query, job->track_fname, &lines)) {
		ok = true;
		source_label = L"LRCLIB";
	}

	/* 5. 若为外语歌词且无译文（含旧版本曲库已存 .lrc），自动免 Key 补全中文翻译 */
	if (ok && trans_lines == 0) {
		int auto_tr = ensure_managed_lrc_bilingual(job->track_fname);

		if (auto_tr > 0) {
			trans_lines = auto_tr;
			source_label = L"在线翻译·双语";
		}
	} else if (!ok) {
		int auto_tr = ensure_managed_lrc_bilingual(job->track_fname);

		if (auto_tr > 0) {
			ok = true;
			trans_lines = auto_tr;
			source_label = L"现有歌词·已补翻译";
		}
	}

	res->ok = ok;
	if (ok) {
		if (lines > 0 && trans_lines > 0)
			win_swprintf(res->message, 256,
				   L"已匹配双语歌词（%ls，%d 句 / %d 译）",
				   source_label ? source_label : L"在线",
				   lines, trans_lines);
		else if (lines > 0)
			win_swprintf(res->message, 256,
				   L"已匹配同步歌词（%ls，%d 句）",
				   source_label ? source_label : L"在线",
				   lines);
		else if (trans_lines > 0)
			win_swprintf(res->message, 256,
				   L"已补充双语翻译（%ls，%d 句）",
				   source_label ? source_label : L"在线",
				   trans_lines);
		else
			win_swprintf(res->message, 256,
				   L"已匹配同步歌词（%ls）",
				   source_label ? source_label : L"视频字幕");
	} else if (bili_needs_cookie) {
		win_swprintf(res->message, 256,
			   L"该 B 站视频含 CC 字幕，请先在设置中导入 B 站 "
			   L"cookies.txt 后重试，或手动导入 .lrc");
	} else {
		win_swprintf(res->message, 256,
			   L"未匹配到同步歌词（纯音乐或小众曲目可手动导入 .lrc）");
	}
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
	win_swprintf(job->track_fname, WIN_PATH_CAP, L"%ls", track_fname);
	job->track_fname[WIN_PATH_CAP - 1] = L'\0';
	win_swprintf(job->title, WIN_PATH_CAP, L"%ls", title);
	job->title[WIN_PATH_CAP - 1] = L'\0';
	th = CreateThread(NULL, 0, lyrics_fetch_worker, job, 0, NULL);
	if (!th) {
		free(job);
		return false;
	}
	CloseHandle(th);
	return true;
}
