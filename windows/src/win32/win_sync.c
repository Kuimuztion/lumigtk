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
#include <bcrypt.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_covers.h"
#include "win_lyrics.h"
#include "win_messages.h"
#include "win_meta.h"
#include "win_playlists.h"
#include "win_sync.h"

#define SYNC_PORT_BASE		38500
#define SYNC_PORT_SPAN		500
#define SYNC_DISC_PORT		38499
#define SYNC_DISC_REQ		"LUMISYNC_DISC_V1"
#define SYNC_MAX_FILE_BYTES	(256ULL * 1024ULL * 1024ULL)
#define SYNC_PIN_LOCK_FAILS	5
#define SYNC_PIN_LOCK_MS	30000ULL
#define SYNC_PIN_LOCK_MAX_MS	300000ULL
#define SYNC_MAX_CLIENTS	8
#define SYNC_MAX_PER_IP		4
#define SYNC_IP_TRACK_MAX	16
#define SYNC_HDR_DEADLINE_MS	5000ULL

struct ip_state {
	uint32_t	ip_nbo;
	int		active;
	int		fails;
	ULONGLONG	lock_until;
	ULONGLONG	last_seen;
};

struct client_ctx {
	SOCKET		sock;
	uint32_t	peer_ip;
};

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
static volatile LONG g_active_clients;
static SOCKET g_srv_sock = INVALID_SOCKET;
static SOCKET g_disc_sock = INVALID_SOCKET;
static HANDLE g_srv_thread;
static HANDLE g_disc_thread;
static uint16_t g_srv_port;
static char g_srv_ip[64];
static char g_srv_pin[16];
static struct ip_state g_ip_states[SYNC_IP_TRACK_MAX];

static struct ip_state *find_or_alloc_ip_locked(uint32_t ip_nbo,
						ULONGLONG now)
{
	int i;
	int oldest = 0;

	for (i = 0; i < SYNC_IP_TRACK_MAX; ++i) {
		if (g_ip_states[i].ip_nbo == ip_nbo &&
		    (g_ip_states[i].active > 0 || g_ip_states[i].last_seen > 0))
			return &g_ip_states[i];
	}
	for (i = 0; i < SYNC_IP_TRACK_MAX; ++i) {
		if (g_ip_states[i].active == 0 &&
		    g_ip_states[i].last_seen == 0) {
			memset(&g_ip_states[i], 0, sizeof(g_ip_states[i]));
			g_ip_states[i].ip_nbo = ip_nbo;
			g_ip_states[i].last_seen = now;
			return &g_ip_states[i];
		}
		if (g_ip_states[i].active == 0 &&
		    (g_ip_states[oldest].active > 0 ||
		     g_ip_states[i].last_seen < g_ip_states[oldest].last_seen))
			oldest = i;
	}
	if (g_ip_states[oldest].active > 0)
		return NULL;
	memset(&g_ip_states[oldest], 0, sizeof(g_ip_states[oldest]));
	g_ip_states[oldest].ip_nbo = ip_nbo;
	g_ip_states[oldest].last_seen = now;
	return &g_ip_states[oldest];
}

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

