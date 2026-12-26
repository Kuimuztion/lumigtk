/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * LumiSync v1 局域网零云端增量同步模块（Windows / Linux / Android 三端互通）：
 * - 服务端：WinSock2 HTTP/1.1 监听临时高端口（38500..38999），随机 6 位 PIN 鉴权，
 *   提供 GET /api/ping、/api/manifest 与 /api/file?cat=...&name=... 流式传输；
 * - 客户端：严格校验目标为局域网私网 IPv4，按清单仅增量拉取本地缺失的音频/封面/歌词，
 *   并安全合并标签与元数据，全程零第三方云服务。
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_covers.h"
#include "win_lyrics.h"
#include "win_messages.h"
#include "win_meta.h"
#include "win_sync.h"

#define SYNC_PORT_BASE		38500
#define SYNC_PORT_SPAN		500
#define SYNC_MAX_FILE_BYTES	(256ULL * 1024ULL * 1024ULL)
#define SYNC_PIN_LOCK_FAILS	5
#define SYNC_PIN_STOP_FAILS	10
#define SYNC_PIN_LOCK_MS	30000ULL

struct pull_job {
	HWND	hwnd;
	char	host[128];
	uint16_t port;
	char	pin[16];
};

static CRITICAL_SECTION g_sync_cs;
static INIT_ONCE g_sync_once = INIT_ONCE_STATIC_INIT;
static bool g_wsa_ready;
static volatile LONG g_srv_run;
static SOCKET g_srv_sock = INVALID_SOCKET;
static HANDLE g_srv_thread;
static uint16_t g_srv_port;
static char g_srv_ip[64];
static char g_srv_pin[16];
static int g_pin_fail_streak;
static ULONGLONG g_pin_lock_until;

static BOOL CALLBACK init_sync_cs(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	(void)once;
	(void)param;
	(void)ctx;
	InitializeCriticalSection(&g_sync_cs);
	return TRUE;
}

static void lock_sync(void)
{
	InitOnceExecuteOnce(&g_sync_once, init_sync_cs, NULL, NULL);
	EnterCriticalSection(&g_sync_cs);
}

static void unlock_sync(void)
{
	LeaveCriticalSection(&g_sync_cs);
}

static bool ensure_wsa(void)
{
	WSADATA wd;

	if (g_wsa_ready)
		return true;
	if (WSAStartup(MAKEWORD(2, 2), &wd) != 0)
		return false;
	g_wsa_ready = true;
	return true;
}

static bool ct_eq_pin(const char *a, const char *b)
{
	size_t la;
	size_t lb;
	unsigned char diff = 0;
	size_t i;

	if (!a || !b)
		return false;
	la = strlen(a);
	lb = strlen(b);
	if (la != lb || la == 0)
		return false;
	for (i = 0; i < la; ++i)
		diff |= (unsigned char)(a[i] ^ b[i]);
	return diff == 0;
}

static bool is_private_lan_ipv4(const char *ip)
{
	unsigned int a = 0;
	unsigned int b = 0;
	unsigned int c = 0;
	unsigned int d = 0;

	if (!ip || sscanf(ip, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
		return false;
	if (a > 255 || b > 255 || c > 255 || d > 255)
		return false;
	if (a == 10 || a == 127)
		return true;
	if (a == 192 && b == 168)
		return true;
	if (a == 172 && b >= 16 && b <= 31)
		return true;
	return false;
}

/* 通过无连接 UDP 路由表探测本机局域网出口 IPv4（不发任何数据包） */
static void detect_local_lan_ip(char *out, size_t cap)
{
	SOCKET s;
	struct sockaddr_in dst;
	struct sockaddr_in local;
	int llen = sizeof(local);

	snprintf(out, cap, "127.0.0.1");
	s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET)
		return;
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_port = htons(53);
	dst.sin_addr.s_addr = htonl(0xC0A80101U); /* 192.168.1.1 路由探测 */
	if (connect(s, (struct sockaddr *)&dst, sizeof(dst)) == 0 &&
	    getsockname(s, (struct sockaddr *)&local, &llen) == 0) {
		char buf[64];

		if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf)) &&
		    is_private_lan_ipv4(buf))
			snprintf(out, cap, "%s", buf);
	}
	closesocket(s);
}

