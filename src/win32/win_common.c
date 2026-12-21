/* SPDX-License-Identifier: GPL-3.0-only */
#include <shlobj.h>
#include <knownfolders.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_common.h"

/* Windows 保留设备名（不区分大小写，独立或后接 '.' 均不可作文件名） */
static const wchar_t *const reserved_names[] = {
	L"CON", L"PRN", L"AUX", L"NUL",
	L"COM1", L"COM2", L"COM3", L"COM4", L"COM5",
	L"COM6", L"COM7", L"COM8", L"COM9",
	L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5",
	L"LPT6", L"LPT7", L"LPT8", L"LPT9",
	NULL,
};

wchar_t *win_utf8_to_wide(const char *s)
{
	int n;
	wchar_t *w;

	if (!s)
		return NULL;
	n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	if (n <= 0)
		return NULL;
	w = malloc((size_t)n * sizeof(*w));
	if (!w)
		return NULL;
	if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) <= 0) {
		free(w);
		return NULL;
	}
	return w;
}

char *win_wide_to_utf8(const wchar_t *w)
{
	int n;
	char *s;

	if (!w)
		return NULL;
	n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	if (n <= 0)
		return NULL;
	s = malloc((size_t)n);
	if (!s)
		return NULL;
	if (WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL) <= 0) {
		free(s);
		return NULL;
	}
	return s;
}

bool win_file_exists(const wchar_t *path)
{
	DWORD attr;

	if (!path || !*path)
		return false;
	attr = GetFileAttributesW(path);
	return attr != INVALID_FILE_ATTRIBUTES;
}

bool win_is_regular_file(const wchar_t *path)
{
	DWORD attr;

	if (!path || !*path)
		return false;
	attr = GetFileAttributesW(path);
	return attr != INVALID_FILE_ATTRIBUTES &&
	       (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool win_ensure_dir(const wchar_t *path)
{
	wchar_t buf[WIN_PATH_CAP];
	wchar_t *p;
	size_t len;

	if (!path || !*path)
		return false;
	len = wcslen(path);
	if (len >= WIN_PATH_CAP)
		return false;
	wmemcpy(buf, path, len + 1);

	for (p = buf; *p; ++p) {
		if (*p != L'\\' && *p != L'/')
			continue;
		if (p == buf || (p == buf + 2 && buf[1] == L':'))
			continue;
		*p = L'\0';
		CreateDirectoryW(buf, NULL);
		*p = L'\\';
	}
	if (CreateDirectoryW(buf, NULL))
		return true;
	return GetLastError() == ERROR_ALREADY_EXISTS;
}

static bool get_local_appdata(wchar_t *out, size_t cap)
{
	PWSTR known = NULL;
	DWORD env_len;
	int n;

	/* 优先尊重测试或用户显式覆盖的 LOCALAPPDATA 环境变量 */
	env_len = GetEnvironmentVariableW(L"LOCALAPPDATA", out, (DWORD)cap);
	if (env_len > 0 && env_len < cap)
		return true;
	if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL,
					   &known))) {
		n = _snwprintf(out, cap, L"%ls", known);
		CoTaskMemFree(known);
		return n > 0 && (size_t)n < cap;
	}
	return false;
}

static bool build_sub(const wchar_t *root, const wchar_t *sub,
		      wchar_t *out, size_t cap)
{
	int n;

	if (sub)
		n = _snwprintf(out, cap, L"%ls\\%ls\\%ls",
			       root, WIN_APP_NAME, sub);
	else
		n = _snwprintf(out, cap, L"%ls\\%ls", root, WIN_APP_NAME);
	if (n <= 0 || (size_t)n >= cap)
		return false;
	return win_ensure_dir(out);
}

bool win_config_dir(wchar_t *out, size_t cap)
{
	wchar_t root[WIN_PATH_CAP];

	if (!get_local_appdata(root, WIN_PATH_CAP))
		return false;
	return build_sub(root, NULL, out, cap);
}

bool win_audio_dir(wchar_t *out, size_t cap)
{
	wchar_t root[WIN_PATH_CAP];

	if (!get_local_appdata(root, WIN_PATH_CAP))
		return false;
	return build_sub(root, L"audio", out, cap);
}

