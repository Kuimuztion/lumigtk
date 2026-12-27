/* SPDX-License-Identifier: GPL-3.0-only */
#include <shlobj.h>
#include <knownfolders.h>
#include <winioctl.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_common.h"

static SRWLOCK proc_lock = SRWLOCK_INIT;
static HANDLE active_proc;
static HANDLE active_job;
static volatile LONG cancel_flag;

void win_run_cancel_reset(void)
{
	InterlockedExchange(&cancel_flag, 0);
}

bool win_run_is_cancelled(void)
{
	return InterlockedCompareExchange(&cancel_flag, 0, 0) != 0;
}

void win_run_cancel(void)
{
	AcquireSRWLockExclusive(&proc_lock);
	InterlockedExchange(&cancel_flag, 1);
	if (active_job)
		TerminateJobObject(active_job, 1);
	else if (active_proc)
		TerminateProcess(active_proc, 1);
	ReleaseSRWLockExclusive(&proc_lock);
}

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
		n = win_swprintf(out, cap, L"%ls", known);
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
		n = win_swprintf(out, cap, L"%ls\\%ls\\%ls",
			       root, WIN_APP_NAME, sub);
	else
		n = win_swprintf(out, cap, L"%ls\\%ls", root, WIN_APP_NAME);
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
	n = win_swprintf(out, cap, L"%ls\\cookies.txt", dir);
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
		win_swprintf(dst, cap, L"_%ls", tmp + start);
	else
		win_swprintf(dst, cap, L"%ls", tmp + start);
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
		win_swprintf(msg, cap, L"%ls: %ls", prefix, detail);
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

/* 读取注册表中的 PATH 字符串并展开环境变量占位符（如 %LOCALAPPDATA%） */
static wchar_t *read_reg_path_value(HKEY root, const wchar_t *subkey)
{
	HKEY hkey = NULL;
	DWORD type = 0;
	DWORD bytes = 0;
	wchar_t *raw = NULL;
	wchar_t *exp = NULL;
	DWORD need;

	if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hkey) != ERROR_SUCCESS)
		return NULL;
	if (RegQueryValueExW(hkey, L"Path", NULL, &type, NULL, &bytes) !=
	    ERROR_SUCCESS || bytes == 0 ||
	    (type != REG_SZ && type != REG_EXPAND_SZ)) {
		RegCloseKey(hkey);
		return NULL;
	}
	raw = calloc(bytes / sizeof(wchar_t) + 2, sizeof(wchar_t));
	if (!raw) {
		RegCloseKey(hkey);
		return NULL;
	}
	if (RegQueryValueExW(hkey, L"Path", NULL, &type, (LPBYTE)raw, &bytes) !=
	    ERROR_SUCCESS) {
		free(raw);
		RegCloseKey(hkey);
		return NULL;
	}
	RegCloseKey(hkey);
	if (type == REG_EXPAND_SZ) {
		need = ExpandEnvironmentStringsW(raw, NULL, 0);
		if (need > 0) {
			exp = calloc((size_t)need + 1, sizeof(wchar_t));
			if (exp &&
			    ExpandEnvironmentStringsW(raw, exp, need) > 0) {
				free(raw);
				return exp;
			}
			free(exp);
		}
	}
	return raw;
}

static bool wbuf_append_str(struct wbuf *b, const wchar_t *s)
{
	size_t i;

	if (!s)
		return true;
	for (i = 0; s[i]; ++i) {
		if (!wbuf_push(b, s[i]))
			return false;
	}
	return true;
}

static void wbuf_append_path_seg(struct wbuf *b, const wchar_t *seg)
{
	if (!seg || !*seg)
		return;
	if (b->len > 0 && b->data[b->len - 1] != L';')
		wbuf_push(b, L';');
	wbuf_append_str(b, seg);
}

static void deref_symlink_path(wchar_t *path, size_t cap);

/*
 * 组装实时 PATH：安装目录 + WinGet\Links 真实目录 + 当前进程 PATH +
 * 注册表最新 HKCU/HKLM Path。彻底避免 Explorer/安装器陈旧环境与 448 符号链接限制。
 */