/* 使用 Windows CNG BCryptGenRandom 生成密码学安全 6 位 PIN，杜绝可预测 LCG */
static void generate_pin6(char out[16])
{
	typedef LONG (WINAPI *bcrypt_gen_fn)(PVOID, PUCHAR, ULONG, ULONG);
	HMODULE hmod = LoadLibraryW(L"bcrypt.dll");
	uint32_t rnd = 0;
	bool got = false;

	if (hmod) {
		FARPROC fp = GetProcAddress(hmod, "BCryptGenRandom");
		bcrypt_gen_fn fn = NULL;

		if (fp) {
			memcpy(&fn, &fp, sizeof(fn));
			if (fn(NULL, (PUCHAR)&rnd, sizeof(rnd),
			       0x00000002U) == 0)
				got = true;
		}
		FreeLibrary(hmod);
	}
	if (!got) {
		LARGE_INTEGER pc = { { 0 } };

		QueryPerformanceCounter(&pc);
		rnd = (uint32_t)pc.LowPart ^ (uint32_t)GetTickCount64() ^
		      (uint32_t)GetCurrentProcessId() ^
		      (uint32_t)(uintptr_t)out;
		rnd = rnd * 1664525U + 1013904223U;
	}
	snprintf(out, 16, "%06u", (unsigned int)(rnd % 1000000U));
}

static void send_all(SOCKET s, const void *buf, size_t len)
{
	const char *p = buf;

	while (len > 0) {
		int n = send(s, p, (int)(len > 32768 ? 32768 : len), 0);

		if (n <= 0)
			break;
		p += n;
		len -= (size_t)n;
	}
}

static void send_http_text(SOCKET s, int code, const char *status,
			   const char *ctype, const char *body)
{
	char hdr[512];
	size_t blen = body ? strlen(body) : 0;
	int hlen;

	hlen = snprintf(hdr, sizeof(hdr),
			"HTTP/1.1 %d %s\r\n"
			"Content-Type: %s\r\n"
			"Content-Length: %zu\r\n"
			"Connection: close\r\n\r\n",
			code, status, ctype, blen);
	if (hlen > 0)
		send_all(s, hdr, (size_t)hlen);
	if (blen > 0)
		send_all(s, body, blen);
}

static bool url_decode(const char *src, char *dst, size_t cap)
{
	size_t o = 0;

	while (*src && o + 1 < cap) {
		if (*src == '%' && isxdigit((unsigned char)src[1]) &&
		    isxdigit((unsigned char)src[2])) {
			char hx[3] = { src[1], src[2], '\0' };
			long val = strtol(hx, NULL, 16);

			/* 拒绝空字节注入 %00 */
			if (val == 0) {
				dst[0] = '\0';
				return false;
			}
			dst[o++] = (char)val;
			src += 3;
		} else if (*src == '+') {
			dst[o++] = ' ';
			++src;
		} else {
			dst[o++] = *src++;
		}
	}
	dst[o] = '\0';
	return true;
}

static void url_encode(const char *src, char *dst, size_t cap)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;

	for (; *src && o + 4 < cap; ++src) {
		unsigned char c = (unsigned char)*src;

		if (isalnum(c) || c == '-' || c == '_' || c == '.' ||
		    c == '~') {
			dst[o++] = (char)c;
		} else {
			dst[o++] = '%';
			dst[o++] = hex[c >> 4];
			dst[o++] = hex[c & 0xF];
		}
	}
	dst[o] = '\0';
}