static bool is_private_lan_addr(uint32_t ip_nbo)
{
	char buf[64];
	struct in_addr ia;

	ia.s_addr = ip_nbo;
	if (!inet_ntop(AF_INET, &ia, buf, sizeof(buf)))
		return false;
	return is_private_lan_ipv4(buf);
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

/* 使用 Windows CNG BCryptGenRandom 生成密码学安全 6 位 PIN，失败时拒绝启动 */
static bool generate_pin6(char out[16])
{
	uint32_t rnd = 0;
	NTSTATUS st;

	st = BCryptGenRandom(NULL, (PUCHAR)&rnd, sizeof(rnd),
			     BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	if (st != 0) {
		out[0] = '\0';
		return false;
	}
	snprintf(out, 16, "%06u", (unsigned int)(rnd % 1000000U));
	return true;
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

	if (!src || !dst || cap == 0)
		return false;
	while (*src) {
		if (o + 1 >= cap) {
			dst[0] = '\0';
			return false;
		}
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
		   ",\"meta\":[\"tags.tsv\",\"playlists.tsv\",\"favorites.tsv\",\"covers.tsv\"]}");
	return buf;
}

static bool is_allowed_sync_image(const wchar_t *name)
{
	const wchar_t *dot = name ? wcsrchr(name, L'.') : NULL;

	if (!dot)
		return false;
	return _wcsicmp(dot, L".jpg") == 0 || _wcsicmp(dot, L".jpeg") == 0 ||
	       _wcsicmp(dot, L".png") == 0 || _wcsicmp(dot, L".webp") == 0 ||
	       _wcsicmp(dot, L".bmp") == 0;
}

static bool is_allowed_sync_lrc(const wchar_t *name)
{
	const wchar_t *dot = name ? wcsrchr(name, L'.') : NULL;

	return dot && _wcsicmp(dot, L".lrc") == 0;
}

static bool is_valid_pin6_digits(const char *pin)
{
	int i;

	if (!pin || strlen(pin) != 6)
		return false;
	for (i = 0; i < 6; ++i) {
		if (!isdigit((unsigned char)pin[i]))
			return false;
	}
	return true;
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
		return is_allowed_sync_image(wname) &&
		       win_covers_dir(dir, WIN_PATH_CAP) &&
		       win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	}
	if (strcmp(cat, "lyrics") == 0) {
		return is_allowed_sync_lrc(wname) &&
		       win_lyrics_dir(dir, WIN_PATH_CAP) &&
		       win_swprintf(out, cap, L"%ls\\%ls", dir, wname) > 0;
	}
	if (strcmp(cat, "meta") == 0) {
		if (_wcsicmp(wname, L"tags.tsv") != 0 &&
		    _wcsicmp(wname, L"playlists.tsv") != 0 &&
		    _wcsicmp(wname, L"favorites.tsv") != 0 &&
		    _wcsicmp(wname, L"covers.tsv") != 0)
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

static void handle_client(SOCKET cli, uint32_t peer_ip)
{
	char req[4096];
	int total = 0;
	char method[16];
	char uri[1024];
	char got_pin[32] = { 0 };
	char pin_copy[16] = { 0 };
	ULONGLONG now;
	ULONGLONG deadline;
	bool locked = false;
	DWORD tv = 2000;

	deadline = GetTickCount64() + SYNC_HDR_DEADLINE_MS;
	setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
	setsockopt(cli, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));

	while (total < (int)sizeof(req) - 1) {
		ULONGLONG cur = GetTickCount64();
		DWORD rem;
		int nr;

		if (cur >= deadline)
			return;
		rem = (DWORD)(deadline - cur);
		if (rem < 200)
			rem = 200;
		if (rem > 2000)
			rem = 2000;
		setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO,
			   (const char *)&rem, sizeof(rem));
		nr = recv(cli, req + total,
			  (int)sizeof(req) - 1 - total, 0);
		if (nr <= 0)
			break;
		total += nr;
		req[total] = '\0';
		if (strstr(req, "\r\n\r\n") != NULL)
			break;
	}
	if (total <= 0 || strstr(req, "\r\n\r\n") == NULL)
		return;
	if (sscanf(req, "%15s %1023s", method, uri) != 2 ||
	    strcmp(method, "GET") != 0) {
		send_http_text(cli, 405, "Method Not Allowed", "text/plain",
			       "GET only");
		return;
	}

	now = GetTickCount64();
	lock_sync();
	{
		struct ip_state *st = find_or_alloc_ip_locked(peer_ip, now);

		if (st && st->lock_until > now)
			locked = true;
		snprintf(pin_copy, sizeof(pin_copy), "%s", g_srv_pin);
	}
	unlock_sync();

	if (locked) {
		send_http_text(cli, 429, "Too Many Requests", "text/plain",
			       "pin locked");
		return;
	}

	extract_pin_header(req, got_pin);
	if (!ct_eq_pin(got_pin, pin_copy)) {
		bool now_locked = false;

		lock_sync();
		{
			struct ip_state *st =
				find_or_alloc_ip_locked(peer_ip,
							GetTickCount64());

			if (st) {
				++st->fails;
				st->last_seen = GetTickCount64();
				if (st->fails >= SYNC_PIN_LOCK_FAILS) {
					int shift = st->fails -
						    SYNC_PIN_LOCK_FAILS;
					ULONGLONG dur;

					if (shift > 4)
						shift = 4;
					dur = SYNC_PIN_LOCK_MS << shift;
					if (dur > SYNC_PIN_LOCK_MAX_MS)
						dur = SYNC_PIN_LOCK_MAX_MS;
					st->lock_until = st->last_seen + dur;
					now_locked = true;
				}
			}
		}
		unlock_sync();
		send_http_text(cli, now_locked ? 429 : 403,
			       now_locked ? "Too Many Requests" : "Forbidden",
			       "text/plain",
			       now_locked ? "pin locked" : "invalid pin");
		return;
	}
	lock_sync();
	{
		struct ip_state *st =
			find_or_alloc_ip_locked(peer_ip, GetTickCount64());

		if (st) {
			st->fails = 0;
			st->lock_until = 0;
		}
	}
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

static DWORD WINAPI client_worker(LPVOID arg)
{
	struct client_ctx *ctx = arg;
	SOCKET cli = ctx->sock;
	uint32_t peer_ip = ctx->peer_ip;

	free(ctx);
	handle_client(cli, peer_ip);
	closesocket(cli);
	lock_sync();
	{
		struct ip_state *st =
			find_or_alloc_ip_locked(peer_ip, GetTickCount64());

		if (st && st->active > 0)
			--st->active;
	}
	unlock_sync();
	InterlockedDecrement(&g_active_clients);
	return 0;
}

static DWORD WINAPI disc_responder_worker(LPVOID arg)
{
	SOCKET us = (SOCKET)(uintptr_t)arg;
	char host_name[64] = "Windows";
	DWORD hsz = (DWORD)sizeof(host_name);

	GetComputerNameA(host_name, &hsz);
	while (InterlockedCompareExchange(&g_srv_run, 1, 1) == 1) {
		char buf[128];
		struct sockaddr_in from;
		int flen = sizeof(from);
		int nr = recvfrom(us, buf, (int)sizeof(buf) - 1, 0,
				  (struct sockaddr *)&from, &flen);

		if (nr <= 0)
			break;
		if (from.sin_family != AF_INET ||
		    !is_private_lan_addr(from.sin_addr.s_addr))
			continue;
		buf[nr] = '\0';
		if (strncmp(buf, SYNC_DISC_REQ, strlen(SYNC_DISC_REQ)) == 0) {
			char reply[256];
			uint16_t port;

			lock_sync();
			port = g_srv_port;
			unlock_sync();
			if (port > 0) {
				snprintf(reply, sizeof(reply),
					 "LUMISYNC_HERE_V1 %u %s",
					 (unsigned int)port, host_name);
				sendto(us, reply, (int)strlen(reply), 0,
				       (const struct sockaddr *)&from, flen);
			}
		}
	}
	return 0;
}

static DWORD WINAPI server_accept_worker(LPVOID arg)
{
	SOCKET listen_sock = (SOCKET)(uintptr_t)arg;

	while (InterlockedCompareExchange(&g_srv_run, 1, 1) == 1) {
		struct sockaddr_in peer;
		int plen = sizeof(peer);
		SOCKET cli = accept(listen_sock, (struct sockaddr *)&peer,
				    &plen);
		struct client_ctx *ctx;
		bool ip_ok;
		bool quota_ok = false;

		if (cli == INVALID_SOCKET)
			break;
		ip_ok = peer.sin_family == AF_INET &&
			is_private_lan_addr(peer.sin_addr.s_addr);
		if (!ip_ok) {
			closesocket(cli);
			continue;
		}
		if (InterlockedIncrement(&g_active_clients) >
		    SYNC_MAX_CLIENTS) {
			InterlockedDecrement(&g_active_clients);
			send_http_text(cli, 503, "Busy", "text/plain", "busy");
			closesocket(cli);
			continue;
		}
		lock_sync();
		{
			struct ip_state *st = find_or_alloc_ip_locked(
				peer.sin_addr.s_addr, GetTickCount64());

			if (st && st->active < SYNC_MAX_PER_IP) {
				++st->active;
				st->last_seen = GetTickCount64();
				quota_ok = true;
			}
		}
		unlock_sync();
		if (!quota_ok) {
			InterlockedDecrement(&g_active_clients);
			send_http_text(cli, 429, "Too Many Requests",
				       "text/plain", "too many connections");
			closesocket(cli);
			continue;
		}
		ctx = malloc(sizeof(*ctx));
		if (!ctx) {
			lock_sync();
			{
				struct ip_state *st = find_or_alloc_ip_locked(
					peer.sin_addr.s_addr,
					GetTickCount64());

				if (st && st->active > 0)
					--st->active;
			}
			unlock_sync();
			InterlockedDecrement(&g_active_clients);
			closesocket(cli);
			continue;
		}
		ctx->sock = cli;
		ctx->peer_ip = peer.sin_addr.s_addr;
		{
			HANDLE ct = CreateThread(NULL, 0, client_worker,
						 ctx, 0, NULL);

			if (ct) {
				CloseHandle(ct);
			} else {
				free(ctx);
				lock_sync();
				{
					struct ip_state *st =
						find_or_alloc_ip_locked(
							peer.sin_addr.s_addr,
							GetTickCount64());

					if (st && st->active > 0)
						--st->active;
				}
				unlock_sync();
				InterlockedDecrement(&g_active_clients);
				closesocket(cli);
			}
		}
	}
	return 0;
}

bool win_sync_server_start(struct win_sync_server_info *out_info)
{
	SOCKET s = INVALID_SOCKET;
	SOCKET us = INVALID_SOCKET;
	HANDLE old_th = NULL;
	HANDLE old_dth = NULL;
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
	/* 回收可能因防爆破 auto_stop 残留的旧线程/句柄 */
	old_th = g_srv_thread;
	g_srv_thread = NULL;
	old_dth = g_disc_thread;
	g_disc_thread = NULL;
	if (g_srv_sock != INVALID_SOCKET) {
		closesocket(g_srv_sock);
		g_srv_sock = INVALID_SOCKET;
	}
	if (g_disc_sock != INVALID_SOCKET) {
		closesocket(g_disc_sock);
		g_disc_sock = INVALID_SOCKET;
	}
	unlock_sync();
	if (old_th) {
		WaitForSingleObject(old_th, 800);
		CloseHandle(old_th);
	}
	if (old_dth) {
		WaitForSingleObject(old_dth, 800);
		CloseHandle(old_dth);
	}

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
	detect_local_lan_ip(g_srv_ip, sizeof(g_srv_ip));
	if (!generate_pin6(g_srv_pin)) {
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
		if (inet_pton(AF_INET, g_srv_ip, &addr.sin_addr) != 1)
			addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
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
	memset(g_ip_states, 0, sizeof(g_ip_states));
	g_srv_port = port;
	g_srv_sock = s;
	InterlockedExchange(&g_srv_run, 1);
	g_srv_thread = CreateThread(NULL, 0, server_accept_worker,
				    (LPVOID)(uintptr_t)s, 0, NULL);
	if (!g_srv_thread) {
		InterlockedExchange(&g_srv_run, 0);
		closesocket(g_srv_sock);
		g_srv_sock = INVALID_SOCKET;
		unlock_sync();
		return false;
	}

	/* 启动可选 UDP 局域网自动发现应答（端口冲突不影响核心 TCP 同步） */
	us = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (us != INVALID_SOCKET) {
		BOOL reuse = TRUE;
		struct sockaddr_in uaddr;

		setsockopt(us, SOL_SOCKET, SO_REUSEADDR,
			   (const char *)&reuse, sizeof(reuse));
		memset(&uaddr, 0, sizeof(uaddr));
		uaddr.sin_family = AF_INET;
		uaddr.sin_addr.s_addr = htonl(INADDR_ANY);
		uaddr.sin_port = htons(SYNC_DISC_PORT);
		if (bind(us, (struct sockaddr *)&uaddr, sizeof(uaddr)) == 0) {
			g_disc_sock = us;
			g_disc_thread = CreateThread(
				NULL, 0, disc_responder_worker,
				(LPVOID)(uintptr_t)us, 0, NULL);
			if (!g_disc_thread) {
				closesocket(g_disc_sock);
				g_disc_sock = INVALID_SOCKET;
			}
		} else {
			closesocket(us);
		}
	}
	unlock_sync();
	if (out_info)
		win_sync_server_status(out_info);
	return true;
}

void win_sync_server_stop(void)
{
	HANDLE th = NULL;
	HANDLE dth = NULL;

	lock_sync();
	InterlockedExchange(&g_srv_run, 0);
	if (g_srv_sock != INVALID_SOCKET) {
		shutdown(g_srv_sock, SD_BOTH);
		closesocket(g_srv_sock);
		g_srv_sock = INVALID_SOCKET;
	}
	if (g_disc_sock != INVALID_SOCKET) {
		closesocket(g_disc_sock);
		g_disc_sock = INVALID_SOCKET;
	}
	th = g_srv_thread;
	g_srv_thread = NULL;
	dth = g_disc_thread;
	g_disc_thread = NULL;
	g_srv_port = 0;
	g_srv_pin[0] = '\0';
	unlock_sync();
	if (th) {
		WaitForSingleObject(th, 1500);
		CloseHandle(th);
	}
	if (dth) {
		WaitForSingleObject(dth, 1000);
		CloseHandle(dth);
	}
}

int win_sync_discover_peers(struct win_sync_peer *out_peers, int max_peers,
			    int wait_ms)
{
	SOCKET s;
	BOOL bcast = TRUE;
	struct sockaddr_in dst;
	int count = 0;
	ULONGLONG deadline;
	char my_ip[64] = { 0 };
	uint16_t my_port = 0;

	if (!out_peers || max_peers <= 0 || !ensure_wsa())
		return 0;
	if (max_peers > WIN_SYNC_MAX_PEERS)
		max_peers = WIN_SYNC_MAX_PEERS;
	if (wait_ms < 200)
		wait_ms = 200;
	if (wait_ms > 2000)
		wait_ms = 2000;

	lock_sync();
	snprintf(my_ip, sizeof(my_ip), "%s", g_srv_ip);
	my_port = g_srv_port;
	unlock_sync();

	s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET)
		return 0;
	setsockopt(s, SOL_SOCKET, SO_BROADCAST,
		   (const char *)&bcast, sizeof(bcast));
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_port = htons(SYNC_DISC_PORT);
	dst.sin_addr.s_addr = INADDR_BROADCAST;
	sendto(s, SYNC_DISC_REQ, (int)strlen(SYNC_DISC_REQ), 0,
	       (const struct sockaddr *)&dst, sizeof(dst));

	deadline = GetTickCount64() + (ULONGLONG)wait_ms;
	while (count < max_peers) {
		ULONGLONG now = GetTickCount64();
		fd_set rfds;
		struct timeval tv;
		int sr;

		if (now >= deadline)
			break;
		FD_ZERO(&rfds);
		FD_SET(s, &rfds);
		tv.tv_sec = 0;
		tv.tv_usec = (long)((deadline - now) * 1000ULL);
		if (tv.tv_usec > 200000L)
			tv.tv_usec = 200000L;
		sr = select(0, &rfds, NULL, NULL, &tv);
		if (sr <= 0)
			continue;
		{
			char rbuf[256];
			struct sockaddr_in from;
			int flen = sizeof(from);
			int nr = recvfrom(s, rbuf, (int)sizeof(rbuf) - 1, 0,
					  (struct sockaddr *)&from, &flen);
			char ip[64];
			unsigned int port = 0;
			char name[64] = "LumiGTK";
			bool dup = false;
			int i;

			if (nr <= 0)
				continue;
			rbuf[nr] = '\0';
			if (sscanf(rbuf, "LUMISYNC_HERE_V1 %u %63[^\r\n]",
				   &port, name) < 1 ||
			    port == 0 || port > 65535)
				continue;
			if (!inet_ntop(AF_INET, &from.sin_addr, ip,
				       sizeof(ip)) ||
			    !is_private_lan_ipv4(ip))
				continue;
			if (my_port == (uint16_t)port &&
			    strcmp(my_ip, ip) == 0)
				continue;
			{
				wchar_t ep[128];
				wchar_t *wip = win_utf8_to_wide(ip);
				wchar_t *wn = win_utf8_to_wide(name);

				if (!wip) {
					free(wn);
					continue;
				}
				win_swprintf(ep, 128, L"%ls:%u", wip, port);
				for (i = 0; i < count; ++i) {
					if (_wcsicmp(out_peers[i].endpoint,
						     ep) == 0) {
						dup = true;
						break;
					}
				}
				if (!dup) {
					win_swprintf(out_peers[count].endpoint,
						     128, L"%ls", ep);
					win_swprintf(out_peers[count].name, 64,
						     L"%ls",
						     wn ? wn : L"LumiGTK");
					out_peers[count].port = (uint16_t)port;
					++count;
				}
				free(wip);
				free(wn);
			}
		}
	}
	closesocket(s);
	return count;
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

static bool parse_content_length_hdr(const char *hdr_buf,
				     const char *hdr_end,
				     uint64_t *out_len)
{
	const char *p = hdr_buf;

	*out_len = 0;
	while (p < hdr_end) {
		const char *eol = strstr(p, "\r\n");
		size_t len = (eol && eol < hdr_end) ? (size_t)(eol - p)
						    : (size_t)(hdr_end - p);

		if (len > 15 && _strnicmp(p, "Content-Length:", 15) == 0) {
			const char *v = p + 15;
			char *endp = NULL;
			unsigned long long val;

			while (v < p + len && (*v == ' ' || *v == '\t'))
				++v;
			if (v >= p + len || !isdigit((unsigned char)*v))
				return false;
			val = strtoull(v, &endp, 10);
			if (!endp || endp == v)
				return false;
			*out_len = (uint64_t)val;
			return true;
		}
		if (!eol || eol >= hdr_end)
			break;
		p = eol + 2;
	}
	return false;
}

static bool http_get_to_file_or_mem(const char *host, uint16_t port,
				    const char *pin, const char *path,
				    const wchar_t *dst_file,
				    bool verify_image, char **out_mem)
{
	SOCKET s;
	struct sockaddr_in addr;
	char req[1024];
	char hdr_buf[4096];
	int hused = 0;
	char *body_start = NULL;
	int status = 0;
	uint64_t expect_len = 0;
	bool has_cl = false;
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
	has_cl = parse_content_length_hdr(hdr_buf, body_start, &expect_len);
	if (dst_file && (!has_cl || expect_len > SYNC_MAX_FILE_BYTES))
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

			if (nr < 0)
				goto cleanup;
			if (nr == 0)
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
		if (fp && written != expect_len)
			goto cleanup;
		if (!fp && has_cl && (uint64_t)mlen != expect_len)
			goto cleanup;
	}
	if (fp) {
		if (ferror(fp) || fflush(fp) != 0 || fclose(fp) != 0) {
			fp = NULL;
			DeleteFileW(tmp);
			goto cleanup;
		}
		fp = NULL;
		if (verify_image && !win_is_safe_image_file(tmp)) {
			DeleteFileW(tmp);
			goto cleanup;
		}
		ok = MoveFileExW(tmp, dst_file, MOVEFILE_REPLACE_EXISTING) != 0;
		if (!ok)
			DeleteFileW(tmp);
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
	int added = 0;
	bool is_cover = strcmp(cat, "covers") == 0;

	snprintf(key, sizeof(key), "\"%s\":[", cat);
	p = strstr(json, key);
	if (!p)
		return 0;
	p += strlen(key);

	/* 字符串与转义感知遍历 JSON 数组，曲名含 ']' 不会截断后续条目 */
	while (*p) {
		char name[512];
		size_t o = 0;
		wchar_t *wname;
		wchar_t dst[WIN_PATH_CAP];

		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ||
		       *p == ',')
			++p;
		if (*p == ']' || *p == '\0')
			break;
		if (*p != '"')
			break;
		++p;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) {
				++p;
				if (*p == 'u' &&
				    isxdigit((unsigned char)p[1]) &&
				    isxdigit((unsigned char)p[2]) &&
				    isxdigit((unsigned char)p[3]) &&
				    isxdigit((unsigned char)p[4])) {
					char hx[5] = { p[1], p[2], p[3], p[4],
						       '\0' };
					uint32_t cp = (uint32_t)strtoul(
						hx, NULL, 16);

					p += 5;
					if (cp >= 0xD800U && cp <= 0xDBFFU &&
					    p[0] == '\\' && p[1] == 'u' &&
					    isxdigit((unsigned char)p[2]) &&
					    isxdigit((unsigned char)p[3]) &&
					    isxdigit((unsigned char)p[4]) &&
					    isxdigit((unsigned char)p[5])) {
						char lx[5] = { p[2], p[3],
							       p[4], p[5],
							       '\0' };
						uint32_t lo = (uint32_t)strtoul(
							lx, NULL, 16);

						if (lo >= 0xDC00U &&
						    lo <= 0xDFFFU) {
							cp = 0x10000U +
							     (((cp - 0xD800U)
							       << 10) |
							      (lo - 0xDC00U));
							p += 6;
						}
					}
					if (cp < 0x80U && o + 1 < sizeof(name)) {
						name[o++] = (char)cp;
					} else if (cp < 0x800U &&
						   o + 2 < sizeof(name)) {
						name[o++] = (char)(0xC0U |
								   (cp >> 6));
						name[o++] = (char)(0x80U |
								   (cp & 0x3FU));
					} else if (cp < 0x10000U &&
						   (cp < 0xD800U ||
						    cp > 0xDFFFU) &&
						   o + 3 < sizeof(name)) {
						name[o++] = (char)(0xE0U |
								   (cp >> 12));
						name[o++] = (char)(0x80U |
								   ((cp >> 6) &
								    0x3FU));
						name[o++] = (char)(0x80U |
								   (cp & 0x3FU));
					} else if (cp <= 0x10FFFFU &&
						   o + 4 < sizeof(name)) {
						name[o++] = (char)(0xF0U |
								   (cp >> 18));
						name[o++] = (char)(0x80U |
								   ((cp >> 12) &
								    0x3FU));
						name[o++] = (char)(0x80U |
								   ((cp >> 6) &
								    0x3FU));
						name[o++] = (char)(0x80U |
								   (cp & 0x3FU));
					}
					continue;
				}
				if (o + 1 < sizeof(name))
					name[o++] = *p;
				++p;
			} else {
				if (o + 1 < sizeof(name))
					name[o++] = *p;
				++p;
			}
		}
		if (*p == '"')
			++p;
		name[o] = '\0';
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
						    dst, is_cover, NULL))
				++added;
		}
		free(wname);
	}
	return added;
}