static bool get_tmp_root(wchar_t *out, size_t cap)
{
	DWORD n = GetTempPathW((DWORD)cap, out);

	if (n == 0 || n >= cap)
		return false;
	while (n > 0 && (out[n - 1] == L'\\' || out[n - 1] == L'/'))
		out[--n] = L'\0';
	return n > 0;
}

bool win_tmp_video_dir(wchar_t *out, size_t cap)
{
	wchar_t root[WIN_PATH_CAP];

	if (!get_tmp_root(root, WIN_PATH_CAP))
		return false;
	return build_sub(root, L"video", out, cap);
}

bool win_tmp_work_dir(wchar_t *out, size_t cap)
{
	wchar_t root[WIN_PATH_CAP];

	if (!get_tmp_root(root, WIN_PATH_CAP))
		return false;
	return build_sub(root, L"work", out, cap);
}

bool win_cookies_path(wchar_t *out, size_t cap)
{
	wchar_t dir[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(dir, WIN_PATH_CAP))
		return false;
	n = _snwprintf(out, cap, L"%ls\\cookies.txt", dir);
	if (n <= 0 || (size_t)n >= cap)
		return false;
	return win_is_regular_file(out);
}

static bool is_reserved_name(const wchar_t *name)
{
	const wchar_t *dot = wcschr(name, L'.');
	size_t blen = dot ? (size_t)(dot - name) : wcslen(name);
	size_t i;

	for (i = 0; reserved_names[i]; ++i) {
		size_t rlen = wcslen(reserved_names[i]);

		if (blen == rlen &&
		    _wcsnicmp(name, reserved_names[i], rlen) == 0)
			return true;
	}
	return false;
}

void win_sanitize_filename(const wchar_t *src, wchar_t *dst, size_t cap)
{
	wchar_t tmp[WIN_PATH_CAP];
	size_t len = 0;
	size_t start = 0;
	size_t i;

	if (!dst || cap == 0)
		return;
	dst[0] = L'\0';
	if (!src)
		return;

	for (i = 0; src[i] && len + 1 < WIN_PATH_CAP; ++i) {
		wchar_t c = src[i];

		if (c < 0x20 || wcschr(L"<>:\"/\\|?*", c) != NULL)
			c = L'_';
		tmp[len++] = c;
	}
	tmp[len] = L'\0';

	while (start < len && iswspace(tmp[start]))
		++start;
	/* Windows 不允许文件名以点号或空白结尾 */
	while (len > start &&
	       (iswspace(tmp[len - 1]) || tmp[len - 1] == L'.'))
		--len;
	tmp[len] = L'\0';

	if (len == start)
		return;
	if (is_reserved_name(tmp + start))
		_snwprintf(dst, cap, L"_%ls", tmp + start);
	else
		_snwprintf(dst, cap, L"%ls", tmp + start);
	dst[cap - 1] = L'\0';
}

static char *strip_dup_utf8(const char *start, const char *end)
{
	size_t len;
	char *out;

	while (start < end && isspace((unsigned char)*start))
		++start;
	while (end > start && isspace((unsigned char)end[-1]))
		--end;
	len = (size_t)(end - start);
	out = malloc(len + 1);
	if (!out)
		return NULL;
	memcpy(out, start, len);
	out[len] = '\0';
	return out;
}

char *win_tail_utf8(const char *s, size_t max)
{
	size_t len;
	const char *p;

	if (!s)
		return strip_dup_utf8("", "");
	len = strlen(s);
	p = s;
	if (len > max) {
		p = s + len - max;
		/* 跳过 UTF-8 续字节，防止截断多字节字符 */
		while ((*p & 0xC0) == 0x80)
			++p;
	}
	return strip_dup_utf8(p, s + len);
}

char *win_last_line_utf8(const char *s)
{
	const char *best_s = "";
	const char *best_e = best_s;
	const char *p = s;

	if (!s)
		return strip_dup_utf8("", "");
	while (*p) {
		const char *eol = p;
		const char *a;
		const char *b;

		while (*eol && *eol != '\n' && *eol != '\r')
			++eol;
		a = p;
		b = eol;
		while (a < b && isspace((unsigned char)*a))
			++a;
		while (b > a && isspace((unsigned char)b[-1]))
			--b;
		if (b > a) {
			best_s = a;
			best_e = b;
		}
		p = *eol ? eol + 1 : eol;
	}
	return strip_dup_utf8(best_s, best_e);
}