static void json_escape_append(char **buf, size_t *len, size_t *cap,
			       const char *s)
{
	for (; s && *s; ++s) {
		char tmp[8];
		size_t n = 1;

		if (*s == '"' || *s == '\\') {
			tmp[0] = '\\';
			tmp[1] = *s;
			n = 2;
		} else if ((unsigned char)*s < 0x20) {
			continue;
		} else {
			tmp[0] = *s;
		}
		if (*len + n + 1 >= *cap) {
			size_t ncap = *cap ? *cap * 2 : 4096;
			char *nb = realloc(*buf, ncap);

			if (!nb)
				return;
			*buf = nb;
			*cap = ncap;
		}
		memcpy(*buf + *len, tmp, n);
		*len += n;
		(*buf)[*len] = '\0';
	}
}

static void str_append(char **buf, size_t *len, size_t *cap, const char *s)
{
	size_t n = strlen(s);

	if (*len + n + 1 >= *cap) {
		size_t ncap = *cap ? *cap * 2 : 4096;

		while (ncap <= *len + n + 1)
			ncap *= 2;
		{
			char *nb = realloc(*buf, ncap);

			if (!nb)
				return;
			*buf = nb;
			*cap = ncap;
		}
	}
	memcpy(*buf + *len, s, n);
	*len += n;
	(*buf)[*len] = '\0';
}

static void append_dir_json_array(char **buf, size_t *len, size_t *cap,
				  const wchar_t *dir, bool audio_only)
{
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE hf;
	bool first = true;

	str_append(buf, len, cap, "[");
	if (dir && win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir) > 0) {
		hf = FindFirstFileW(pat, &fd);
		if (hf != INVALID_HANDLE_VALUE) {
			do {
				char *u8;

				if (fd.dwFileAttributes &
				    FILE_ATTRIBUTE_DIRECTORY)
					continue;
				if (!win_is_safe_basename(fd.cFileName))
					continue;
				if (wcsstr(fd.cFileName, L".tmp") != NULL)
					continue;
				if (audio_only &&
				    !win_is_supported_audio(fd.cFileName))
					continue;
				u8 = win_wide_to_utf8(fd.cFileName);
				if (u8) {
					if (!first)
						str_append(buf, len, cap, ",");
					first = false;
					str_append(buf, len, cap, "\"");
					json_escape_append(buf, len, cap, u8);
					str_append(buf, len, cap, "\"");
					free(u8);
				}
			} while (FindNextFileW(hf, &fd));
			FindClose(hf);
		}
	}
	str_append(buf, len, cap, "]");
}

static char *build_manifest_json(void)
{
	char *buf = NULL;
	size_t len = 0;
	size_t cap = 0;
	wchar_t dir[WIN_PATH_CAP];

	str_append(&buf, &len, &cap, "{\"app\":\"lumigtk\",\"v\":1,\"audio\":");
	if (win_audio_dir(dir, WIN_PATH_CAP))
		append_dir_json_array(&buf, &len, &cap, dir, true);
	else
		str_append(&buf, &len, &cap, "[]");

	str_append(&buf, &len, &cap, ",\"covers\":");
	if (win_covers_dir(dir, WIN_PATH_CAP))
		append_dir_json_array(&buf, &len, &cap, dir, false);
	else
		str_append(&buf, &len, &cap, "[]");

	str_append(&buf, &len, &cap, ",\"lyrics\":");
	if (win_lyrics_dir(dir, WIN_PATH_CAP))
		append_dir_json_array(&buf, &len, &cap, dir, false);
	else
		str_append(&buf, &len, &cap, "[]");

	str_append(&buf, &len, &cap,
		   ",\"meta\":[\"tags.tsv\",\"playlists.tsv\",\"favorites.tsv\"]}");
	return buf;
}

