/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 端 LumiSync v1 局域网零云端增量同步模块（POSIX sockets，三端互通）。
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "common.h"
#include "covers.h"
#include "meta.h"
#include "playlists.h"
#include "sync.h"

#define SYNC_PORT_BASE		38500
#define SYNC_PORT_SPAN		500
#define SYNC_DISC_PORT		38499
#define SYNC_DISC_REQ		"LUMISYNC_DISC_V1"
#define SYNC_MAX_FILE_BYTES	(256ULL * 1024ULL * 1024ULL)
#define SYNC_PIN_LOCK_FAILS	5
#define SYNC_PIN_LOCK_US	(30LL * G_USEC_PER_SEC)
#define SYNC_PIN_LOCK_MAX_US	(300LL * G_USEC_PER_SEC)
#define SYNC_MAX_CLIENTS	8
#define SYNC_MAX_PER_IP		4
#define SYNC_IP_TRACK_MAX	16
#define SYNC_HDR_DEADLINE_US	(5LL * G_USEC_PER_SEC)

struct ip_state {
	uint32_t	ip_nbo;
	int		active;
	int		fails;
	gint64		lock_until_us;
	gint64		last_seen_us;
};

struct client_ctx {
	int		fd;
	uint32_t	peer_ip;
};

struct pull_job {
	char			host[128];
	uint16_t		port;
	char			pin[16];
	sync_pull_done_fn	cb;
	void			*data;
	bool			ok;
	int			audio_added;
	int			covers_added;
	int			lyrics_added;
	char			message[256];
};

static GMutex sync_lock;
static gint srv_run;
static gint active_clients;
static int srv_fd = -1;
static int disc_fd = -1;
static GThread *srv_thread;
static GThread *disc_thread;
static uint16_t srv_port;
static char srv_ip[64];
static char srv_pin[16];
static struct ip_state ip_states[SYNC_IP_TRACK_MAX];

static struct ip_state *find_or_alloc_ip_locked(uint32_t ip_nbo, gint64 now)
{
	int i;
	int oldest = 0;

	for (i = 0; i < SYNC_IP_TRACK_MAX; ++i) {
		if (ip_states[i].ip_nbo == ip_nbo &&
		    (ip_states[i].active > 0 || ip_states[i].last_seen_us > 0))
			return &ip_states[i];
	}
	for (i = 0; i < SYNC_IP_TRACK_MAX; ++i) {
		if (ip_states[i].active == 0 &&
		    ip_states[i].last_seen_us == 0) {
			memset(&ip_states[i], 0, sizeof(ip_states[i]));
			ip_states[i].ip_nbo = ip_nbo;
			ip_states[i].last_seen_us = now;
			return &ip_states[i];
		}
		if (ip_states[i].active == 0 &&
		    (ip_states[oldest].active > 0 ||
		     ip_states[i].last_seen_us < ip_states[oldest].last_seen_us))
			oldest = i;
	}
	if (ip_states[oldest].active > 0)
		return NULL;
	memset(&ip_states[oldest], 0, sizeof(ip_states[oldest]));
	ip_states[oldest].ip_nbo = ip_nbo;
	ip_states[oldest].last_seen_us = now;
	return &ip_states[oldest];
}

static bool generate_secure_pin6(char out[16])
{
	uint32_t rnd = 0;
	FILE *fp = fopen("/dev/urandom", "rb");
	bool got = false;

	if (fp) {
		got = fread(&rnd, 1, sizeof(rnd), fp) == sizeof(rnd);
		fclose(fp);
	}
	if (!got) {
		out[0] = '\0';
		return false;
	}
	g_snprintf(out, 16, "%06u", (unsigned int)(rnd % 1000000U));
	return true;
}

