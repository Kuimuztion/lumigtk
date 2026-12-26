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
#include "meta.h"
#include "sync.h"

#define SYNC_PORT_BASE		38500
#define SYNC_PORT_SPAN		500
#define SYNC_MAX_FILE_BYTES	(256ULL * 1024ULL * 1024ULL)
#define SYNC_PIN_LOCK_FAILS	5
#define SYNC_PIN_STOP_FAILS	10
#define SYNC_PIN_LOCK_US	(30LL * G_USEC_PER_SEC)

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
static int srv_fd = -1;
static GThread *srv_thread;
static uint16_t srv_port;
static char srv_ip[64];
static char srv_pin[16];
static int pin_fail_streak;
static gint64 pin_lock_until_us;

static void generate_secure_pin6(char out[16])
{
	uint32_t rnd = 0;
	FILE *fp = fopen("/dev/urandom", "rb");
	bool got = false;

	if (fp) {
		got = fread(&rnd, 1, sizeof(rnd), fp) == sizeof(rnd);
		fclose(fp);
	}
	if (!got)
		rnd = g_random_int();
	g_snprintf(out, 16, "%06u", (unsigned int)(rnd % 1000000U));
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

	while (*src && o + 1 < cap) {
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
		",\"meta\":[\"tags.tsv\",\"playlists.tsv\",\"favorites.tsv\"]}");
	return g_string_free(out, FALSE);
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
		dir = covers_dir();
	} else if (strcmp(cat, "lyrics") == 0) {
		dir = lyrics_dir();
	} else if (strcmp(cat, "meta") == 0) {
		if (strcmp(name, "tags.tsv") == 0 ||
		    strcmp(name, "playlists.tsv") == 0 ||
		    strcmp(name, "favorites.tsv") == 0)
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

static void handle_client_fd(int cli)
{
	char req[4096];
	size_t total = 0;
	char method[16];
	char uri[1024];
	char got_pin[32] = { 0 };
	char pin_copy[16] = { 0 };
	gint64 now;
	bool locked = false;
	bool auto_stop = false;
	struct timeval tv = { 5, 0 };

	setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(cli, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	while (total + 1 < sizeof(req)) {
		ssize_t nr = recv(cli, req + total, sizeof(req) - 1 - total, 0);

		if (nr <= 0)
			break;
		total += (size_t)nr;
		req[total] = '\0';
		if (strstr(req, "\r\n\r\n") != NULL)
			break;
	}
	if (total == 0)
		return;
	if (sscanf(req, "%15s %1023s", method, uri) != 2 ||
	    strcmp(method, "GET") != 0) {
		send_http_text(cli, 405, "Method Not Allowed", "text/plain",
			       "GET only");
		return;
	}
	now = g_get_monotonic_time();
	g_mutex_lock(&sync_lock);
	if (pin_lock_until_us > now)
		locked = true;
	g_snprintf(pin_copy, sizeof(pin_copy), "%s", srv_pin);
	g_mutex_unlock(&sync_lock);
	if (locked) {
		send_http_text(cli, 429, "Too Many Requests", "text/plain",
			       "pin locked");
		return;
	}
	extract_pin_hdr(req, got_pin);
	if (!ct_eq_pin(got_pin, pin_copy)) {
		g_mutex_lock(&sync_lock);
		++pin_fail_streak;
		if (pin_fail_streak >= SYNC_PIN_STOP_FAILS) {
			g_atomic_int_set(&srv_run, 0);
			srv_pin[0] = '\0';
			auto_stop = true;
		} else if (pin_fail_streak >= SYNC_PIN_LOCK_FAILS) {
			pin_lock_until_us = g_get_monotonic_time() +
					    SYNC_PIN_LOCK_US;
		}
		g_mutex_unlock(&sync_lock);
		send_http_text(cli, 403, "Forbidden", "text/plain",
			       auto_stop ? "service stopped" : "bad pin");
		if (auto_stop && srv_fd >= 0)
			shutdown(srv_fd, SHUT_RDWR);
		return;
	}
	g_mutex_lock(&sync_lock);
	pin_fail_streak = 0;
	pin_lock_until_us = 0;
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

static gpointer server_accept_worker(gpointer unused)
{
	(void)unused;
	while (g_atomic_int_get(&srv_run)) {
		int cli = accept(srv_fd, NULL, NULL);

		if (cli < 0)
			break;
		handle_client_fd(cli);
		close(cli);
	}
	return NULL;
}

bool sync_server_start(struct sync_server_info *out_info)
{
	int fd;
	int yes = 1;
	struct sockaddr_in addr;
	uint16_t port = 0;
	int tries;

	g_mutex_lock(&sync_lock);
	if (g_atomic_int_get(&srv_run)) {
		g_mutex_unlock(&sync_lock);
		if (out_info)
			sync_server_status(out_info);
		return true;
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
		addr.sin_addr.s_addr = htonl(INADDR_ANY);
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
	detect_lan_ip(srv_ip, sizeof(srv_ip));
	generate_secure_pin6(srv_pin);
	pin_fail_streak = 0;
	pin_lock_until_us = 0;
	srv_port = port;
	srv_fd = fd;
	g_atomic_int_set(&srv_run, 1);
	srv_thread = g_thread_try_new("lumi-sync-srv", server_accept_worker,
				      NULL, NULL);
	if (!srv_thread) {
		g_atomic_int_set(&srv_run, 0);
		close(srv_fd);
		srv_fd = -1;
		g_mutex_unlock(&sync_lock);
		return false;
	}
	g_mutex_unlock(&sync_lock);
	if (out_info)
		sync_server_status(out_info);
	return true;
}

void sync_server_stop(void)
{
	GThread *th;

	g_mutex_lock(&sync_lock);
	g_atomic_int_set(&srv_run, 0);
	if (srv_fd >= 0) {
		shutdown(srv_fd, SHUT_RDWR);
		close(srv_fd);
		srv_fd = -1;
	}
	th = srv_thread;
	srv_thread = NULL;
	srv_port = 0;
	srv_pin[0] = '\0';
	g_mutex_unlock(&sync_lock);
	if (th)
		g_thread_join(th);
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

static bool http_get_lan(const char *host, uint16_t port, const char *pin,
			 const char *path, const char *dst_file, char **out_mem)
{
	int fd;
	struct sockaddr_in addr;
	struct timeval tv = { 15, 0 };
	char req[1024];
	char hbuf[4096];
	size_t hused = 0;
	char *bstart = NULL;
	int status = 0;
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

			if (nr <= 0)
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
	}
	if (fp) {
		if (!ferror(fp) && fflush(fp) == 0 && fclose(fp) == 0) {
			fp = NULL;
			ok = move_or_copy_replace(tmp, dst_file);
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
	const char *end;
	int added = 0;

	g_snprintf(key, sizeof(key), "\"%s\":[", cat);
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
		char *dst;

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
		dst = resolve_cat_file(cat, name);
		if (dst && !g_file_test(dst, G_FILE_TEST_EXISTS)) {
			char enc[1024];
			char req[1200];

			url_encode(name, enc, sizeof(enc));
			g_snprintf(req, sizeof(req),
				   "/api/file?cat=%s&name=%s", cat, enc);
			if (http_get_lan(job->host, job->port, job->pin,
					 req, dst, NULL))
				++added;
		}
		g_free(dst);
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

static gpointer pull_worker(gpointer p)
{
	struct pull_job *job = p;
	char *manifest = NULL;
	char *tags = NULL;

	if (!http_get_lan(job->host, job->port, job->pin,
			  "/api/manifest", NULL, &manifest) || !manifest) {
		job->ok = false;
		g_snprintf(job->message, sizeof(job->message),
			   "连接局域网设备失败（请核对 IP:端口 与 6 位配对码）");
	} else {
		job->audio_added = pull_category(job, manifest, "audio");
		job->covers_added = pull_category(job, manifest, "covers");
		job->lyrics_added = pull_category(job, manifest, "lyrics");
		if (http_get_lan(job->host, job->port, job->pin,
				 "/api/file?cat=meta&name=tags.tsv",
				 NULL, &tags) && tags)
			meta_merge_tags_tsv(tags);
		job->ok = true;
		g_snprintf(job->message, sizeof(job->message),
			   "局域网同步完成：新增 %d 首曲目、%d 张封面、%d 份歌词",
			   job->audio_added, job->covers_added,
			   job->lyrics_added);
	}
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

	if (!p || !pin || strlen(pin) != 6)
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