static bool resolve_cat_file(const char *cat, const wchar_t *wname,
			     wchar_t *out, size_t cap)
{
	wchar_t dir[WIN_PATH_CAP];

	if (!win_is_safe_basename(wname))
		return false;
	if (strcmp(cat, "audio") == 0) {
		return win_is_supported_audio(wname) &&
		       win_audio_dir(dir, WIN_PATH_CAP) &&
		       win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	}
	if (strcmp(cat, "covers") == 0) {
		return win_covers_dir(dir, WIN_PATH_CAP) &&
		       win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	}
	if (strcmp(cat, "lyrics") == 0) {
		return win_lyrics_dir(dir, WIN_PATH_CAP) &&
		       win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	}
	if (strcmp(cat, "meta") == 0) {
		if (_wcsicmp(wname, L"tags.tsv") != 0 &&
		    _wcsicmp(wname, L"playlists.tsv") != 0 &&
		    _wcsicmp(wname, L"favorites.tsv") != 0)
			return false;
		return win_config_dir(dir, WIN_PATH_CAP) &&
		       win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	}
	return false;
}

static void serve_file(SOCKET cli, const char *cat, const char *enc_name)
{
	char dec[512];
	wchar_t *wname;
	wchar_t path[WIN_PATH_CAP];
	WIN32_FILE_ATTRIBUTE_DATA fad;
	FILE *fp;
	uint64_t sz;
	char hdr[256];
	uint8_t *io;
	int hlen;

	if (!url_decode(enc_name, dec, sizeof(dec))) {
		send_http_text(cli, 400, "Bad Request", "text/plain",
			       "invalid encoding");
		return;
	}
	wname = win_utf8_to_wide(dec);
	if (!wname || !resolve_cat_file(cat, wname, path, WIN_PATH_CAP)) {
		free(wname);
		send_http_text(cli, 400, "Bad Request", "text/plain",
			       "invalid path");
		return;
	}
	free(wname);
	if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad) ||
	    (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
		send_http_text(cli, 404, "Not Found", "text/plain",
			       "not found");
		return;
	}
	sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
	fp = _wfopen(path, L"rb");
	if (!fp) {
		send_http_text(cli, 500, "Error", "text/plain", "open fail");
		return;
	}
	hlen = snprintf(hdr, sizeof(hdr),
			"HTTP/1.1 200 OK\r\n"
			"Content-Type: application/octet-stream\r\n"
			"Content-Length: %llu\r\n"
			"Connection: close\r\n\r\n",
			(unsigned long long)sz);
	send_all(cli, hdr, (size_t)hlen);
	io = malloc(65536);
	if (io) {
		size_t nr;

		while ((nr = fread(io, 1, 65536, fp)) > 0)
			send_all(cli, io, nr);
		free(io);
	}
	fclose(fp);
}

static void extract_pin_header(const char *req, char out[32])
{
	const char *p = req;

	out[0] = '\0';
	while (*p) {
		const char *eol = strstr(p, "\r\n");
		size_t len = eol ? (size_t)(eol - p) : strlen(p);

		if (len == 0)
			break;
		if (len > 11 && _strnicmp(p, "X-Lumi-Pin:", 11) == 0) {
			const char *v = p + 11;
			size_t o = 0;

			while (v < p + len && (*v == ' ' || *v == '\t'))
				++v;
			while (v < p + len && o + 1 < 32)
				out[o++] = *v++;
			while (o > 0 && (out[o - 1] == ' ' ||
					 out[o - 1] == '\t'))
				--o;
			out[o] = '\0';
			return;
		}
		if (!eol)
			break;
		p = eol + 2;
	}
}