static wchar_t *bytes_to_wide_auto(const char *s)
{
	int n;
	wchar_t *w;

	if (!s || !*s)
		return NULL;
	/* 优先严格 UTF-8 解码，失败回退系统 ANSI（如 yt-dlp 输出） */
	n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
	if (n > 0) {
		w = malloc((size_t)n * sizeof(*w));
		if (w && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s,
					     -1, w, n) > 0)
			return w;
		free(w);
	}
	n = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
	if (n <= 0)
		return NULL;
	w = malloc((size_t)n * sizeof(*w));
	if (!w)
		return NULL;
	if (MultiByteToWideChar(CP_ACP, 0, s, -1, w, n) <= 0) {
		free(w);
		return NULL;
	}
	return w;
}

wchar_t *win_error_msg(const wchar_t *prefix, const char *err)
{
	char *tail = win_tail_utf8(err ? err : "", 300);
	wchar_t *wtail = tail && *tail ? bytes_to_wide_auto(tail) : NULL;
	const wchar_t *detail = wtail ? wtail : L"未知错误";
	size_t cap = wcslen(prefix) + wcslen(detail) + 8;
	wchar_t *msg = malloc(cap * sizeof(*msg));

	if (msg)
		_snwprintf(msg, cap, L"%ls: %ls", prefix, detail);
	free(tail);
	free(wtail);
	return msg;
}

/* ---------- 子进程命令行构造与流式读取 ---------- */

struct wbuf {
	wchar_t	*data;
	size_t	len;
	size_t	cap;
};

static bool wbuf_push(struct wbuf *b, wchar_t c)
{
	if (b->len + 2 > b->cap) {
		size_t ncap = b->cap ? b->cap * 2 : 256;
		wchar_t *nb = realloc(b->data, ncap * sizeof(*nb));

		if (!nb)
			return false;
		b->data = nb;
		b->cap = ncap;
	}
	b->data[b->len++] = c;
	b->data[b->len] = L'\0';
	return true;
}

/* 按 Windows CommandLineToArgvW 规则转义单个参数 */
static bool append_quoted_arg(struct wbuf *b, const wchar_t *arg)
{
	bool quote = !*arg || wcspbrk(arg, L" \t\n\v\"") != NULL;
	size_t i;

	if (!quote) {
		for (i = 0; arg[i]; ++i) {
			if (!wbuf_push(b, arg[i]))
				return false;
		}
		return true;
	}
	if (!wbuf_push(b, L'"'))
		return false;
	for (i = 0; arg[i]; ++i) {
		size_t bs = 0;

		while (arg[i] == L'\\') {
			++bs;
			++i;
		}
		if (!arg[i]) {
			bs *= 2;
			while (bs--) {
				if (!wbuf_push(b, L'\\'))
					return false;
			}
			break;
		}
		if (arg[i] == L'"')
			bs = bs * 2 + 1;
		while (bs--) {
			if (!wbuf_push(b, L'\\'))
				return false;
		}
		if (!wbuf_push(b, arg[i]))
			return false;
	}
	return wbuf_push(b, L'"');
}

static wchar_t *build_cmdline(const wchar_t *const *argv)
{
	struct wbuf b = { 0 };
	size_t i;

	for (i = 0; argv[i]; ++i) {
		if (i > 0 && !wbuf_push(&b, L' ')) {
			free(b.data);
			return NULL;
		}
		if (!append_quoted_arg(&b, argv[i])) {
			free(b.data);
			return NULL;
		}
	}
	return b.data;
}

/* 复制当前进程环境块并追加 PYTHONUTF8=1 与 PYTHONIOENCODING=utf-8 */
static wchar_t *build_utf8_env(void)
{
	static const wchar_t extra[] =
		L"PYTHONUTF8=1\0PYTHONIOENCODING=utf-8\0";
	LPWCH cur = GetEnvironmentStringsW();
	const wchar_t *p;
	size_t cur_len = 0;
	size_t extra_len = (sizeof(extra) / sizeof(extra[0])) - 1;
	wchar_t *out;

	if (!cur)
		return NULL;
	p = cur;
	while (*p) {
		size_t n = wcslen(p) + 1;

		cur_len += n;
		p += n;
	}
	out = malloc((cur_len + extra_len + 1) * sizeof(*out));
	if (out) {
		wmemcpy(out, cur, cur_len);
		wmemcpy(out + cur_len, extra, extra_len);
		out[cur_len + extra_len] = L'\0';
	}
	FreeEnvironmentStringsW(cur);
	return out;
}