/* 安全并集合并远端 favorites.tsv 到本地收藏 */
static int merge_remote_favorites_tsv(const char *tsv_utf8)
{
	struct win_favorites_store fav = { 0 };
	const char *p = tsv_utf8;
	int added = 0;

	if (!p || !*p)
		return 0;
	win_favorites_load(&fav);
	while (*p) {
		const char *eol = strchr(p, '\n');
		size_t len = eol ? (size_t)(eol - p) : strlen(p);
		char line[1024];

		while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == '\n'))
			--len;
		if (len >= 3 && (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
			p += 3;
			len -= 3;
		}
		if (len > 0 && len < sizeof(line) && p[0] != '#') {
			wchar_t *wtr;

			memcpy(line, p, len);
			line[len] = '\0';
			wtr = win_utf8_to_wide(line);
			if (wtr && win_is_safe_basename(wtr) &&
			    !win_favorites_contains(&fav, wtr)) {
				win_favorites_toggle(&fav, wtr);
				++added;
			}
			free(wtr);
		}
		if (!eol)
			break;
		p = eol + 1;
	}
	win_favorites_free(&fav);
	return added;
}

/* 安全并集合并远端 playlists.tsv（兼容 Windows 三列 T 与 Linux 两列 T） */
static int merge_remote_playlists_tsv(const char *tsv_utf8)
{
	struct win_playlist_store store = { 0 };
	const char *p = tsv_utf8;
	wchar_t cur_pl_name[128] = { 0 };
	struct pl_id_map {
		wchar_t old_id[48];
		wchar_t name[128];
	} *id_map;
	int id_map_cnt = 0;
	int added = 0;

	if (!p || !*p)
		return 0;
	id_map = calloc(64, sizeof(*id_map));
	if (!id_map)
		return 0;
	win_playlists_load(&store);
	while (*p) {
		const char *eol = strchr(p, '\n');
		size_t len = eol ? (size_t)(eol - p) : strlen(p);
		char line[2048];

		while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == '\n'))
			--len;
		if (len >= 3 && (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
			p += 3;
			len -= 3;
		}
		if (len > 2 && len < sizeof(line) && p[0] != '#') {
			memcpy(line, p, len);
			line[len] = '\0';
			if (line[0] == 'P' && line[1] == '\t') {
				char *id = line + 2;
				char *t1 = strchr(id, '\t');
				char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;

				if (t1 && t1[1]) {
					wchar_t *wid;
					wchar_t *wname;
					int found = -1;
					int i;

					*t1 = '\0';
					if (t2)
						*t2 = '\0';
					wid = win_utf8_to_wide(id);
					wname = win_utf8_to_wide(t1 + 1);
					if (wname && *wname) {
						win_swprintf(cur_pl_name, 128,
							     L"%ls", wname);
						for (i = 0; i < store.count; ++i) {
							if (_wcsicmp(store.items[i].name,
								     wname) == 0) {
								found = i;
								break;
							}
						}
						if (found < 0)
							found = win_playlists_create(
								&store, wname);
						if (wid && *wid &&
						    id_map_cnt < 64) {
							win_swprintf(
								id_map[id_map_cnt].old_id,
								48, L"%ls", wid);
							win_swprintf(
								id_map[id_map_cnt].name,
								128, L"%ls", wname);
							++id_map_cnt;
						}
					}
					free(wid);
					free(wname);
				}
			} else if (line[0] == 'T' && line[1] == '\t') {
				char *rest = line + 2;
				char *t1 = strchr(rest, '\t');
				const wchar_t *target_name = NULL;
				wchar_t *wid = NULL;
				wchar_t *wtr = NULL;
				int i;

				if (t1 && t1[1]) {
					*t1 = '\0';
					wid = win_utf8_to_wide(rest);
					wtr = win_utf8_to_wide(t1 + 1);
					for (i = 0; wid && i < id_map_cnt; ++i) {
						if (_wcsicmp(id_map[i].old_id,
							     wid) == 0) {
							target_name =
								id_map[i].name;
							break;
						}
					}
				} else if (*rest && cur_pl_name[0]) {
					wtr = win_utf8_to_wide(rest);
					target_name = cur_pl_name;
				}
				if (target_name && wtr &&
				    win_is_safe_basename(wtr)) {
					for (i = 0; i < store.count; ++i) {
						if (_wcsicmp(store.items[i].name,
							     target_name) == 0) {
							if (win_playlists_add_track(
								    &store, i,
								    wtr) == 1)
								++added;
							break;
						}
					}
				}
				free(wid);
				free(wtr);
			}
		}
		if (!eol)
			break;
		p = eol + 1;
	}
	win_playlists_free(&store);
	free(id_map);
	return added;
}