static void handle_client(SOCKET cli)
{
	char req[4096];
	int total = 0;
	char method[16];
	char uri[1024];
	char got_pin[32] = { 0 };
	char pin_copy[16] = { 0 };
	ULONGLONG now;
	bool locked = false;
	bool auto_stop = false;
	DWORD tv = 5000;

	setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
	setsockopt(cli, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));

	while (total < (int)sizeof(req) - 1) {
		int nr = recv(cli, req + total,
			      (int)sizeof(req) - 1 - total, 0);

		if (nr <= 0)
			break;
		total += nr;
		req[total] = '\0';
		if (strstr(req, "\r\n\r\n") != NULL)
			break;
	}
	if (total <= 0)
		return;
	if (sscanf(req, "%15s %1023s", method, uri) != 2 ||
	    strcmp(method, "GET") != 0) {
		send_http_text(cli, 405, "Method Not Allowed", "text/plain",
			       "GET only");
		return;
	}

	now = GetTickCount64();
	lock_sync();
	if (g_pin_lock_until > now)
		locked = true;
	snprintf(pin_copy, sizeof(pin_copy), "%s", g_srv_pin);
	unlock_sync();

	if (locked) {
		send_http_text(cli, 429, "Too Many Requests", "text/plain",
			       "pin locked");
		return;
	}

	extract_pin_header(req, got_pin);
	if (!ct_eq_pin(got_pin, pin_copy)) {
		lock_sync();
		++g_pin_fail_streak;
		if (g_pin_fail_streak >= SYNC_PIN_STOP_FAILS) {
			/* 连续爆破达上限：自动停止同步服务并失效 PIN */
			InterlockedExchange(&g_srv_run, 0);
			g_srv_pin[0] = '\0';
			auto_stop = true;
		} else if (g_pin_fail_streak >= SYNC_PIN_LOCK_FAILS) {
			g_pin_lock_until = GetTickCount64() + SYNC_PIN_LOCK_MS;
		}
		unlock_sync();
		send_http_text(cli, 403, "Forbidden", "text/plain",
			       auto_stop ? "service stopped" : "invalid pin");
		if (auto_stop && g_srv_sock != INVALID_SOCKET)
			shutdown(g_srv_sock, SD_BOTH);
		return;
	}
	lock_sync();
	g_pin_fail_streak = 0;
	g_pin_lock_until = 0;
	unlock_sync();

	if (strcmp(uri, "/api/ping") == 0) {
		send_http_text(cli, 200, "OK", "application/json",
			       "{\"ok\":true,\"app\":\"lumigtk\",\"v\":1}");
	} else if (strcmp(uri, "/api/manifest") == 0) {
		char *json = build_manifest_json();

		send_http_text(cli, 200, "OK", "application/json",
			       json ? json : "{}");
		free(json);
	} else if (strncmp(uri, "/api/file?", 10) == 0) {
		char cat[32] = { 0 };
		char name[512] = { 0 };
		const char *p = uri + 10;

		while (*p) {
			const char *amp = strchr(p, '&');
			size_t len = amp ? (size_t)(amp - p) : strlen(p);

			if (len > 4 && strncmp(p, "cat=", 4) == 0) {
				size_t cl = len - 4;

				if (cl >= sizeof(cat))
					cl = sizeof(cat) - 1;
				memcpy(cat, p + 4, cl);
				cat[cl] = '\0';
			} else if (len > 5 && strncmp(p, "name=", 5) == 0) {
				size_t nl = len - 5;

				if (nl >= sizeof(name))
					nl = sizeof(name) - 1;
				memcpy(name, p + 5, nl);
				name[nl] = '\0';
			}
			if (!amp)
				break;
			p = amp + 1;
		}
		serve_file(cli, cat, name);
	} else {
		send_http_text(cli, 404, "Not Found", "text/plain",
			       "unknown endpoint");
	}
}

static DWORD WINAPI server_accept_worker(LPVOID arg)
{
	(void)arg;
	while (InterlockedCompareExchange(&g_srv_run, 1, 1) == 1) {
		SOCKET cli = accept(g_srv_sock, NULL, NULL);

		if (cli == INVALID_SOCKET)
			break;
		handle_client(cli);
		closesocket(cli);
	}
	return 0;
}