struct cbuf {
	char	*data;
	size_t	len;
	size_t	cap;
};

static bool cbuf_append(struct cbuf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		size_t ncap = b->cap ? b->cap * 2 : 1024;

		while (ncap < b->len + n + 1)
			ncap *= 2;
		char *nb = realloc(b->data, ncap);

		if (!nb)
			return false;
		b->data = nb;
		b->cap = ncap;
	}
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
	return true;
}

static void feed_lines(struct cbuf *line, const char *chunk, size_t n,
		       win_line_fn on_line, void *data)
{
	size_t i;

	for (i = 0; i < n; ++i) {
		char c = chunk[i];

		if (c == '\r' || c == '\n') {
			if (line->len > 0) {
				if (on_line)
					on_line(line->data, data);
				line->len = 0;
				line->data[0] = '\0';
			}
		} else {
			cbuf_append(line, &c, 1);
		}
	}
}

static bool spawn_and_read(const wchar_t *const *argv, win_line_fn on_line,
			   void *data, char **all_out)
{
	SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
	HANDLE rpipe = NULL;
	HANDLE wpipe = NULL;
	STARTUPINFOW si = { 0 };
	PROCESS_INFORMATION pi = { 0 };
	wchar_t *cmdline = NULL;
	wchar_t *env = NULL;
	struct cbuf all = { 0 };
	struct cbuf line = { 0 };
	char chunk[2048];
	DWORD nread = 0;
	DWORD code = 1;
	bool ok = false;

	if (!CreatePipe(&rpipe, &wpipe, &sa, 0))
		return false;
	SetHandleInformation(rpipe, HANDLE_FLAG_INHERIT, 0);

	cmdline = build_cmdline(argv);
	env = build_utf8_env();
	if (!cmdline) {
		/* 命令行构造失败：释放管道与环境块 */
		goto out_pipes;
	}

	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	si.hStdOutput = wpipe;
	si.hStdError = wpipe;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

	if (!CreateProcessW(NULL, cmdline, NULL, NULL, TRUE,
			    CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
			    env, NULL, &si, &pi)) {
		const char *err =
			"无法启动外部程序，请安装 yt-dlp 与 ffmpeg（或运行安装目录中的 install_deps.ps1）";

		cbuf_append(&all, err, strlen(err));
		/* 启动失败：关闭管道并释放缓冲 */
		goto out_pipes;
	}

	/* 父进程关闭写端，以便子进程退出后 ReadFile 及时返回 EOF */
	CloseHandle(wpipe);
	wpipe = NULL;

	while (ReadFile(rpipe, chunk, sizeof(chunk), &nread, NULL) &&
	       nread > 0) {
		/* 限制子进程总日志缓存上限 256 KB，防止异常工具刷屏耗尽内存 */
		if (all.len > 262144) {
			size_t keep = 65536;

			memmove(all.data, all.data + (all.len - keep), keep);
			all.len = keep;
			all.data[all.len] = '\0';
		}
		cbuf_append(&all, chunk, nread);
		if (on_line)
			feed_lines(&line, chunk, nread, on_line, data);
	}
	if (on_line && line.len > 0)
		on_line(line.data, data);

	WaitForSingleObject(pi.hProcess, INFINITE);
	if (GetExitCodeProcess(pi.hProcess, &code) && code == 0)
		ok = true;

	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
out_pipes:
	/* 统一释放管道句柄与临时内存 */
	if (wpipe)
		CloseHandle(wpipe);
	CloseHandle(rpipe);
	free(cmdline);
	free(env);
	free(line.data);
	if (all_out)
		*all_out = all.data ? all.data : strip_dup_utf8("", "");
	else
		free(all.data);
	return ok;
}

bool win_run_command(const wchar_t *const *argv, char **out_buf)
{
	return spawn_and_read(argv, NULL, NULL, out_buf);
}

bool win_run_streamed(const wchar_t *const *argv, win_line_fn on_line,
		      void *data, char **tail)
{
	char *all = NULL;
	bool ok = spawn_and_read(argv, on_line, data, &all);

	if (tail)
		*tail = win_tail_utf8(all ? all : "", 400);
	free(all);
	return ok;
}

/* ---------- 多格式音频、Cookies 与临时缓存管理 ---------- */