static DWORD WINAPI pull_worker(LPVOID arg)
{
	struct pull_job *job = arg;
	struct win_sync_done_res *res;
	char *manifest = NULL;
	char *tags_tsv = NULL;
	char *pl_tsv = NULL;
	char *fav_tsv = NULL;

	res = calloc(1, sizeof(*res));
	if (!res) {
		free(job);
		return 0;
	}
	if (!ensure_wsa() ||
	    !http_get_to_file_or_mem(job->host, job->port, job->pin,
				     "/api/manifest", NULL, false,
				     &manifest) ||
	    !manifest) {
		res->ok = false;
		win_swprintf(res->message, 256,
			     L"连接局域网设备失败（请核对 IP:端口 与 6 位配对码）");
	} else {
		int fav_added = 0;
		int pl_added = 0;

		res->audio_added = pull_category_from_manifest(job, manifest,
							       "audio");
		res->covers_added = pull_category_from_manifest(job, manifest,
								"covers");
		res->lyrics_added = pull_category_from_manifest(job, manifest,
								"lyrics");
		if (http_get_to_file_or_mem(job->host, job->port, job->pin,
					    "/api/file?cat=meta&name=tags.tsv",
					    NULL, false, &tags_tsv) &&
		    tags_tsv)
			win_meta_merge_tags_tsv(tags_tsv);
		if (http_get_to_file_or_mem(
			    job->host, job->port, job->pin,
			    "/api/file?cat=meta&name=favorites.tsv",
			    NULL, false, &fav_tsv) && fav_tsv)
			fav_added = merge_remote_favorites_tsv(fav_tsv);
		if (http_get_to_file_or_mem(
			    job->host, job->port, job->pin,
			    "/api/file?cat=meta&name=playlists.tsv",
			    NULL, false, &pl_tsv) && pl_tsv)
			pl_added = merge_remote_playlists_tsv(pl_tsv);
		{
			char *cov_tsv = NULL;

			if (http_get_to_file_or_mem(
				    job->host, job->port, job->pin,
				    "/api/file?cat=meta&name=covers.tsv",
				    NULL, false, &cov_tsv) && cov_tsv)
				win_covers_merge_tsv(cov_tsv);
			free(cov_tsv);
		}
		res->ok = true;
		win_swprintf(res->message, 256,
			     L"局域网同步完成：+%d 曲目、+%d 封面、+%d 歌词、+%d 收藏、+%d 歌单条目",
			     res->audio_added, res->covers_added,
			     res->lyrics_added, fav_added, pl_added);
	}
	free(fav_tsv);
	free(pl_tsv);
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
	if (!is_valid_pin6_digits(upin)) {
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