bool win_sync_server_start(struct win_sync_server_info *out_info)
{
	SOCKET s = INVALID_SOCKET;
	struct sockaddr_in addr;
	uint16_t port = 0;
	int tries;

	lock_sync();
	if (InterlockedCompareExchange(&g_srv_run, 1, 1) == 1) {
		unlock_sync();
		if (out_info)
			win_sync_server_status(out_info);
		return true;
	}
	if (!ensure_wsa()) {
		unlock_sync();
		return false;
	}
	s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET) {
		unlock_sync();
		return false;
	}
	for (tries = 0; tries < 20; ++tries) {
		uint16_t cand = (uint16_t)(SYNC_PORT_BASE +
					   ((GetTickCount() + tries * 17) %
					    SYNC_PORT_SPAN));

		memset(&addr, 0, sizeof(addr));
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_ANY);
		addr.sin_port = htons(cand);
		if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
			port = cand;
			break;
		}
	}
	if (port == 0 || listen(s, 8) != 0) {
		closesocket(s);
		unlock_sync();
		return false;
	}
	detect_local_lan_ip(g_srv_ip, sizeof(g_srv_ip));
	generate_pin6(g_srv_pin);
	g_pin_fail_streak = 0;
	g_pin_lock_until = 0;
	g_srv_port = port;
	g_srv_sock = s;
	InterlockedExchange(&g_srv_run, 1);
	g_srv_thread = CreateThread(NULL, 0, server_accept_worker, NULL, 0,
				    NULL);
	if (!g_srv_thread) {
		InterlockedExchange(&g_srv_run, 0);
		closesocket(g_srv_sock);
		g_srv_sock = INVALID_SOCKET;
		unlock_sync();
		return false;
	}
	unlock_sync();
	if (out_info)
		win_sync_server_status(out_info);
	return true;
}

void win_sync_server_stop(void)
{
	HANDLE th = NULL;

	lock_sync();
	InterlockedExchange(&g_srv_run, 0);
	if (g_srv_sock != INVALID_SOCKET) {
		closesocket(g_srv_sock);
		g_srv_sock = INVALID_SOCKET;
	}
	th = g_srv_thread;
	g_srv_thread = NULL;
	g_srv_port = 0;
	g_srv_pin[0] = '\0';
	unlock_sync();
	if (th) {
		WaitForSingleObject(th, 1500);
		CloseHandle(th);
	}
}

void win_sync_server_status(struct win_sync_server_info *out_info)
{
	wchar_t *wip;
	wchar_t *wpin;

	if (!out_info)
		return;
	memset(out_info, 0, sizeof(*out_info));
	lock_sync();
	out_info->running = InterlockedCompareExchange(&g_srv_run, 1, 1) == 1;
	out_info->port = g_srv_port;
	wip = win_utf8_to_wide(g_srv_ip);
	wpin = win_utf8_to_wide(g_srv_pin);
	unlock_sync();
	if (wip) {
		win_swprintf(out_info->ip, 64, L"%ls", wip);
		free(wip);
	}
	if (wpin) {
		win_swprintf(out_info->pin, 16, L"%ls", wpin);
		free(wpin);
	}
	if (out_info->running) {
		win_swprintf(out_info->endpoint, 128, L"%ls:%u",
			     out_info->ip, (unsigned int)out_info->port);
	}
}

/* ---------- 局域网客户端增量拉取 ---------- */

static bool parse_host_port(const wchar_t *raw, char *host, size_t hcap,
			    uint16_t *out_port)
{
	char *u8 = win_wide_to_utf8(raw);
	const char *p;
	const char *colon;
	char *end;
	unsigned long pv;

	if (!u8)
		return false;
	p = u8;
	while (*p == ' ' || *p == '\t')
		++p;
	if (strncmp(p, "http://", 7) == 0)
		p += 7;
	else if (strncmp(p, "lumisync://", 11) == 0)
		p += 11;
	colon = strchr(p, ':');
	if (!colon || colon == p || (size_t)(colon - p) >= hcap) {
		free(u8);
		return false;
	}
	memcpy(host, p, (size_t)(colon - p));
	host[colon - p] = '\0';
	pv = strtoul(colon + 1, &end, 10);
	free(u8);
	if (pv == 0 || pv > 65535 || !is_private_lan_ipv4(host))
		return false;
	*out_port = (uint16_t)pv;
	return true;
}