bool win_is_supported_audio(const wchar_t *name)
{
	static const wchar_t *const exts[] = {
		L".flac", L".mp3", L".m4a", L".ogg",
		L".opus", L".wav", L".aac", NULL,
	};
	const wchar_t *dot;
	int i;

	if (!name || !*name)
		return false;
	dot = wcsrchr(name, L'.');
	if (!dot || dot == name)
		return false;
	for (i = 0; exts[i]; ++i) {
		if (_wcsicmp(dot, exts[i]) == 0)
			return true;
	}
	return false;
}

void win_unique_audio_path(const wchar_t *dir, const wchar_t *base,
			   const wchar_t *ext, wchar_t *out, size_t cap)
{
	const wchar_t *safe_ext = (ext && *ext) ? ext : L"flac";
	const wchar_t *safe_base = (base && *base) ? base : L"未命名音频";
	int n = 2;

	if (!dir || !out || cap == 0)
		return;
	_snwprintf(out, cap, L"%ls\\%ls.%ls", dir, safe_base, safe_ext);
	out[cap - 1] = L'\0';
	while (win_file_exists(out) && n < 10000) {
		_snwprintf(out, cap, L"%ls\\%ls (%d).%ls",
			   dir, safe_base, n++, safe_ext);
		out[cap - 1] = L'\0';
	}
}

bool win_import_cookies(const wchar_t *src_path)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t dst[WIN_PATH_CAP];
	WIN32_FILE_ATTRIBUTE_DATA fad;

	if (!src_path || !win_is_regular_file(src_path))
		return false;
	/* 复制前先校验源文件非空，防止用 0 字节文件覆盖已有有效 Cookies */
	if (!GetFileAttributesExW(src_path, GetFileExInfoStandard, &fad))
		return false;
	if (fad.nFileSizeHigh == 0 && fad.nFileSizeLow == 0)
		return false;
	if (!win_config_dir(dir, WIN_PATH_CAP))
		return false;
	_snwprintf(dst, WIN_PATH_CAP, L"%ls\\cookies.txt", dir);
	dst[WIN_PATH_CAP - 1] = L'\0';
	if (_wcsicmp(src_path, dst) == 0)
		return true;
	return CopyFileW(src_path, dst, FALSE) != FALSE;
}

void win_clear_cookies(void)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t dst[WIN_PATH_CAP];

	if (!win_config_dir(dir, WIN_PATH_CAP))
		return;
	_snwprintf(dst, WIN_PATH_CAP, L"%ls\\cookies.txt", dir);
	dst[WIN_PATH_CAP - 1] = L'\0';
	DeleteFileW(dst);
}

static uint64_t delete_dir_contents(const wchar_t *dir, bool remove_self)
{
	wchar_t pat[WIN_PATH_CAP];
	wchar_t child[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;
	uint64_t freed = 0;

	_snwprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
	pat[WIN_PATH_CAP - 1] = L'\0';
	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if (wcscmp(fd.cFileName, L".") == 0 ||
			    wcscmp(fd.cFileName, L"..") == 0)
				continue;
			_snwprintf(child, WIN_PATH_CAP, L"%ls\\%ls",
				   dir, fd.cFileName);
			child[WIN_PATH_CAP - 1] = L'\0';
			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
				/* 绝不跟踪符号链接/目录联接点，防止误删外部目录 */
				if (fd.dwFileAttributes &
				    FILE_ATTRIBUTE_REPARSE_POINT)
					RemoveDirectoryW(child);
				else
					freed += delete_dir_contents(child,
								     true);
			} else {
				uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32)
					      | (uint64_t)fd.nFileSizeLow;

				if (DeleteFileW(child))
					freed += sz;
			}
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	if (remove_self)
		RemoveDirectoryW(dir);
	return freed;
}

uint64_t win_clear_temp_cache(void)
{
	wchar_t root[WIN_PATH_CAP];
	wchar_t app_tmp[WIN_PATH_CAP];

	if (!get_tmp_root(root, WIN_PATH_CAP))
		return 0;
	_snwprintf(app_tmp, WIN_PATH_CAP, L"%ls\\%ls", root, WIN_APP_NAME);
	app_tmp[WIN_PATH_CAP - 1] = L'\0';
	if (!win_file_exists(app_tmp))
		return 0;
	return delete_dir_contents(app_tmp, false);
}