static wchar_t *build_fresh_path(void)
{
	struct wbuf b = { 0 };
	wchar_t mod[WIN_PATH_CAP];
	wchar_t local_app[WIN_PATH_CAP];
	wchar_t winget_links[WIN_PATH_CAP];
	wchar_t *slash;
	wchar_t *proc_path = NULL;
	wchar_t *hkcu_path;
	wchar_t *hklm_path;
	DWORD n;

	if (GetModuleFileNameW(NULL, mod, WIN_PATH_CAP) > 0) {
		slash = wcsrchr(mod, L'\\');
		if (slash) {
			*slash = L'\0';
			wbuf_append_path_seg(&b, mod);
		}
	}
	if (get_local_appdata(local_app, WIN_PATH_CAP)) {
		static const wchar_t *const wg_tools[] = {
			L"yt-dlp.exe", L"ffmpeg.exe", L"ffprobe.exe",
			L"deno.exe", NULL,
		};
		int ti;

		win_swprintf(winget_links, WIN_PATH_CAP,
			   L"%ls\\Microsoft\\WinGet\\Links", local_app);
		winget_links[WIN_PATH_CAP - 1] = L'\0';
		/* 将 WinGet 符号链接的真实目标目录前置入 PATH，彻底避免 448 错误 */
		for (ti = 0; wg_tools[ti]; ++ti) {
			wchar_t lp[WIN_PATH_CAP];

			win_swprintf(lp, WIN_PATH_CAP, L"%ls\\%ls",
				   winget_links, wg_tools[ti]);
			lp[WIN_PATH_CAP - 1] = L'\0';
			deref_symlink_path(lp, WIN_PATH_CAP);
			if (win_is_regular_file(lp)) {
				wchar_t *sp = wcsrchr(lp, L'\\');

				if (sp) {
					*sp = L'\0';
					wbuf_append_path_seg(&b, lp);
				}
			}
		}
		wbuf_append_path_seg(&b, winget_links);
	}
	n = GetEnvironmentVariableW(L"PATH", NULL, 0);
	if (n > 0) {
		proc_path = calloc((size_t)n + 1, sizeof(wchar_t));
		if (proc_path &&
		    GetEnvironmentVariableW(L"PATH", proc_path, n) > 0)
			wbuf_append_path_seg(&b, proc_path);
		free(proc_path);
	}
	hkcu_path = read_reg_path_value(HKEY_CURRENT_USER, L"Environment");
	if (hkcu_path) {
		wbuf_append_path_seg(&b, hkcu_path);
		free(hkcu_path);
	}
	hklm_path = read_reg_path_value(
		HKEY_LOCAL_MACHINE,
		L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment");
	if (hklm_path) {
		wbuf_append_path_seg(&b, hklm_path);
		free(hklm_path);
	}
	return b.data;
}

/* 去掉 \\?\ 或 \??\ 设备前缀，还原为标准 Win32 路径 */
static void strip_nt_prefix(wchar_t *path)
{
	if (_wcsnicmp(path, L"\\\\?\\UNC\\", 8) == 0) {
		size_t len = wcslen(path + 8);

		wmemmove(path + 2, path + 8, len + 1);
		path[0] = L'\\';
		path[1] = L'\\';
	} else if (_wcsnicmp(path, L"\\\\?\\", 4) == 0 ||
		   _wcsnicmp(path, L"\\??\\", 4) == 0) {
		size_t len = wcslen(path + 4);

		wmemmove(path, path + 4, len + 1);
	}
}

/*
 * 安全解引用 WinGet\Links 等符号链接为真实物理路径，避免高权限或受限
 * 安全上下文下 CreateProcessW 穿越用户符号链接触发 ERROR_UNTRUSTED_MOUNT_POINT(448)。
 */
static void deref_symlink_path(wchar_t *path, size_t cap)
{
	DWORD attr = GetFileAttributesW(path);
	HANDLE hf;

	if (attr == INVALID_FILE_ATTRIBUTES ||
	    (attr & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
		return;

	/* 优先直接读取重解析点元数据（不穿越挂载点，绝不触发 448） */
	hf = CreateFileW(path, 0,
			 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			 NULL, OPEN_EXISTING,
			 FILE_FLAG_OPEN_REPARSE_POINT |
				 FILE_FLAG_BACKUP_SEMANTICS,
			 NULL);
	if (hf != INVALID_HANDLE_VALUE) {
		unsigned char *buf = malloc(16384);
		DWORD ret = 0;

		if (buf && DeviceIoControl(hf, FSCTL_GET_REPARSE_POINT, NULL, 0,
					   buf, 16384, &ret, NULL) &&
		    ret >= 20) {
			DWORD tag;
			USHORT sub_off, sub_len, prt_off, prt_len;
			size_t hdr_base;
			const wchar_t *src = NULL;
			size_t wlen = 0;

			memcpy(&tag, buf, sizeof(tag));
			if (tag == IO_REPARSE_TAG_SYMLINK && ret >= 20) {
				memcpy(&sub_off, buf + 8, 2);
				memcpy(&sub_len, buf + 10, 2);
				memcpy(&prt_off, buf + 12, 2);
				memcpy(&prt_len, buf + 14, 2);
				hdr_base = 20;
				if (prt_len > 0 &&
				    hdr_base + prt_off + prt_len <= ret) {
					src = (const wchar_t *)(buf + hdr_base +
								prt_off);
					wlen = prt_len / sizeof(wchar_t);
				} else if (sub_len > 0 &&
					   hdr_base + sub_off + sub_len <=
						   ret) {
					src = (const wchar_t *)(buf + hdr_base +
								sub_off);
					wlen = sub_len / sizeof(wchar_t);
				}
			} else if (tag == IO_REPARSE_TAG_MOUNT_POINT &&
				   ret >= 16) {
				memcpy(&sub_off, buf + 8, 2);
				memcpy(&sub_len, buf + 10, 2);
				hdr_base = 16;
				if (sub_len > 0 &&
				    hdr_base + sub_off + sub_len <= ret) {
					src = (const wchar_t *)(buf + hdr_base +
								sub_off);
					wlen = sub_len / sizeof(wchar_t);
				}
			}
			if (src && wlen > 0 && wlen < cap &&
			    wlen < WIN_PATH_CAP) {
				wchar_t target[WIN_PATH_CAP];

				wmemcpy(target, src, wlen);
				target[wlen] = L'\0';
				strip_nt_prefix(target);
				if (target[0] && target[1] == L':' &&
				    win_is_regular_file(target)) {
					win_swprintf(path, cap, L"%ls", target);
					path[cap - 1] = L'\0';
					free(buf);
					CloseHandle(hf);
					return;
				}
			}
		}
		free(buf);
		CloseHandle(hf);
	}

	/* 备选：正常打开句柄解析最终规范路径 */
	hf = CreateFileW(path, 0,
			 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			 NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hf != INVALID_HANDLE_VALUE) {
		wchar_t final_path[WIN_PATH_CAP];
		DWORD n = GetFinalPathNameByHandleW(
			hf, final_path, WIN_PATH_CAP, FILE_NAME_NORMALIZED);

		CloseHandle(hf);
		if (n > 0 && n < WIN_PATH_CAP) {
			strip_nt_prefix(final_path);
			win_swprintf(path, cap, L"%ls", final_path);
			path[cap - 1] = L'\0';
		}
	}
}

static bool resolve_executable(const wchar_t *cmd, const wchar_t *fresh_path,
			       wchar_t *out, size_t cap)
{
	DWORD n;

	if (!cmd || !*cmd || !out || cap == 0)
		return false;
	out[0] = L'\0';
	if (wcschr(cmd, L'\\') || wcschr(cmd, L'/')) {
		if (win_is_regular_file(cmd)) {
			win_swprintf(out, cap, L"%ls", cmd);
			deref_symlink_path(out, cap);
			return true;
		}
		return false;
	}
	/* 系统内置 curl 直取 System32，避免便携目录/CWD 劫持 */
	if (_wcsicmp(cmd, L"curl") == 0 || _wcsicmp(cmd, L"curl.exe") == 0) {
		wchar_t sysdir[WIN_PATH_CAP];
		UINT slen = GetSystemDirectoryW(sysdir, WIN_PATH_CAP);

		if (slen > 0 && slen < WIN_PATH_CAP) {
			win_swprintf(out, cap, L"%ls\\curl.exe", sysdir);
			if (win_is_regular_file(out))
				return true;
			out[0] = L'\0';
		}
	}
	if (fresh_path && *fresh_path) {
		n = SearchPathW(fresh_path, cmd, L".exe", (DWORD)cap,
				out, NULL);
		if (n > 0 && n < cap) {
			deref_symlink_path(out, cap);
			return true;
		}
	}
	n = SearchPathW(NULL, cmd, L".exe", (DWORD)cap, out, NULL);
	if (n > 0 && n < cap) {
		deref_symlink_path(out, cap);
		return true;
	}
	return false;
}

/* 复制当前进程环境块，替换最新 PATH 并注入 PYTHONUTF8=1 / PYTHONIOENCODING=utf-8 */
static wchar_t *build_utf8_env(const wchar_t *fresh_path)
{
	LPWCH cur = GetEnvironmentStringsW();
	const wchar_t *p;
	struct wbuf b = { 0 };
	bool ok = true;

	if (!cur)
		return NULL;
	p = cur;
	while (*p && ok) {
		size_t n = wcslen(p);
		bool skip = _wcsnicmp(p, L"PATH=", 5) == 0 ||
			    _wcsnicmp(p, L"PYTHONUTF8=", 11) == 0 ||
			    _wcsnicmp(p, L"PYTHONIOENCODING=", 17) == 0;

		if (!skip) {
			ok = wbuf_append_str(&b, p) && wbuf_push(&b, L'\0');
		}
		p += n + 1;
	}
	FreeEnvironmentStringsW(cur);

	if (ok && fresh_path && *fresh_path) {
		ok = wbuf_append_str(&b, L"PATH=") &&
		     wbuf_append_str(&b, fresh_path) &&
		     wbuf_push(&b, L'\0');
	}
	if (ok) {
		ok = wbuf_append_str(&b, L"PYTHONUTF8=1") &&
		     wbuf_push(&b, L'\0') &&
		     wbuf_append_str(&b, L"PYTHONIOENCODING=utf-8") &&
		     wbuf_push(&b, L'\0') &&
		     wbuf_push(&b, L'\0');
	}
	if (!ok) {
		free(b.data);
		return NULL;
	}
	return b.data;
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
		} else if (line->len < 16384) {
			/* 限制单行缓冲上限 16 KB，防止无换行异常输出触发 OOM */
			cbuf_append(line, &c, 1);
		}
	}
}

static bool spawn_and_read(const wchar_t *const *argv, win_line_fn on_line,
			   void *data, char **all_out, bool cancelable)
{
	SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
	HANDLE rpipe = NULL;
	HANDLE wpipe = NULL;
	HANDLE job = NULL;
	STARTUPINFOEXW siex = { 0 };
	LPPROC_THREAD_ATTRIBUTE_LIST attr_list = NULL;
	SIZE_T attr_sz = 0;
	HANDLE inherit_list[1];
	DWORD create_flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
	PROCESS_INFORMATION pi = { 0 };
	wchar_t *cmdline = NULL;
	wchar_t *fresh_path = NULL;
	wchar_t *env = NULL;
	wchar_t resolved_exe[WIN_PATH_CAP] = { 0 };
	const wchar_t *app_name = NULL;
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
	fresh_path = build_fresh_path();
	env = build_utf8_env(fresh_path);
	if (!cmdline) {
		/* 命令行构造失败：释放管道与环境块 */
		goto out_pipes;
	}
	if (argv[0] &&
	    resolve_executable(argv[0], fresh_path, resolved_exe, WIN_PATH_CAP))
		app_name = resolved_exe;

	siex.StartupInfo.cb = sizeof(siex.StartupInfo);
	siex.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
	siex.StartupInfo.wShowWindow = SW_HIDE;
	siex.StartupInfo.hStdOutput = wpipe;
	siex.StartupInfo.hStdError = wpipe;
	siex.StartupInfo.hStdInput = NULL;

	/* 仅显式继承当前子进程的 wpipe，消除多线程并发 CreateProcessW 管道句柄泄漏死锁 */
	InitializeProcThreadAttributeList(NULL, 1, 0, &attr_sz);
	if (attr_sz > 0) {
		attr_list = malloc(attr_sz);
		if (attr_list &&
		    InitializeProcThreadAttributeList(attr_list, 1, 0,
						      &attr_sz)) {
			inherit_list[0] = wpipe;
			if (UpdateProcThreadAttribute(
				    attr_list, 0,
				    PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
				    inherit_list, sizeof(inherit_list),
				    NULL, NULL)) {
				siex.StartupInfo.cb = sizeof(siex);
				siex.lpAttributeList = attr_list;
				create_flags |= EXTENDED_STARTUPINFO_PRESENT;
			} else {
				DeleteProcThreadAttributeList(attr_list);
				free(attr_list);
				attr_list = NULL;
			}
		} else {
			free(attr_list);
			attr_list = NULL;
		}
	}

	if (!CreateProcessW(app_name, cmdline, NULL, NULL, TRUE,
			    create_flags, env, NULL, &siex.StartupInfo, &pi)) {
		DWORD gle = GetLastError();
		char *tool_u8 = argv[0] ? win_wide_to_utf8(argv[0]) : NULL;
		char err[256];

		snprintf(err, sizeof(err),
			 "无法启动 %s（错误 %lu），请确认已安装 yt-dlp 与 ffmpeg（或运行安装目录中的 install_deps.ps1）",
			 tool_u8 ? tool_u8 : "外部程序", (unsigned long)gle);
		free(tool_u8);
		cbuf_append(&all, err, strlen(err));
		/* 启动失败：关闭管道并释放缓冲 */
		goto out_pipes;
	}

	/* 父进程关闭写端，以便子进程退出后 ReadFile 及时返回 EOF */
	CloseHandle(wpipe);
	wpipe = NULL;
	if (cancelable) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = { 0 };
		bool cancelled;

		/* 独立 Job：杀进程时连同它派生的转码等子进程一起收掉 */
		job = CreateJobObjectW(NULL, NULL);
		if (job) {
			jeli.BasicLimitInformation.LimitFlags =
				JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			if (!SetInformationJobObject(job,
					JobObjectExtendedLimitInformation,
					&jeli, sizeof(jeli)) ||
			    !AssignProcessToJobObject(job, pi.hProcess)) {
				CloseHandle(job);
				job = NULL;
			}
		}
		AcquireSRWLockExclusive(&proc_lock);
		active_proc = pi.hProcess;
		active_job = job;
		cancelled = InterlockedCompareExchange(&cancel_flag, 0, 0) != 0;
		ReleaseSRWLockExclusive(&proc_lock);
		/* 登记前已收到取消：立刻杀掉，消除预取消漏杀窗口 */
		if (cancelled) {
			if (job)
				TerminateJobObject(job, 1);
			else
				TerminateProcess(pi.hProcess, 1);
		}
	}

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
		if (cancelable && win_run_is_cancelled()) {
			if (job)
				TerminateJobObject(job, 1);
			else
				TerminateProcess(pi.hProcess, 1);
		}
	}
	if (on_line && line.len > 0)
		on_line(line.data, data);

	WaitForSingleObject(pi.hProcess, INFINITE);
	if (GetExitCodeProcess(pi.hProcess, &code) && code == 0)
		ok = true;

	if (cancelable) {
		AcquireSRWLockExclusive(&proc_lock);
		if (active_proc == pi.hProcess)
			active_proc = NULL;
		if (active_job == job)
			active_job = NULL;
		ReleaseSRWLockExclusive(&proc_lock);
	}
	if (job) {
		/* 进程已退出；关闭 Job 同时确保孙进程不会残留 */
		CloseHandle(job);
		job = NULL;
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
out_pipes:
	/* 统一释放管道句柄、属性列表与临时内存 */
	if (attr_list) {
		DeleteProcThreadAttributeList(attr_list);
		free(attr_list);
	}
	if (wpipe)
		CloseHandle(wpipe);
	CloseHandle(rpipe);
	free(cmdline);
	free(fresh_path);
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
	return spawn_and_read(argv, NULL, NULL, out_buf, false);
}