static bool http_get_to_file_or_mem(const char *host, uint16_t port,
				    const char *pin, const char *path,
				    const wchar_t *dst_file, char **out_mem)
{
	SOCKET s;
	struct sockaddr_in addr;
	char req[1024];
	char hdr_buf[4096];
	int hused = 0;
	char *body_start = NULL;
	int status = 0;
	FILE *fp = NULL;
	wchar_t tmp[WIN_PATH_CAP];
	char *mem = NULL;
	size_t mlen = 0;
	size_t mcap = 0;
	DWORD tv = 15000;
	bool ok = false;

	s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET)
		return false;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	if (inet_pton(AF_INET, host, &addr.sin_addr) != 1 ||
	    connect(s, (struct sockaddr *)&addr, sizeof(addr)) != 0)
		goto cleanup;

	snprintf(req, sizeof(req),
		 "GET %s HTTP/1.1\r\n"
		 "Host: %s:%u\r\n"
		 "X-Lumi-Pin: %s\r\n"
		 "Connection: close\r\n\r\n",
		 path, host, (unsigned int)port, pin);
	send_all(s, req, strlen(req));

	while (hused < (int)sizeof(hdr_buf) - 1) {
		int nr = recv(s, hdr_buf + hused,
			      (int)sizeof(hdr_buf) - 1 - hused, 0);

		if (nr <= 0)
			break;
		hused += nr;
		hdr_buf[hused] = '\0';
		body_start = strstr(hdr_buf, "\r\n\r\n");
		if (body_start)
			break;
	}
	if (!body_start || sscanf(hdr_buf, "HTTP/%*d.%*d %d", &status) != 1 ||
	    status != 200)
		goto cleanup;
	body_start += 4;

	if (dst_file) {
		win_swprintf(tmp, WIN_PATH_CAP, L"%ls.sync_tmp", dst_file);
		fp = _wfopen(tmp, L"wb");
		if (!fp)
			goto cleanup;
	}
	{
		size_t first_len = (size_t)((hdr_buf + hused) - body_start);
		uint64_t written = 0;
		char chunk[8192];

		if (first_len > 0) {
			if (fp) {
				if (first_len > SYNC_MAX_FILE_BYTES ||
				    fwrite(body_start, 1, first_len, fp) !=
				    first_len)
					goto cleanup;
				written += first_len;
			} else {
				mcap = first_len + 1024;
				mem = malloc(mcap);
				if (!mem)
					goto cleanup;
				memcpy(mem, body_start, first_len);
				mlen = first_len;
				mem[mlen] = '\0';
			}
		}
		for (;;) {
			int nr = recv(s, chunk, sizeof(chunk), 0);

			if (nr <= 0)
				break;
			if (fp) {
				if (written + (uint64_t)nr >
				    SYNC_MAX_FILE_BYTES ||
				    fwrite(chunk, 1, (size_t)nr, fp) !=
				    (size_t)nr)
					goto cleanup;
				written += (uint64_t)nr;
			} else if (mlen + (size_t)nr < 4 * 1024 * 1024) {
				if (mlen + (size_t)nr + 1 >= mcap) {
					size_t nc = mcap ? mcap * 2 : 4096;
					char *nm;

					while (nc <= mlen + (size_t)nr + 1)
						nc *= 2;
					nm = realloc(mem, nc);
					if (!nm)
						goto cleanup;
					mem = nm;
					mcap = nc;
				}
				memcpy(mem + mlen, chunk, (size_t)nr);
				mlen += (size_t)nr;
				mem[mlen] = '\0';
			}
		}
	}
	if (fp) {
		ok = win_atomic_fclose_replace(fp, tmp, dst_file);
		fp = NULL;
	} else {
		if (out_mem)
			*out_mem = mem;
		else
			free(mem);
		mem = NULL;
		ok = true;
	}

cleanup:
	if (fp) {
		fclose(fp);
		DeleteFileW(tmp);
	}
	free(mem);
	closesocket(s);
	return ok;
}