static bool ct_eq_pin(const char *a, const char *b)
{
	size_t la, lb, i;
	unsigned char diff = 0;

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
	unsigned int a = 0, b = 0, c = 0, d = 0;

	if (!ip || sscanf(ip, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
		return false;
	if (a > 255 || b > 255 || c > 255 || d > 255)
		return false;
	return a == 10 || a == 127 || (a == 192 && b == 168) ||
	       (a == 172 && b >= 16 && b <= 31);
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

static void detect_lan_ip(char *out, size_t cap)
{
	int fd;
	struct sockaddr_in dst, loc;
	socklen_t llen = sizeof(loc);

	g_snprintf(out, cap, "127.0.0.1");
	fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0)
		return;
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_port = htons(53);
	dst.sin_addr.s_addr = htonl(0xC0A80101U);
	if (connect(fd, (struct sockaddr *)&dst, sizeof(dst)) == 0 &&
	    getsockname(fd, (struct sockaddr *)&loc, &llen) == 0) {
		char buf[64];

		if (inet_ntop(AF_INET, &loc.sin_addr, buf, sizeof(buf)) &&
		    is_private_lan_ipv4(buf))
			g_snprintf(out, cap, "%s", buf);
	}
	close(fd);
}

static void send_all_fd(int fd, const void *buf, size_t len)
{
	const char *p = buf;

	while (len > 0) {
		ssize_t n = send(fd, p, len > 32768 ? 32768 : len,
				 MSG_NOSIGNAL);

		if (n <= 0)
			break;
		p += n;
		len -= (size_t)n;
	}
}

static void send_http_text(int fd, int code, const char *status,
			   const char *ctype, const char *body)
{
	char hdr[512];
	size_t blen = body ? strlen(body) : 0;
	int hlen = snprintf(hdr, sizeof(hdr),
			    "HTTP/1.1 %d %s\r\n"
			    "Content-Type: %s\r\n"
			    "Content-Length: %zu\r\n"
			    "Connection: close\r\n\r\n",
			    code, status, ctype, blen);

	if (hlen > 0)
		send_all_fd(fd, hdr, (size_t)hlen);
	if (blen > 0)
		send_all_fd(fd, body, blen);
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

static void append_dir_json(GString *out, const char *dir, bool audio_only)
{
	GDir *d = g_dir_open(dir, 0, NULL);
	const char *name;
	bool first = true;

	g_string_append_c(out, '[');
	if (d) {
		while ((name = g_dir_read_name(d)) != NULL) {
			const char *p;

			if (!is_safe_basename(name) || strstr(name, ".tmp"))
				continue;
			if (audio_only && !is_supported_audio(name))
				continue;
			if (!first)
				g_string_append_c(out, ',');
			first = false;
			g_string_append_c(out, '"');
			for (p = name; *p; ++p) {
				if (*p == '"' || *p == '\\')
					g_string_append_c(out, '\\');
				g_string_append_c(out, *p);
			}
			g_string_append_c(out, '"');
		}
		g_dir_close(d);
	}
	g_string_append_c(out, ']');
}

static char *build_manifest_json(void)
{
	GString *out = g_string_new("{\"app\":\"lumigtk\",\"v\":1,\"audio\":");
	char *dir;

	dir = audio_dir();
	append_dir_json(out, dir, true);
	g_free(dir);

	g_string_append(out, ",\"covers\":");
	dir = covers_dir();
	append_dir_json(out, dir, false);
	g_free(dir);

	g_string_append(out, ",\"lyrics\":");
	dir = lyrics_dir();
	append_dir_json(out, dir, false);
	g_free(dir);

	g_string_append(out,
		",\"meta\":[\"tags.tsv\",\"playlists.tsv\",\"favorites.tsv\",\"covers.tsv\"]}");
	return g_string_free(out, FALSE);
}

static bool is_allowed_sync_image(const char *name)
{
	const char *dot = name ? strrchr(name, '.') : NULL;

	if (!dot)
		return false;
	return g_ascii_strcasecmp(dot, ".jpg") == 0 ||
	       g_ascii_strcasecmp(dot, ".jpeg") == 0 ||
	       g_ascii_strcasecmp(dot, ".png") == 0 ||
	       g_ascii_strcasecmp(dot, ".webp") == 0 ||
	       g_ascii_strcasecmp(dot, ".bmp") == 0;
}

static bool is_allowed_sync_lrc(const char *name)
{
	const char *dot = name ? strrchr(name, '.') : NULL;

	return dot && g_ascii_strcasecmp(dot, ".lrc") == 0;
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

static char *resolve_cat_file(const char *cat, const char *name)
{
	char *dir = NULL;
	char *out = NULL;

	if (!is_safe_basename(name))
		return NULL;
	if (strcmp(cat, "audio") == 0) {
		if (is_supported_audio(name))
			dir = audio_dir();
	} else if (strcmp(cat, "covers") == 0) {
		if (is_allowed_sync_image(name))
			dir = covers_dir();
	} else if (strcmp(cat, "lyrics") == 0) {
		if (is_allowed_sync_lrc(name))
			dir = lyrics_dir();
	} else if (strcmp(cat, "meta") == 0) {
		if (strcmp(name, "tags.tsv") == 0 ||
		    strcmp(name, "playlists.tsv") == 0 ||
		    strcmp(name, "favorites.tsv") == 0 ||
		    strcmp(name, "covers.tsv") == 0)
			dir = config_dir();
	}
	if (dir) {
		out = g_build_filename(dir, name, NULL);
		g_free(dir);
	}
	return out;
}

static void serve_file_fd(int fd, const char *cat, const char *enc_name)
{
	char dec[512];
	char *path;
	struct stat st;
	FILE *fp;
	char hdr[256];
	uint8_t *io;
	int hlen;

	if (!url_decode(enc_name, dec, sizeof(dec))) {
		send_http_text(fd, 400, "Bad Request", "text/plain", "bad");
		return;
	}
	path = resolve_cat_file(cat, dec);
	if (!path) {
		send_http_text(fd, 400, "Bad Request", "text/plain", "bad");
		return;
	}
	if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
		g_free(path);
		send_http_text(fd, 404, "Not Found", "text/plain", "nf");
		return;
	}
	fp = fopen(path, "rb");
	g_free(path);
	if (!fp) {
		send_http_text(fd, 500, "Error", "text/plain", "err");
		return;
	}
	hlen = snprintf(hdr, sizeof(hdr),
			"HTTP/1.1 200 OK\r\n"
			"Content-Type: application/octet-stream\r\n"
			"Content-Length: %llu\r\n"
			"Connection: close\r\n\r\n",
			(unsigned long long)st.st_size);
	send_all_fd(fd, hdr, (size_t)hlen);
	io = g_malloc(65536);
	{
		size_t nr;

		while ((nr = fread(io, 1, 65536, fp)) > 0)
			send_all_fd(fd, io, nr);
	}
	g_free(io);
	fclose(fp);
}

static void extract_pin_hdr(const char *req, char out[32])
{
	const char *p = req;

	out[0] = '\0';
	while (*p) {
		const char *eol = strstr(p, "\r\n");
		size_t len = eol ? (size_t)(eol - p) : strlen(p);

		if (len == 0)
			break;
		if (len > 11 && g_ascii_strncasecmp(p, "X-Lumi-Pin:", 11) == 0) {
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

static void handle_client_fd(int cli, uint32_t peer_ip)
{
	char req[4096];
	size_t total = 0;
	char method[16];
	char uri[1024];
	char got_pin[32] = { 0 };
	char pin_copy[16] = { 0 };
	gint64 now;
	gint64 deadline;
	bool locked = false;
	struct timeval tv = { 2, 0 };

	deadline = g_get_monotonic_time() + SYNC_HDR_DEADLINE_US;
	setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(cli, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	while (total + 1 < sizeof(req)) {
		gint64 cur = g_get_monotonic_time();
		gint64 rem_us;
		struct timeval rtv;
		ssize_t nr;

		if (cur >= deadline)
			return;
		rem_us = deadline - cur;
		if (rem_us < 200000LL)
			rem_us = 200000LL;
		if (rem_us > 2LL * G_USEC_PER_SEC)
			rem_us = 2LL * G_USEC_PER_SEC;
		rtv.tv_sec = rem_us / G_USEC_PER_SEC;
		rtv.tv_usec = rem_us % G_USEC_PER_SEC;
		setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
		nr = recv(cli, req + total, sizeof(req) - 1 - total, 0);
		if (nr <= 0)
			break;
		total += (size_t)nr;
		req[total] = '\0';
		if (strstr(req, "\r\n\r\n") != NULL)
			break;
	}
	if (total == 0 || strstr(req, "\r\n\r\n") == NULL)
		return;
	if (sscanf(req, "%15s %1023s", method, uri) != 2 ||
	    strcmp(method, "GET") != 0) {
		send_http_text(cli, 405, "Method Not Allowed", "text/plain",
			       "GET only");
		return;
	}
	now = g_get_monotonic_time();
	g_mutex_lock(&sync_lock);
	{
		struct ip_state *st = find_or_alloc_ip_locked(peer_ip, now);

		if (st && st->lock_until_us > now)
			locked = true;
		g_snprintf(pin_copy, sizeof(pin_copy), "%s", srv_pin);
	}
	g_mutex_unlock(&sync_lock);
	if (locked) {
		send_http_text(cli, 429, "Too Many Requests", "text/plain",
			       "pin locked");
		return;
	}
	extract_pin_hdr(req, got_pin);
	if (!ct_eq_pin(got_pin, pin_copy)) {
		bool now_locked = false;

		g_mutex_lock(&sync_lock);
		{
			struct ip_state *st = find_or_alloc_ip_locked(
				peer_ip, g_get_monotonic_time());

			if (st) {
				++st->fails;
				st->last_seen_us = g_get_monotonic_time();
				if (st->fails >= SYNC_PIN_LOCK_FAILS) {
					int shift = st->fails -
						    SYNC_PIN_LOCK_FAILS;
					gint64 dur;

					if (shift > 4)
						shift = 4;
					dur = SYNC_PIN_LOCK_US << shift;
					if (dur > SYNC_PIN_LOCK_MAX_US)
						dur = SYNC_PIN_LOCK_MAX_US;
					st->lock_until_us =
						st->last_seen_us + dur;
					now_locked = true;
				}
			}
		}
		g_mutex_unlock(&sync_lock);
		send_http_text(cli, now_locked ? 429 : 403,
			       now_locked ? "Too Many Requests" : "Forbidden",
			       "text/plain",
			       now_locked ? "pin locked" : "bad pin");
		return;
	}
	g_mutex_lock(&sync_lock);
	{
		struct ip_state *st = find_or_alloc_ip_locked(
			peer_ip, g_get_monotonic_time());

		if (st) {
			st->fails = 0;
			st->lock_until_us = 0;
		}
	}
	g_mutex_unlock(&sync_lock);
	if (strcmp(uri, "/api/ping") == 0) {
		send_http_text(cli, 200, "OK", "application/json",
			       "{\"ok\":true,\"app\":\"lumigtk\",\"v\":1}");
	} else if (strcmp(uri, "/api/manifest") == 0) {
		char *json = build_manifest_json();

		send_http_text(cli, 200, "OK", "application/json", json);
		g_free(json);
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
		serve_file_fd(cli, cat, name);
	} else {
		send_http_text(cli, 404, "Not Found", "text/plain", "404");
	}
}

static gpointer client_worker(gpointer p)
{
	struct client_ctx *ctx = p;
	int cli = ctx->fd;
	uint32_t peer_ip = ctx->peer_ip;

	g_free(ctx);
	handle_client_fd(cli, peer_ip);
	close(cli);
	g_mutex_lock(&sync_lock);
	{
		struct ip_state *st = find_or_alloc_ip_locked(
			peer_ip, g_get_monotonic_time());

		if (st && st->active > 0)
			--st->active;
	}
	g_mutex_unlock(&sync_lock);
	g_atomic_int_add(&active_clients, -1);
	return NULL;
}

static gpointer disc_responder_worker(gpointer p)
{
	int ufd = GPOINTER_TO_INT(p);
	const char *hname = g_get_host_name();

	while (g_atomic_int_get(&srv_run)) {
		char buf[128];
		struct sockaddr_in from;
		socklen_t flen = sizeof(from);
		ssize_t nr = recvfrom(ufd, buf, sizeof(buf) - 1, 0,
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

			g_mutex_lock(&sync_lock);
			port = srv_port;
			g_mutex_unlock(&sync_lock);
			if (port > 0) {
				snprintf(reply, sizeof(reply),
					 "LUMISYNC_HERE_V1 %u %s",
					 (unsigned int)port,
					 hname ? hname : "Linux");
				sendto(ufd, reply, strlen(reply), 0,
				       (const struct sockaddr *)&from, flen);
			}
		}
	}
	return NULL;
}

static gpointer server_accept_worker(gpointer p)
{
	int listen_fd = GPOINTER_TO_INT(p);

	while (g_atomic_int_get(&srv_run)) {
		struct sockaddr_in peer;
		socklen_t plen = sizeof(peer);
		int cli = accept(listen_fd, (struct sockaddr *)&peer, &plen);
		struct client_ctx *ctx;
		bool quota_ok = false;

		if (cli < 0)
			break;
		if (peer.sin_family != AF_INET ||
		    !is_private_lan_addr(peer.sin_addr.s_addr)) {
			close(cli);
			continue;
		}
		if (g_atomic_int_add(&active_clients, 1) + 1 >
		    SYNC_MAX_CLIENTS) {
			g_atomic_int_add(&active_clients, -1);
			send_http_text(cli, 503, "Busy", "text/plain", "busy");
			close(cli);
			continue;
		}
		g_mutex_lock(&sync_lock);
		{
			struct ip_state *st = find_or_alloc_ip_locked(
				peer.sin_addr.s_addr, g_get_monotonic_time());

			if (st && st->active < SYNC_MAX_PER_IP) {
				++st->active;
				st->last_seen_us = g_get_monotonic_time();
				quota_ok = true;
			}
		}
		g_mutex_unlock(&sync_lock);
		if (!quota_ok) {
			g_atomic_int_add(&active_clients, -1);
			send_http_text(cli, 429, "Too Many Requests",
				       "text/plain", "too many connections");
			close(cli);
			continue;
		}
		ctx = g_new0(struct client_ctx, 1);
		ctx->fd = cli;
		ctx->peer_ip = peer.sin_addr.s_addr;
		{
			GThread *ct = g_thread_try_new(
				"lumi-sync-cli", client_worker, ctx, NULL);

			if (ct) {
				g_thread_unref(ct);
			} else {
				g_free(ctx);
				g_mutex_lock(&sync_lock);
				{
					struct ip_state *st =
						find_or_alloc_ip_locked(
							peer.sin_addr.s_addr,
							g_get_monotonic_time());

					if (st && st->active > 0)
						--st->active;
				}
				g_mutex_unlock(&sync_lock);
				g_atomic_int_add(&active_clients, -1);
				close(cli);
			}
		}
	}
	return NULL;
}

bool sync_server_start(struct sync_server_info *out_info)
{
	int fd;
	int ufd;
	int yes = 1;
	struct sockaddr_in addr;
	uint16_t port = 0;
	GThread *old_th = NULL;
	GThread *old_dth = NULL;
	int tries;

	g_mutex_lock(&sync_lock);
	if (g_atomic_int_get(&srv_run)) {
		g_mutex_unlock(&sync_lock);
		if (out_info)
			sync_server_status(out_info);
		return true;
	}
	old_th = srv_thread;
	srv_thread = NULL;
	old_dth = disc_thread;
	disc_thread = NULL;
	if (srv_fd >= 0) {
		shutdown(srv_fd, SHUT_RDWR);
		close(srv_fd);
		srv_fd = -1;
	}
	if (disc_fd >= 0) {
		shutdown(disc_fd, SHUT_RDWR);
		close(disc_fd);
		disc_fd = -1;
	}
	g_mutex_unlock(&sync_lock);
	if (old_th)
		g_thread_join(old_th);
	if (old_dth)
		g_thread_join(old_dth);

	g_mutex_lock(&sync_lock);
	if (g_atomic_int_get(&srv_run)) {
		g_mutex_unlock(&sync_lock);
		if (out_info)
			sync_server_status(out_info);
		return true;
	}
	detect_lan_ip(srv_ip, sizeof(srv_ip));
	if (!generate_secure_pin6(srv_pin)) {
		g_mutex_unlock(&sync_lock);
		return false;
	}
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		g_mutex_unlock(&sync_lock);
		return false;
	}
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
	for (tries = 0; tries < 20; ++tries) {
		uint16_t cand = (uint16_t)(SYNC_PORT_BASE +
					   g_random_int_range(0,
							      SYNC_PORT_SPAN));

		memset(&addr, 0, sizeof(addr));
		addr.sin_family = AF_INET;
		if (inet_pton(AF_INET, srv_ip, &addr.sin_addr) != 1)
			addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		addr.sin_port = htons(cand);
		if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
			port = cand;
			break;
		}
	}
	if (port == 0 || listen(fd, 8) != 0) {
		close(fd);
		g_mutex_unlock(&sync_lock);
		return false;
	}
	memset(ip_states, 0, sizeof(ip_states));
	srv_port = port;
	srv_fd = fd;
	g_atomic_int_set(&srv_run, 1);
	srv_thread = g_thread_try_new("lumi-sync-srv", server_accept_worker,
				      GINT_TO_POINTER(fd), NULL);
	if (!srv_thread) {
		g_atomic_int_set(&srv_run, 0);
		close(srv_fd);
		srv_fd = -1;
		g_mutex_unlock(&sync_lock);
		return false;
	}

	ufd = socket(AF_INET, SOCK_DGRAM, 0);
	if (ufd >= 0) {
		struct sockaddr_in uaddr;

		setsockopt(ufd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
		memset(&uaddr, 0, sizeof(uaddr));
		uaddr.sin_family = AF_INET;
		uaddr.sin_addr.s_addr = htonl(INADDR_ANY);
		uaddr.sin_port = htons(SYNC_DISC_PORT);
		if (bind(ufd, (struct sockaddr *)&uaddr, sizeof(uaddr)) == 0) {
			disc_fd = ufd;
			disc_thread = g_thread_try_new(
				"lumi-sync-disc", disc_responder_worker,
				GINT_TO_POINTER(ufd), NULL);
			if (!disc_thread) {
				close(disc_fd);
				disc_fd = -1;
			}
		} else {
			close(ufd);
		}
	}
	g_mutex_unlock(&sync_lock);
	if (out_info)
		sync_server_status(out_info);
	return true;
}

void sync_server_stop(void)
{
	GThread *th;
	GThread *dth;

	g_mutex_lock(&sync_lock);
	g_atomic_int_set(&srv_run, 0);
	if (srv_fd >= 0) {
		shutdown(srv_fd, SHUT_RDWR);
		close(srv_fd);
		srv_fd = -1;
	}
	if (disc_fd >= 0) {
		shutdown(disc_fd, SHUT_RDWR);
		close(disc_fd);
		disc_fd = -1;
	}
	th = srv_thread;
	srv_thread = NULL;
	dth = disc_thread;
	disc_thread = NULL;
	srv_port = 0;
	srv_pin[0] = '\0';
	g_mutex_unlock(&sync_lock);
	if (th)
		g_thread_join(th);
	if (dth)
		g_thread_join(dth);
}

int sync_discover_peers(struct sync_peer *out_peers, int max_peers,
			int wait_ms)
{
	int fd;
	int bcast = 1;
	struct sockaddr_in dst;
	int count = 0;
	gint64 deadline;
	char my_ip[64] = { 0 };
	uint16_t my_port = 0;

	if (!out_peers || max_peers <= 0)
		return 0;
	if (max_peers > SYNC_MAX_PEERS)
		max_peers = SYNC_MAX_PEERS;
	if (wait_ms < 200)
		wait_ms = 200;
	if (wait_ms > 2000)
		wait_ms = 2000;

	g_mutex_lock(&sync_lock);
	g_snprintf(my_ip, sizeof(my_ip), "%s", srv_ip);
	my_port = srv_port;
	g_mutex_unlock(&sync_lock);

	fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0)
		return 0;
	setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &bcast, sizeof(bcast));
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_port = htons(SYNC_DISC_PORT);
	dst.sin_addr.s_addr = INADDR_BROADCAST;
	sendto(fd, SYNC_DISC_REQ, strlen(SYNC_DISC_REQ), 0,
	       (const struct sockaddr *)&dst, sizeof(dst));

	deadline = g_get_monotonic_time() + (gint64)wait_ms * 1000LL;
	while (count < max_peers) {
		gint64 now = g_get_monotonic_time();
		fd_set rfds;
		struct timeval tv;
		int sr;

		if (now >= deadline)
			break;
		FD_ZERO(&rfds);
		FD_SET(fd, &rfds);
		tv.tv_sec = 0;
		tv.tv_usec = (suseconds_t)((deadline - now) > 200000LL
					   ? 200000LL : (deadline - now));
		sr = select(fd + 1, &rfds, NULL, NULL, &tv);
		if (sr <= 0)
			continue;
		{
			char rbuf[256];
			struct sockaddr_in from;
			socklen_t flen = sizeof(from);
			ssize_t nr = recvfrom(fd, rbuf, sizeof(rbuf) - 1, 0,
					      (struct sockaddr *)&from, &flen);
			char ip[64];
			unsigned int port = 0;
			char name[64] = "LumiGTK";
			char ep[128];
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
			g_snprintf(ep, sizeof(ep), "%s:%u", ip, port);
			for (i = 0; i < count; ++i) {
				if (strcmp(out_peers[i].endpoint, ep) == 0) {
					dup = true;
					break;
				}
			}
			if (!dup) {
				g_snprintf(out_peers[count].endpoint,
					   sizeof(out_peers[count].endpoint),
					   "%s", ep);
				g_snprintf(out_peers[count].name,
					   sizeof(out_peers[count].name),
					   "%s", name);
				out_peers[count].port = (uint16_t)port;
				++count;
			}
		}
	}
	close(fd);
	return count;
}

void sync_server_status(struct sync_server_info *out_info)
{
	if (!out_info)
		return;
	memset(out_info, 0, sizeof(*out_info));
	g_mutex_lock(&sync_lock);
	out_info->running = g_atomic_int_get(&srv_run) != 0;
	out_info->port = srv_port;
	g_snprintf(out_info->ip, sizeof(out_info->ip), "%s", srv_ip);
	g_snprintf(out_info->pin, sizeof(out_info->pin), "%s", srv_pin);
	if (out_info->running)
		g_snprintf(out_info->endpoint, sizeof(out_info->endpoint),
			   "%s:%u", srv_ip, (unsigned int)srv_port);
	g_mutex_unlock(&sync_lock);
}

/* ---------- 局域网客户端增量拉取 ---------- */

static bool parse_content_length_hdr(const char *hbuf, const char *hend,
				     uint64_t *out_len)
{
	const char *p = hbuf;

	*out_len = 0;
	while (p < hend) {
		const char *eol = strstr(p, "\r\n");
		size_t len = (eol && eol < hend) ? (size_t)(eol - p)
						 : (size_t)(hend - p);

		if (len > 15 && g_ascii_strncasecmp(p, "Content-Length:",
						    15) == 0) {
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
		if (!eol || eol >= hend)
			break;
		p = eol + 2;
	}
	return false;
}

static bool http_get_lan(const char *host, uint16_t port, const char *pin,
			 const char *path, const char *dst_file,
			 bool verify_image, char **out_mem)
{
	int fd;
	struct sockaddr_in addr;
	struct timeval tv = { 15, 0 };
	char req[1024];
	char hbuf[4096];
	size_t hused = 0;
	char *bstart = NULL;
	int status = 0;
	uint64_t expect_len = 0;
	bool has_cl = false;
	FILE *fp = NULL;
	char *tmp = NULL;
	GString *mem = NULL;
	bool ok = false;

	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return false;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	if (inet_pton(AF_INET, host, &addr.sin_addr) != 1 ||
	    connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0)
		goto cleanup;

	snprintf(req, sizeof(req),
		 "GET %s HTTP/1.1\r\n"
		 "Host: %s:%u\r\n"
		 "X-Lumi-Pin: %s\r\n"
		 "Connection: close\r\n\r\n",
		 path, host, (unsigned int)port, pin);
	send_all_fd(fd, req, strlen(req));

	while (hused + 1 < sizeof(hbuf)) {
		ssize_t nr = recv(fd, hbuf + hused, sizeof(hbuf) - 1 - hused, 0);

		if (nr <= 0)
			break;
		hused += (size_t)nr;
		hbuf[hused] = '\0';
		bstart = strstr(hbuf, "\r\n\r\n");
		if (bstart)
			break;
	}
	if (!bstart || sscanf(hbuf, "HTTP/%*d.%*d %d", &status) != 1 ||
	    status != 200)
		goto cleanup;
	has_cl = parse_content_length_hdr(hbuf, bstart, &expect_len);
	if (dst_file && (!has_cl || expect_len > SYNC_MAX_FILE_BYTES))
		goto cleanup;
	bstart += 4;

	if (dst_file) {
		tmp = g_strdup_printf("%s.sync_tmp", dst_file);
		fp = fopen(tmp, "wb");
		if (!fp)
			goto cleanup;
	} else {
		mem = g_string_new("");
	}

	{
		size_t flen = (size_t)((hbuf + hused) - bstart);
		uint64_t written = 0;
		char *chunk = g_malloc(16384);

		if (flen > 0) {
			if (fp) {
				if (flen > SYNC_MAX_FILE_BYTES ||
				    fwrite(bstart, 1, flen, fp) != flen) {
					g_free(chunk);
					goto cleanup;
				}
				written += flen;
			} else {
				g_string_append_len(mem, bstart, (gssize)flen);
			}
		}
		for (;;) {
			ssize_t nr = recv(fd, chunk, 16384, 0);

			if (nr < 0) {
				g_free(chunk);
				goto cleanup;
			}
			if (nr == 0)
				break;
			if (fp) {
				if (written + (uint64_t)nr >
				    SYNC_MAX_FILE_BYTES ||
				    fwrite(chunk, 1, (size_t)nr, fp) !=
				    (size_t)nr) {
					g_free(chunk);
					goto cleanup;
				}
				written += (uint64_t)nr;
			} else if (mem->len + (size_t)nr < 4U * 1024U * 1024U) {
				g_string_append_len(mem, chunk, nr);
			}
		}
		g_free(chunk);
		if (fp && written != expect_len)
			goto cleanup;
		if (!fp && has_cl && (uint64_t)mem->len != expect_len)
			goto cleanup;
	}
	if (fp) {
		if (!ferror(fp) && fflush(fp) == 0 && fclose(fp) == 0) {
			fp = NULL;
			if (!verify_image || is_safe_image_file(tmp))
				ok = move_or_copy_replace(tmp, dst_file);
			if (!ok)
				g_unlink(tmp);
		}
	} else {
		if (out_mem)
			*out_mem = g_string_free(mem, FALSE);
		else
			g_string_free(mem, TRUE);
		mem = NULL;
		ok = true;
	}

cleanup:
	if (fp) {
		fclose(fp);
		g_unlink(tmp);
	}
	g_free(tmp);
	if (mem)
		g_string_free(mem, TRUE);
	close(fd);
	return ok;
}

static int pull_category(const struct pull_job *job, const char *json,
			 const char *cat)
{
	char key[32];
	const char *p;
	int added = 0;
	bool is_cover = strcmp(cat, "covers") == 0;

	g_snprintf(key, sizeof(key), "\"%s\":[", cat);
	p = strstr(json, key);
	if (!p)
		return 0;
	p += strlen(key);

	/* 字符串与转义感知遍历 JSON 数组，曲名含 ']' 不会截断清单 */
	while (*p) {
		GString *name = NULL;
		char *dst;

		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ||
		       *p == ',')
			++p;
		if (*p == ']' || *p == '\0')
			break;
		if (*p != '"')
			break;
		++p;
		name = g_string_sized_new(64);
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
					gunichar cp = (gunichar)strtoul(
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
						gunichar lo = (gunichar)strtoul(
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
					if (cp < 0xD800U || cp > 0xDFFFU)
						g_string_append_unichar(name,
									cp);
					continue;
				}
				g_string_append_c(name, *p++);
			} else {
				g_string_append_c(name, *p++);
			}
		}
		if (*p == '"')
			++p;
		if (name->len > 0 && name->len < 512) {
			dst = resolve_cat_file(cat, name->str);
			if (dst && !g_file_test(dst, G_FILE_TEST_EXISTS)) {
				char enc[1024];
				char req[1200];

				url_encode(name->str, enc, sizeof(enc));
				g_snprintf(req, sizeof(req),
					   "/api/file?cat=%s&name=%s",
					   cat, enc);
				if (http_get_lan(job->host, job->port,
						 job->pin, req, dst,
						 is_cover, NULL))
					++added;
			}
			g_free(dst);
		}
		g_string_free(name, TRUE);
	}
	return added;
}

static gboolean pull_done_idle(gpointer p)
{
	struct pull_job *job = p;

	if (job->cb)
		job->cb(job->ok, job->audio_added, job->covers_added,
			job->lyrics_added, job->message, job->data);
	g_free(job);
	return G_SOURCE_REMOVE;
}

static int merge_remote_favorites_tsv(const char *tsv)
{
	struct favorites_store fav = { 0 };
	gchar **lines;
	guint i;
	int added = 0;

	if (!tsv || !*tsv)
		return 0;
	favorites_load(&fav);
	lines = g_strsplit(tsv, "\n", -1);
	for (i = 0; lines[i]; ++i) {
		char *p = lines[i];

		if (i == 0 && (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
			p += 3;
		p = g_strstrip(p);
		if (!*p || *p == '#')
			continue;
		if (is_safe_basename(p) && !favorites_contains(&fav, p)) {
			favorites_toggle(&fav, p);
			++added;
		}
	}
	g_strfreev(lines);
	favorites_free(&fav);
	return added;
}

static int merge_remote_playlists_tsv(const char *tsv)
{
	struct playlist_store st = { 0 };
	GHashTable *id_to_name;
	gchar **lines;
	char *cur_name = NULL;
	guint i;
	int added = 0;

	if (!tsv || !*tsv)
		return 0;
	playlists_load(&st);
	id_to_name = g_hash_table_new_full(g_str_hash, g_str_equal,
					   g_free, g_free);
	lines = g_strsplit(tsv, "\n", -1);
	for (i = 0; lines[i]; ++i) {
		char *p = lines[i];

		if (i == 0 && (unsigned char)p[0] == 0xEF &&
		    (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
			p += 3;
		p = g_strstrip(p);
		if (!*p || *p == '#')
			continue;
		if (p[0] == 'P' && p[1] == '\t') {
			gchar **cols = g_strsplit(p + 2, "\t", 3);

			if (g_strv_length(cols) >= 2 && cols[0][0] &&
			    cols[1][0]) {
				int found = -1;
				guint k;

				g_free(cur_name);
				cur_name = g_strdup(cols[1]);
				g_hash_table_replace(id_to_name,
						     g_strdup(cols[0]),
						     g_strdup(cols[1]));
				for (k = 0; st.items && k < st.items->len; ++k) {
					struct playlist_item *it =
						g_ptr_array_index(st.items, k);

					if (g_ascii_strcasecmp(it->name,
							       cols[1]) == 0) {
						found = (int)k;
						break;
					}
				}
				if (found < 0)
					playlists_create(&st, cols[1]);
			}
			g_strfreev(cols);
		} else if (p[0] == 'T' && p[1] == '\t') {
			gchar **cols = g_strsplit(p + 2, "\t", 2);
			const char *tname = NULL;
			const char *track = NULL;

			if (g_strv_length(cols) == 2 && cols[0][0] &&
			    cols[1][0]) {
				tname = g_hash_table_lookup(id_to_name,
							    cols[0]);
				track = cols[1];
			} else if (g_strv_length(cols) == 1 && cols[0][0] &&
				   cur_name) {
				tname = cur_name;
				track = cols[0];
			}
			if (tname && track && is_safe_basename(track)) {
				guint k;

				for (k = 0; st.items && k < st.items->len; ++k) {
					struct playlist_item *it =
						g_ptr_array_index(st.items, k);

					if (g_ascii_strcasecmp(it->name,
							       tname) == 0) {
						if (playlists_add_track(
							    &st, (int)k,
							    track) == 1)
							++added;
						break;
					}
				}
			}
			g_strfreev(cols);
		}
	}
	g_free(cur_name);
	g_strfreev(lines);
	g_hash_table_unref(id_to_name);
	playlists_free(&st);
	return added;
}

static gpointer pull_worker(gpointer p)
{
	struct pull_job *job = p;
	char *manifest = NULL;
	char *tags = NULL;
	char *fav = NULL;
	char *pl = NULL;

	if (!http_get_lan(job->host, job->port, job->pin,
			  "/api/manifest", NULL, false, &manifest) ||
	    !manifest) {
		job->ok = false;
		g_snprintf(job->message, sizeof(job->message),
			   "连接局域网设备失败（请核对 IP:端口 与 6 位配对码）");
	} else {
		int fav_added = 0;
		int pl_added = 0;

		job->audio_added = pull_category(job, manifest, "audio");
		job->covers_added = pull_category(job, manifest, "covers");
		job->lyrics_added = pull_category(job, manifest, "lyrics");
		if (http_get_lan(job->host, job->port, job->pin,
				 "/api/file?cat=meta&name=tags.tsv",
				 NULL, false, &tags) && tags)
			meta_merge_tags_tsv(tags);
		if (http_get_lan(job->host, job->port, job->pin,
				 "/api/file?cat=meta&name=favorites.tsv",
				 NULL, false, &fav) && fav)
			fav_added = merge_remote_favorites_tsv(fav);
		if (http_get_lan(job->host, job->port, job->pin,
				 "/api/file?cat=meta&name=playlists.tsv",
				 NULL, false, &pl) && pl)
			pl_added = merge_remote_playlists_tsv(pl);
		{
			char *cov = NULL;

			if (http_get_lan(job->host, job->port, job->pin,
					 "/api/file?cat=meta&name=covers.tsv",
					 NULL, false, &cov) && cov)
				covers_merge_tsv(cov);
			g_free(cov);
		}
		job->ok = true;
		g_snprintf(job->message, sizeof(job->message),
			   "局域网同步完成：+%d 曲目、+%d 封面、+%d 歌词、+%d 收藏、+%d 歌单条目",
			   job->audio_added, job->covers_added,
			   job->lyrics_added, fav_added, pl_added);
	}
	g_free(pl);
	g_free(fav);
	g_free(tags);
	g_free(manifest);
	g_idle_add(pull_done_idle, job);
	return NULL;
}

bool sync_pull_async(const char *host_port, const char *pin,
		     sync_pull_done_fn cb, void *data)
{
	struct pull_job *job;
	const char *p = host_port;
	const char *colon;
	unsigned long pv;
	GThread *th;

	if (!p || !is_valid_pin6_digits(pin))
		return false;
	while (*p == ' ' || *p == '\t')
		++p;
	if (strncmp(p, "http://", 7) == 0)
		p += 7;
	else if (strncmp(p, "lumisync://", 11) == 0)
		p += 11;
	colon = strchr(p, ':');
	if (!colon || colon == p || (size_t)(colon - p) >= 120)
		return false;
	pv = strtoul(colon + 1, NULL, 10);
	if (pv == 0 || pv > 65535)
		return false;

	job = g_new0(struct pull_job, 1);
	memcpy(job->host, p, (size_t)(colon - p));
	job->host[colon - p] = '\0';
	if (!is_private_lan_ipv4(job->host)) {
		g_free(job);
		return false;
	}
	job->port = (uint16_t)pv;
	g_snprintf(job->pin, sizeof(job->pin), "%s", pin);
	job->cb = cb;
	job->data = data;
	th = g_thread_try_new("lumi-sync-pull", pull_worker, job, NULL);
	if (!th) {
		g_free(job);
		return false;
	}
	g_thread_unref(th);
	return true;
}