bool win_run_command_cancelable(const wchar_t *const *argv, char **out_buf)
{
	return spawn_and_read(argv, NULL, NULL, out_buf, true);
}

bool win_run_streamed(const wchar_t *const *argv, win_line_fn on_line,
		      void *data, char **tail)
{
	char *all = NULL;
	bool ok = spawn_and_read(argv, on_line, data, &all, true);

	if (tail)
		*tail = win_tail_utf8(all ? all : "", 400);
	free(all);
	return ok;
}

/* ---------- 多格式音频、Cookies 与临时缓存管理 ---------- */

bool win_is_safe_basename(const wchar_t *name)
{
	const wchar_t *p;

	if (!name || !*name)
		return false;
	if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0)
		return false;
	for (p = name; *p; ++p) {
		if (*p < 0x20 || *p == L'/' || *p == L'\\' || *p == L':')
			return false;
	}
	return true;
}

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
	win_swprintf(out, cap, L"%ls\\%ls.%ls", dir, safe_base, safe_ext);
	out[cap - 1] = L'\0';
	while (win_file_exists(out) && n < 10000) {
		win_swprintf(out, cap, L"%ls\\%ls (%d).%ls",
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
	win_swprintf(dst, WIN_PATH_CAP, L"%ls\\cookies.txt", dir);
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
	win_swprintf(dst, WIN_PATH_CAP, L"%ls\\cookies.txt", dir);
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

	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
	pat[WIN_PATH_CAP - 1] = L'\0';
	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if (wcscmp(fd.cFileName, L".") == 0 ||
			    wcscmp(fd.cFileName, L"..") == 0)
				continue;
			win_swprintf(child, WIN_PATH_CAP, L"%ls\\%ls",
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

static uint64_t measure_dir_bytes(const wchar_t *dir)
{
	wchar_t pat[WIN_PATH_CAP];
	wchar_t child[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;
	uint64_t total = 0;

	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
	pat[WIN_PATH_CAP - 1] = L'\0';
	h = FindFirstFileW(pat, &fd);
	if (h == INVALID_HANDLE_VALUE)
		return 0;
	do {
		if (wcscmp(fd.cFileName, L".") == 0 ||
		    wcscmp(fd.cFileName, L"..") == 0)
			continue;
		win_swprintf(child, WIN_PATH_CAP, L"%ls\\%ls",
			   dir, fd.cFileName);
		child[WIN_PATH_CAP - 1] = L'\0';
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			/* 绝不跟踪符号链接/目录联接点 */
			if (!(fd.dwFileAttributes &
			      FILE_ATTRIBUTE_REPARSE_POINT))
				total += measure_dir_bytes(child);
		} else {
			total += ((uint64_t)fd.nFileSizeHigh << 32) |
				 (uint64_t)fd.nFileSizeLow;
		}
	} while (FindNextFileW(h, &fd));
	FindClose(h);
	return total;
}

static bool is_leftover_tmp_name(const wchar_t *name)
{
	size_t len;

	if (!name || !*name)
		return false;
	len = wcslen(name);
	if (len >= 4 && _wcsicmp(name + len - 4, L".tmp") == 0)
		return true;
	return wcsstr(name, L".tmp-") != NULL;
}

static uint64_t scan_dir_tmp_files(const wchar_t *dir, bool remove_files)
{
	wchar_t pat[WIN_PATH_CAP];
	wchar_t child[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;
	uint64_t bytes = 0;

	if (!dir || !*dir)
		return 0;
	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
	pat[WIN_PATH_CAP - 1] = L'\0';
	h = FindFirstFileW(pat, &fd);
	if (h == INVALID_HANDLE_VALUE)
		return 0;
	do {
		uint64_t sz;

		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		if (!is_leftover_tmp_name(fd.cFileName))
			continue;
		sz = ((uint64_t)fd.nFileSizeHigh << 32) |
		     (uint64_t)fd.nFileSizeLow;
		if (!remove_files) {
			bytes += sz;
			continue;
		}
		win_swprintf(child, WIN_PATH_CAP, L"%ls\\%ls", dir, fd.cFileName);
		child[WIN_PATH_CAP - 1] = L'\0';
		if (DeleteFileW(child))
			bytes += sz;
	} while (FindNextFileW(h, &fd));
	FindClose(h);
	return bytes;
}

uint64_t win_temp_cache_bytes(void)
{
	wchar_t root[WIN_PATH_CAP];
	wchar_t app_tmp[WIN_PATH_CAP];
	wchar_t cfg[WIN_PATH_CAP];
	wchar_t aud[WIN_PATH_CAP];
	wchar_t lyr[WIN_PATH_CAP];
	uint64_t total = 0;

	if (get_tmp_root(root, WIN_PATH_CAP)) {
		win_swprintf(app_tmp, WIN_PATH_CAP, L"%ls\\%ls",
			   root, WIN_APP_NAME);
		app_tmp[WIN_PATH_CAP - 1] = L'\0';
		if (win_file_exists(app_tmp))
			total += measure_dir_bytes(app_tmp);
	}
	if (win_config_dir(cfg, WIN_PATH_CAP)) {
		total += scan_dir_tmp_files(cfg, false);
		win_swprintf(lyr, WIN_PATH_CAP, L"%ls\\lyrics", cfg);
		lyr[WIN_PATH_CAP - 1] = L'\0';
		if (win_file_exists(lyr))
			total += scan_dir_tmp_files(lyr, false);
	}
	if (win_audio_dir(aud, WIN_PATH_CAP))
		total += scan_dir_tmp_files(aud, false);
	return total;
}

uint64_t win_clear_temp_cache(void)
{
	wchar_t root[WIN_PATH_CAP];
	wchar_t app_tmp[WIN_PATH_CAP];
	wchar_t cfg[WIN_PATH_CAP];
	wchar_t aud[WIN_PATH_CAP];
	wchar_t lyr[WIN_PATH_CAP];
	uint64_t freed = 0;

	if (get_tmp_root(root, WIN_PATH_CAP)) {
		win_swprintf(app_tmp, WIN_PATH_CAP, L"%ls\\%ls",
			   root, WIN_APP_NAME);
		app_tmp[WIN_PATH_CAP - 1] = L'\0';
		if (win_file_exists(app_tmp))
			freed += delete_dir_contents(app_tmp, false);
	}
	if (win_config_dir(cfg, WIN_PATH_CAP)) {
		freed += scan_dir_tmp_files(cfg, true);
		win_swprintf(lyr, WIN_PATH_CAP, L"%ls\\lyrics", cfg);
		lyr[WIN_PATH_CAP - 1] = L'\0';
		if (win_file_exists(lyr))
			freed += scan_dir_tmp_files(lyr, true);
	}
	if (win_audio_dir(aud, WIN_PATH_CAP))
		freed += scan_dir_tmp_files(aud, true);
	return freed;
}

int win_swprintf(wchar_t *dst, size_t cap, const wchar_t *fmt, ...)
{
	va_list ap;
	int r;

	if (!dst || cap == 0)
		return -1;
	va_start(ap, fmt);
	r = _vsnwprintf(dst, cap, fmt, ap);
	va_end(ap);
	dst[cap - 1] = L'\0';
	return r;
}

bool win_atomic_fclose_replace(FILE *fp, const wchar_t *tmp_path,
			       const wchar_t *dst_path)
{
	bool io_ok;

	if (!fp)
		return false;
	io_ok = !ferror(fp) && fflush(fp) == 0;
	if (fclose(fp) != 0)
		io_ok = false;
	if (!io_ok || !tmp_path || !dst_path) {
		if (tmp_path)
			DeleteFileW(tmp_path);
		return false;
	}
	if (!MoveFileExW(tmp_path, dst_path, MOVEFILE_REPLACE_EXISTING)) {
		DeleteFileW(tmp_path);
		return false;
	}
	return true;
}

static size_t trim_host_trailing_dots_w(const wchar_t *host, size_t len)
{
	while (len > 0 && host[len - 1] == L'.')
		--len;
	return len;
}

bool win_host_matches_domain(const wchar_t *host, size_t len,
			     const wchar_t *domain)
{
	size_t dlen;

	if (!host || !domain || !*domain)
		return false;
	len = trim_host_trailing_dots_w(host, len);
	dlen = wcslen(domain);
	if (len < dlen || _wcsnicmp(host + len - dlen, domain, dlen) != 0)
		return false;
	return len == dlen || host[len - dlen - 1] == L'.';
}

static bool is_public_hostname_w(const wchar_t *host, size_t len)
{
	size_t i;
	bool has_alpha = false;
	bool has_dot = false;

	if (!host)
		return false;
	len = trim_host_trailing_dots_w(host, len);
	if (len == 0)
		return false;
	if ((len == 9 && _wcsnicmp(host, L"localhost", 9) == 0) ||
	    win_host_matches_domain(host, len, L"local") ||
	    win_host_matches_domain(host, len, L"internal") ||
	    win_host_matches_domain(host, len, L"localhost") ||
	    win_host_matches_domain(host, len, L"arpa"))
		return false;
	for (i = 0; i < len; ++i) {
		wchar_t c = host[i];

		if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'))
			has_alpha = true;
		else if (c == L'.')
			has_dot = true;
		else if (!((c >= L'0' && c <= L'9') || c == L'-'))
			return false;
	}
	if (!has_alpha || !has_dot)
		return false;
	/* 拒绝十六进制 IPv4 绕过（如 0x7f.0.0.1），要求 TLD 至少含 2 个字母 */
	{
		size_t dot = len;
		size_t tlen = 0;

		while (dot > 0 && host[dot - 1] != L'.')
			--dot;
		if (dot == 0 || dot >= len)
			return false;
		while (dot + tlen < len) {
			wchar_t c = host[dot + tlen];

			if (!((c >= L'a' && c <= L'z') ||
			      (c >= L'A' && c <= L'Z')))
				return false;
			++tlen;
		}
		if (tlen < 2)
			return false;
	}
	return true;
}

bool win_extract_public_url_host(const wchar_t *url, bool require_https,
				 const wchar_t **out_host, size_t *out_len)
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
	else if (!require_https && _wcsnicmp(url, L"http://", 7) == 0)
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

		if (host_len + 1 >= auth_len)
			return false;
		for (k = host_len + 1; k < auth_len; ++k) {
			if (auth[k] < L'0' || auth[k] > L'9')
				return false;
		}
	}
	host_len = trim_host_trailing_dots_w(auth, host_len);
	if (!is_public_hostname_w(auth, host_len))
		return false;
	if (out_host)
		*out_host = auth;
	if (out_len)
		*out_len = host_len;
	return true;
}

bool win_resolve_public_https_redirects(const wchar_t *url,
					const wchar_t *ua,
					const wchar_t *ref,
					const wchar_t *cookies,
					const wchar_t *cookie_domain,
					int max_hops, bool cancelable,
					wchar_t *out_url, size_t out_cap)
{
	wchar_t cur[2048];
	const wchar_t *host = NULL;
	size_t hlen = 0;
	int hop;

	if (!url || !out_url || out_cap == 0)
		return false;
	if (!win_extract_public_url_host(url, true, &host, &hlen))
		return false;
	if (wcslen(url) >= 2048)
		return false;
	win_swprintf(cur, 2048, L"%ls", url);
	if (max_hops < 0)
		max_hops = 0;

	for (hop = 0; hop < max_hops; ++hop) {
		const wchar_t *argv[28];
		char *out = NULL;
		int n = 0;
		bool send_ck;
		char *nl;
		int code;
		char *loc = NULL;
		wchar_t *wloc = NULL;
		wchar_t next_url[2048];

		if (!win_extract_public_url_host(cur, true, &host, &hlen))
			return false;
		send_ck = cookies && *cookies &&
			  (!cookie_domain || !*cookie_domain ||
			   win_host_matches_domain(host, hlen, cookie_domain));

		argv[n++] = L"curl";
		argv[n++] = L"-sS";
		argv[n++] = L"-I";
		argv[n++] = L"--proto";
		argv[n++] = L"=https";
		argv[n++] = L"--max-redirs";
		argv[n++] = L"0";
		argv[n++] = L"--connect-timeout";
		argv[n++] = L"6";
		argv[n++] = L"--max-time";
		argv[n++] = L"10";
		argv[n++] = L"-o";
		argv[n++] = L"NUL";
		argv[n++] = L"-w";
		argv[n++] = L"%{http_code}\n%{redirect_url}";
		if (ua && *ua) {
			argv[n++] = L"-A";
			argv[n++] = ua;
		}
		if (ref && *ref) {
			argv[n++] = L"-e";
			argv[n++] = ref;
		}
		if (send_ck) {
			argv[n++] = L"-b";
			argv[n++] = cookies;
		}
		argv[n++] = L"--";
		argv[n++] = cur;
		argv[n] = NULL;

		if (!(cancelable ? win_run_command_cancelable(argv, &out)
				 : win_run_command(argv, &out))) {
			free(out);
			break;
		}
		if (!out || !*out) {
			free(out);
			break;
		}
		code = atoi(out);
		nl = strchr(out, '\n');
		if (nl) {
			size_t ll;

			loc = nl + 1;
			while (*loc == ' ' || *loc == '\t')
				++loc;
			ll = strlen(loc);
			while (ll > 0 && (loc[ll - 1] == '\r' ||
					  loc[ll - 1] == '\n' ||
					  loc[ll - 1] == ' '))
				loc[--ll] = '\0';
		}
		if (code < 300 || code >= 400 || !loc || !*loc) {
			free(out);
			break;
		}
		if (_strnicmp(loc, "http://", 7) == 0) {
			char up[2048];

			snprintf(up, sizeof(up), "https://%s", loc + 7);
			wloc = win_utf8_to_wide(up);
		} else if (strncmp(loc, "//", 2) == 0) {
			char up[2048];

			snprintf(up, sizeof(up), "https:%s", loc);
			wloc = win_utf8_to_wide(up);
		} else if (loc[0] == '/') {
			/* 相对根路径重定向：拼接当前 https://authority */
			const wchar_t *auth_end = cur + 8;
			size_t prefix_len;
			wchar_t *wrel = win_utf8_to_wide(loc);

			while (*auth_end && !wcschr(L"/?#", *auth_end))
				++auth_end;
			prefix_len = (size_t)(auth_end - cur);
			if (wrel && prefix_len + wcslen(wrel) < 2048) {
				wmemcpy(next_url, cur, prefix_len);
				next_url[prefix_len] = L'\0';
				win_swprintf(next_url + prefix_len,
					     2048 - prefix_len, L"%ls", wrel);
				wloc = _wcsdup(next_url);
			}
			free(wrel);
		} else {
			wloc = win_utf8_to_wide(loc);
		}
		free(out);
		if (!wloc || wcslen(wloc) >= 2048 ||
		    !win_extract_public_url_host(wloc, true, NULL, NULL)) {
			free(wloc);
			return false;
		}
		win_swprintf(cur, 2048, L"%ls", wloc);
		free(wloc);
	}
	if (wcslen(cur) >= out_cap)
		return false;
	win_swprintf(out_url, out_cap, L"%ls", cur);
	return true;
}

bool win_is_safe_image_file(const wchar_t *path)
{
	unsigned char hdr[16];
	FILE *fp;
	size_t n;

	if (!path || !*path)
		return false;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return false;
	n = fread(hdr, 1, sizeof(hdr), fp);
	fclose(fp);
	if (n < 4)
		return false;
	/* JPEG */
	if (hdr[0] == 0xFF && hdr[1] == 0xD8 && hdr[2] == 0xFF)
		return true;
	/* PNG */
	if (n >= 8 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' &&
	    hdr[3] == 'G' && hdr[4] == 0x0D && hdr[5] == 0x0A &&
	    hdr[6] == 0x1A && hdr[7] == 0x0A)
		return true;
	/* WebP */
	if (n >= 12 && memcmp(hdr, "RIFF", 4) == 0 &&
	    memcmp(hdr + 8, "WEBP", 4) == 0)
		return true;
	/* GIF */
	if (n >= 6 && (memcmp(hdr, "GIF87a", 6) == 0 ||
		       memcmp(hdr, "GIF89a", 6) == 0))
		return true;
	/* BMP */
	if (hdr[0] == 'B' && hdr[1] == 'M')
		return true;
	/* AVIF / HEIF */
	if (n >= 12 && memcmp(hdr + 4, "ftyp", 4) == 0 &&
	    (memcmp(hdr + 8, "avif", 4) == 0 ||
	     memcmp(hdr + 8, "avis", 4) == 0 ||
	     memcmp(hdr + 8, "heic", 4) == 0 ||
	     memcmp(hdr + 8, "mif1", 4) == 0))
		return true;
	return false;
}

bool win_is_valid_media_file(const wchar_t *path)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;
	unsigned char hdr[32];
	uint64_t sz;
	FILE *fp;
	size_t n;
	size_t i = 0;

	if (!path || !*path)
		return false;
	if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad) ||
	    (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
		return false;
	sz = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
	if (sz < 1024ULL)
		return false;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return false;
	n = fread(hdr, 1, sizeof(hdr), fp);
	fclose(fp);
	if (n < 12)
		return false;

	/* 明确拒绝 HTML / XML / JSON 错误正文 */
	if (n >= 3 && hdr[0] == 0xEF && hdr[1] == 0xBB && hdr[2] == 0xBF)
		i = 3;
	while (i < n && (hdr[i] == ' ' || hdr[i] == '\t' ||
			 hdr[i] == '\r' || hdr[i] == '\n'))
		++i;
	if (i < n && (hdr[i] == '<' || hdr[i] == '{' || hdr[i] == '['))
		return false;

	/* ISO BMFF（MP4 / M4A / M4S 分片） */
	if (memcmp(hdr + 4, "ftyp", 4) == 0 ||
	    memcmp(hdr + 4, "styp", 4) == 0 ||
	    memcmp(hdr + 4, "moov", 4) == 0 ||
	    memcmp(hdr + 4, "moof", 4) == 0 ||
	    memcmp(hdr + 4, "mdat", 4) == 0 ||
	    memcmp(hdr + 4, "free", 4) == 0 ||
	    memcmp(hdr + 4, "sidx", 4) == 0)
		return true;
	/* WebM / Matroska */
	if (hdr[0] == 0x1A && hdr[1] == 0x45 && hdr[2] == 0xDF &&
	    hdr[3] == 0xA3)
		return true;
	/* Ogg / FLAC / RIFF / FLV / ID3 / MPEG ADTS-MP3 */
	if (memcmp(hdr, "OggS", 4) == 0 || memcmp(hdr, "fLaC", 4) == 0 ||
	    memcmp(hdr, "RIFF", 4) == 0 || memcmp(hdr, "FLV\x01", 4) == 0 ||
	    memcmp(hdr, "ID3", 3) == 0 ||
	    (hdr[0] == 0xFF && (hdr[1] & 0xE0) == 0xE0))
		return true;
	return false;
}

static bool parse_http_hdr_file(const wchar_t *hdr_path, int *out_code,
				char *out_loc, size_t loc_cap)
{
	FILE *fp;
	char line[2560];
	bool saw_status = false;

	*out_code = 0;
	if (out_loc && loc_cap > 0)
		out_loc[0] = '\0';
	fp = _wfopen(hdr_path, L"rb");
	if (!fp)
		return false;
	while (fgets(line, sizeof(line), fp)) {
		size_t len = strlen(line);

		while (len > 0 && (line[len - 1] == '\r' ||
				   line[len - 1] == '\n'))
			line[--len] = '\0';
		if (_strnicmp(line, "HTTP/", 5) == 0) {
			const char *sp = strchr(line, ' ');

			while (sp && *sp == ' ')
				++sp;
			if (sp && *sp >= '1' && *sp <= '5') {
				*out_code = atoi(sp);
				saw_status = true;
				if (out_loc && loc_cap > 0)
					out_loc[0] = '\0';
			}
		} else if (saw_status && out_loc && loc_cap > 0 &&
			   _strnicmp(line, "Location:", 9) == 0) {
			const char *v = line + 9;

			while (*v == ' ' || *v == '\t')
				++v;
			snprintf(out_loc, loc_cap, "%s", v);
		}
	}
	fclose(fp);
	return saw_status;
}

static bool resolve_redirect_url_w(const wchar_t *cur, const char *loc,
				   wchar_t *out_url, size_t cap)
{
	wchar_t *wloc = NULL;
	wchar_t joined[2048];

	if (!cur || !loc || !*loc || !out_url || cap == 0)
		return false;
	if (_strnicmp(loc, "http://", 7) == 0) {
		char up[2048];

		snprintf(up, sizeof(up), "https://%s", loc + 7);
		wloc = win_utf8_to_wide(up);
	} else if (strncmp(loc, "//", 2) == 0) {
		char up[2048];

		snprintf(up, sizeof(up), "https:%s", loc);
		wloc = win_utf8_to_wide(up);
	} else if (loc[0] == '/') {
		const wchar_t *ae = cur + 8;
		size_t plen;
		wchar_t *wrel = win_utf8_to_wide(loc);

		while (*ae && !wcschr(L"/?#", *ae))
			++ae;
		plen = (size_t)(ae - cur);
		if (wrel && plen + wcslen(wrel) < 2048) {
			wmemcpy(joined, cur, plen);
			joined[plen] = L'\0';
			win_swprintf(joined + plen, 2048 - plen, L"%ls", wrel);
			wloc = _wcsdup(joined);
		}
		free(wrel);
	} else if (_strnicmp(loc, "https://", 8) == 0) {
		wloc = win_utf8_to_wide(loc);
	} else {
		/* 相对当前目录路径重定向 */
		const wchar_t *path_s = wcschr(cur + 8, L'/');
		const wchar_t *last_s = path_s ? wcsrchr(path_s, L'/') : NULL;
		wchar_t *wrel = win_utf8_to_wide(loc);
		size_t plen = last_s ? (size_t)(last_s - cur + 1) : wcslen(cur);

		if (wrel && plen + wcslen(wrel) + 2 < 2048) {
			wmemcpy(joined, cur, plen);
			if (!last_s)
				joined[plen++] = L'/';
			joined[plen] = L'\0';
			win_swprintf(joined + plen, 2048 - plen, L"%ls", wrel);
			wloc = _wcsdup(joined);
		}
		free(wrel);
	}
	if (!wloc || wcslen(wloc) >= cap ||
	    !win_extract_public_url_host(wloc, true, NULL, NULL)) {
		free(wloc);
		return false;
	}
	win_swprintf(out_url, cap, L"%ls", wloc);
	free(wloc);
	return true;
}

static bool make_temp_http_path(const wchar_t *tag, wchar_t *out, size_t cap)
{
	static volatile LONG seq;
	wchar_t wdir[WIN_PATH_CAP];

	if (!win_tmp_work_dir(wdir, WIN_PATH_CAP))
		return false;
	win_swprintf(out, cap, L"%ls\\%ls_%08lx_%ld.tmp", wdir, tag,
		     (unsigned long)GetCurrentProcessId(),
		     (long)InterlockedIncrement(&seq));
	return true;
}

bool win_http_download_file(const wchar_t *url, const wchar_t *dst_path,
			    const struct win_http_opts *opts,
			    win_line_fn on_line, void *cb_data)
{
	wchar_t cur[2048];
	wchar_t hdr_path[WIN_PATH_CAP];
	wchar_t tmo_w[16];
	wchar_t max_w[32];
	int max_hops;
	int tmo;
	int hop;

	if (!url || !dst_path || !*dst_path || !opts || wcslen(url) >= 2048)
		return false;
	if (!win_extract_public_url_host(url, true, NULL, NULL))
		return false;
	if (!make_temp_http_path(L"httphdr", hdr_path, WIN_PATH_CAP))
		return false;
	win_swprintf(cur, 2048, L"%ls", url);
	max_hops = opts->max_hops > 0 ? opts->max_hops : 5;
	if (max_hops > 8)
		max_hops = 8;
	tmo = opts->timeout_sec > 0 ? opts->timeout_sec : 30;
	win_swprintf(tmo_w, 16, L"%d", tmo);
	if (opts->max_bytes > 0)
		win_swprintf(max_w, 32, L"%llu",
			     (unsigned long long)opts->max_bytes);

	for (hop = 0; hop <= max_hops; ++hop) {
		const wchar_t *argv[36];
		const wchar_t *host = NULL;
		size_t hlen = 0;
		char *out = NULL;
		char loc[2048] = { 0 };
		int code = 0;
		int n = 0;
		bool curl_ok;
		bool send_ck;

		if (opts->cancelable && win_run_is_cancelled())
			break;
		if (!win_extract_public_url_host(cur, true, &host, &hlen))
			break;
		send_ck = opts->cookies && *opts->cookies &&
			  (!opts->cookie_domain || !*opts->cookie_domain ||
			   win_host_matches_domain(host, hlen,
						   opts->cookie_domain));
		DeleteFileW(hdr_path);
		DeleteFileW(dst_path);

		argv[n++] = L"curl";
		argv[n++] = opts->show_progress ? L"-#" : L"-sS";
		if (opts->compressed)
			argv[n++] = L"--compressed";
		argv[n++] = L"--proto";
		argv[n++] = L"=https";
		argv[n++] = L"--max-redirs";
		argv[n++] = L"0";
		argv[n++] = L"--connect-timeout";
		argv[n++] = L"10";
		argv[n++] = L"--max-time";
		argv[n++] = tmo_w;
		if (opts->show_progress) {
			argv[n++] = L"--speed-limit";
			argv[n++] = L"1024";
			argv[n++] = L"--speed-time";
			argv[n++] = L"15";
		}
		if (opts->max_bytes > 0) {
			argv[n++] = L"--max-filesize";
			argv[n++] = max_w;
		}
		if (opts->ua && *opts->ua) {
			argv[n++] = L"-A";
			argv[n++] = opts->ua;
		}
		if (opts->referer && *opts->referer) {
			argv[n++] = L"-e";
			argv[n++] = opts->referer;
		}
		if (send_ck) {
			argv[n++] = L"-b";
			argv[n++] = opts->cookies;
		}
		argv[n++] = L"-D";
		argv[n++] = hdr_path;
		argv[n++] = L"-o";
		argv[n++] = dst_path;
		argv[n++] = L"--";
		argv[n++] = cur;
		argv[n] = NULL;

		if (opts->show_progress)
			curl_ok = win_run_streamed(argv, on_line, cb_data, &out);
		else if (opts->cancelable)
			curl_ok = win_run_command_cancelable(argv, &out);
		else
			curl_ok = win_run_command(argv, &out);
		free(out);

		parse_http_hdr_file(hdr_path, &code, loc, sizeof(loc));
		DeleteFileW(hdr_path);

		if (opts->cancelable && win_run_is_cancelled())
			break;
		if ((code == 301 || code == 302 || code == 303 ||
		     code == 307 || code == 308) && loc[0] &&
		    hop < max_hops) {
			wchar_t next_url[2048];

			DeleteFileW(dst_path);
			if (!resolve_redirect_url_w(cur, loc, next_url, 2048))
				return false;
			win_swprintf(cur, 2048, L"%ls", next_url);
			continue;
		}
		if (curl_ok && (code == 200 || code == 206) &&
		    win_is_regular_file(dst_path)) {
			if (opts->max_bytes > 0) {
				WIN32_FILE_ATTRIBUTE_DATA fad;
				uint64_t sz;

				if (!GetFileAttributesExW(
					    dst_path, GetFileExInfoStandard,
					    &fad)) {
					DeleteFileW(dst_path);
					return false;
				}
				sz = ((uint64_t)fad.nFileSizeHigh << 32) |
				     (uint64_t)fad.nFileSizeLow;
				if (sz > (uint64_t)opts->max_bytes) {
					DeleteFileW(dst_path);
					return false;
				}
			}
			return true;
		}
		break;
	}
	DeleteFileW(hdr_path);
	if (!opts->cancelable || !win_run_is_cancelled())
		DeleteFileW(dst_path);
	return false;
}

bool win_http_fetch_text(const wchar_t *url, const struct win_http_opts *opts,
			 char **out_text)
{
	struct win_http_opts eff;
	wchar_t body_path[WIN_PATH_CAP];
	FILE *fp;
	long sz;
	char *buf;
	size_t max_b;

	if (!out_text || !opts)
		return false;
	*out_text = NULL;
	if (!make_temp_http_path(L"httpbody", body_path, WIN_PATH_CAP))
		return false;
	eff = *opts;
	max_b = eff.max_bytes > 0 ? eff.max_bytes : (4U * 1024U * 1024U);
	eff.max_bytes = max_b;
	eff.show_progress = false;
	eff.compressed = true;
	if (!win_http_download_file(url, body_path, &eff, NULL, NULL)) {
		DeleteFileW(body_path);
		return false;
	}
	fp = _wfopen(body_path, L"rb");
	if (!fp) {
		DeleteFileW(body_path);
		return false;
	}
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		DeleteFileW(body_path);
		return false;
	}
	sz = ftell(fp);
	if (sz <= 0 || (size_t)sz > max_b) {
		fclose(fp);
		DeleteFileW(body_path);
		return false;
	}
	rewind(fp);
	buf = malloc((size_t)sz + 1);
	if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
		free(buf);
		fclose(fp);
		DeleteFileW(body_path);
		return false;
	}
	buf[sz] = '\0';
	fclose(fp);
	DeleteFileW(body_path);
	*out_text = buf;
	return true;
}