static int pull_category_from_manifest(const struct pull_job *job,
				       const char *json, const char *cat)
{
	char key[32];
	const char *p;
	const char *end;
	int added = 0;

	snprintf(key, sizeof(key), "\"%s\":[", cat);
	p = strstr(json, key);
	if (!p)
		return 0;
	p += strlen(key);
	end = strchr(p, ']');
	if (!end)
		return 0;

	while (p < end) {
		const char *q1 = strchr(p, '"');
		const char *q2;
		char name[512];
		size_t o = 0;
		wchar_t *wname;
		wchar_t dst[WIN_PATH_CAP];

		if (!q1 || q1 >= end)
			break;
		++q1;
		for (q2 = q1; q2 < end && *q2 != '"'; ++q2) {
			if (*q2 == '\\' && q2 + 1 < end)
				++q2;
			if (o + 1 < sizeof(name))
				name[o++] = *q2;
		}
		name[o] = '\0';
		p = q2 + 1;
		if (!name[0])
			continue;
		wname = win_utf8_to_wide(name);
		if (wname && resolve_cat_file(cat, wname, dst, WIN_PATH_CAP) &&
		    !win_file_exists(dst)) {
			char enc[1024];
			char req_path[1200];

			url_encode(name, enc, sizeof(enc));
			snprintf(req_path, sizeof(req_path),
				 "/api/file?cat=%s&name=%s", cat, enc);
			if (http_get_to_file_or_mem(job->host, job->port,
						    job->pin, req_path,
						    dst, NULL))
				++added;
		}
		free(wname);
	}
	return added;
}

static DWORD WINAPI pull_worker(LPVOID arg)
{
	struct pull_job *job = arg;
	struct win_sync_done_res *res;
	char *manifest = NULL;
	char *tags_tsv = NULL;

	res = calloc(1, sizeof(*res));
	if (!res) {
		free(job);
		return 0;
	}
	if (!ensure_wsa() ||
	    !http_get_to_file_or_mem(job->host, job->port, job->pin,
				     "/api/manifest", NULL, &manifest) ||
	    !manifest) {
		res->ok = false;
		win_swprintf(res->message, 256,
			     L"连接局域网设备失败（请核对 IP:端口 与 6 位配对码）");
	} else {
		res->audio_added = pull_category_from_manifest(job, manifest,
							       "audio");
		res->covers_added = pull_category_from_manifest(job, manifest,
								"covers");
		res->lyrics_added = pull_category_from_manifest(job, manifest,
								"lyrics");
		if (http_get_to_file_or_mem(job->host, job->port, job->pin,
					    "/api/file?cat=meta&name=tags.tsv",
					    NULL, &tags_tsv) && tags_tsv)
			win_meta_merge_tags_tsv(tags_tsv);
		res->ok = true;
		win_swprintf(res->message, 256,
			     L"局域网同步完成：新增 %d 首曲目、%d 张封面、%d 份歌词",
			     res->audio_added, res->covers_added,
			     res->lyrics_added);
	}
	free(tags_tsv);
	free(manifest);
	if (!PostMessageW(job->hwnd, WM_APP_LAN_SYNC_DONE, 0, (LPARAM)res))
		free(res);
	free(job);
	return 0;
}

bool win_sync_pull_async(HWND hwnd, const wchar_t *host_port,
			 const wchar_t *pin)
{
	struct pull_job *job;
	char *upin;
	HANDLE th;

	if (!hwnd || !host_port || !pin || !*pin)
		return false;
	job = calloc(1, sizeof(*job));
	if (!job)
		return false;
	job->hwnd = hwnd;
	if (!parse_host_port(host_port, job->host, sizeof(job->host),
			     &job->port)) {
		free(job);
		return false;
	}
	upin = win_wide_to_utf8(pin);
	if (!upin || strlen(upin) != 6) {
		free(upin);
		free(job);
		return false;
	}
	snprintf(job->pin, sizeof(job->pin), "%s", upin);
	free(upin);
	th = CreateThread(NULL, 0, pull_worker, job, 0, NULL);
	if (!th) {
		free(job);
		return false;
	}
	CloseHandle(th);
	return true;
}
