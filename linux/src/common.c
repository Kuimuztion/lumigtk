/* SPDX-License-Identifier: GPL-3.0-only */
#include <arpa/inet.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "common.h"

/* Windows 保留设备名（跨平台安全命名） */
static const char *const win_reserved_names[] = {
	"CON", "PRN", "AUX", "NUL",
	"COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
	"LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
	NULL,
};

static const char *const audio_exts[] = {
	".flac", ".m4a", ".mp3", ".ogg", ".opus", ".wav", ".aac", NULL,
};

static GMutex active_proc_lock;
static GSubprocess *active_proc;
static bool active_cancel_req;

static char *ensure_subdir(const char *root, const char *sub)
{
	char *dir = sub ? g_build_filename(root, APP_NAME, sub, NULL)
			: g_build_filename(root, APP_NAME, NULL);

	g_mkdir_with_parents(dir, 0700);
	g_chmod(dir, 0700);
	return dir;
}

char *config_dir(void)
{
	return ensure_subdir(g_get_user_config_dir(), NULL);
}

char *audio_dir(void)
{
	return ensure_subdir(g_get_user_config_dir(), "audio");
}

char *covers_dir(void)
{
	return ensure_subdir(g_get_user_config_dir(), "covers");
}

char *lyrics_dir(void)
{
	return ensure_subdir(g_get_user_config_dir(), "lyrics");
}

char *playlists_dir(void)
{
	return ensure_subdir(g_get_user_config_dir(), "playlists");
}

char *tmp_root_dir(void)
{
	/* 存放于用户私有缓存目录（0700），杜绝公共 /tmp 多用户符号链接劫持 */
	return ensure_subdir(g_get_user_cache_dir(), "tmp");
}

char *tmp_video_dir(void)
{
	char *root = tmp_root_dir();
	char *dir = g_build_filename(root, "video", NULL);

	g_mkdir_with_parents(dir, 0700);
	g_chmod(dir, 0700);
	g_free(root);
	return dir;
}

char *tmp_work_dir(void)
{
	char *root = tmp_root_dir();
	char *dir = g_build_filename(root, "work", NULL);

	g_mkdir_with_parents(dir, 0700);
	g_chmod(dir, 0700);
	g_free(root);
	return dir;
}

char *cookies_target_path(void)
{
	char *dir = config_dir();
	char *path = g_build_filename(dir, "cookies.txt", NULL);

	g_free(dir);
	return path;
}

char *cookies_path(void)
{
	char *path = cookies_target_path();

	if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
		return path;
	g_free(path);
	return NULL;
}

bool is_safe_basename(const char *name)
{
	const unsigned char *p;

	if (!name || !*name)
		return false;
	if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		return false;
	for (p = (const unsigned char *)name; *p; ++p) {
		if (*p < 0x20 || *p == '/' || *p == '\\')
			return false;
	}
	return true;
}

bool read_file_bounded(const char *path, size_t max_bytes,
		       char **out_buf, size_t *out_len)
{
	GStatBuf st;
	char *data = NULL;
	gsize len = 0;

	if (!path || !out_buf || max_bytes == 0)
		return false;
	*out_buf = NULL;
	if (out_len)
		*out_len = 0;
	if (g_stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return false;
	if (st.st_size < 0 || (uint64_t)st.st_size > (uint64_t)max_bytes)
		return false;
	if (!g_file_get_contents(path, &data, &len, NULL))
		return false;
	if (len > max_bytes) {
		g_free(data);
		return false;
	}
	*out_buf = data;
	if (out_len)
		*out_len = (size_t)len;
	return true;
}

bool move_or_copy_replace(const char *src_path, const char *dst_path)
{
	char *tmp;
	GFile *sf;
	GFile *tf;
	bool ok;

	if (!src_path || !dst_path)
		return false;
	if (g_rename(src_path, dst_path) == 0)
		return true;
	/* 跨挂载点（如 tmpfs -> ext4 触发 EXDEV）时先复制到目标同目录临时文件再原子替换 */
	tmp = g_strdup_printf("%s.lumi_tmp.%08x", dst_path, g_random_int());
	sf = g_file_new_for_path(src_path);
	tf = g_file_new_for_path(tmp);
	ok = g_file_copy(sf, tf, G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS,
			 NULL, NULL, NULL, NULL);
	g_object_unref(tf);
	g_object_unref(sf);
	if (ok && g_rename(tmp, dst_path) == 0) {
		g_unlink(src_path);
		g_free(tmp);
		return true;
	}
	g_unlink(tmp);
	g_free(tmp);
	return false;
}

bool is_supported_audio(const char *name)
{
	const char *dot;
	size_t i;

	if (!name || !*name)
		return false;
	dot = strrchr(name, '.');
	if (!dot || dot == name)
		return false;
	for (i = 0; audio_exts[i]; ++i) {
		if (g_ascii_strcasecmp(dot, audio_exts[i]) == 0)
			return true;
	}
	return false;
}

static bool is_win_reserved(const char *name)
{
	const char *dot = strchr(name, '.');
	size_t base_len = dot ? (size_t)(dot - name) : strlen(name);
	size_t i;

	for (i = 0; win_reserved_names[i]; ++i) {
		size_t rlen = strlen(win_reserved_names[i]);

		if (base_len == rlen &&
		    g_ascii_strncasecmp(name, win_reserved_names[i], rlen) == 0)
			return true;
	}
	return false;
}

char *sanitize_filename(const char *name)
{
	char *s;
	char *p;
	size_t len;

	if (!name)
		return g_strdup("");
	s = g_strdup(name);
	for (p = s; *p; ++p) {
		unsigned char c = (unsigned char)*p;

		if (c < 0x20 || strchr("<>:\"/\\|?*", c) != NULL)
			*p = '_';
	}
	g_strstrip(s);
	while (*s == '.' || *s == '-')
		memmove(s, s + 1, strlen(s));
	len = strlen(s);
	while (len > 0 && (s[len - 1] == '.' || s[len - 1] == ' '))
		s[--len] = '\0';
	/* 限制文件名长度防止超出 EXT4/NTFS 255 字节上限 */
	if (len > 180) {
		size_t cut = 180;

		while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80)
			--cut;
		s[cut] = '\0';
	}
	if (*s && is_win_reserved(s)) {
		char *safe = g_strdup_printf("_%s", s);

		g_free(s);
		return safe;
	}
	return s;
}

double parse_trim_seconds(const char *text)
{
	char *s;
	double a = 0.0;
	double b = 0.0;
	double c = 0.0;
	double res = -1.0;

	if (!text)
		return -1.0;
	s = g_strstrip(g_strdup(text));
	if (!*s) {
		g_free(s);
		return -1.0;
	}
	if (sscanf(s, "%lf:%lf:%lf", &a, &b, &c) == 3 &&
	    a >= 0.0 && b >= 0.0 && c >= 0.0) {
		res = a * 3600.0 + b * 60.0 + c;
	} else if (sscanf(s, "%lf:%lf", &a, &b) == 2 &&
		   a >= 0.0 && b >= 0.0) {
		res = a * 60.0 + b;
	} else {
		char *end = NULL;
		double v = g_ascii_strtod(s, &end);

		if (end && end != s && *end == '\0' && v >= 0.0)
			res = v;
	}
	g_free(s);
	return res;
}

bool atomic_write_file(const char *path, const char *data, size_t len)
{
	char *tmp;
	bool ok;

	if (!path || !data)
		return false;
	tmp = g_strdup_printf("%s.tmp.%08x", path, g_random_int());
	ok = g_file_set_contents(tmp, data, (gssize)len, NULL);
	if (ok && g_rename(tmp, path) != 0) {
		g_unlink(tmp);
		ok = false;
	}
	g_free(tmp);
	return ok;
}

uint64_t dir_total_bytes(const char *dir)
{
	GDir *d;
	const char *name;
	uint64_t sum = 0;

	if (!dir || !g_file_test(dir, G_FILE_TEST_IS_DIR))
		return 0;
	d = g_dir_open(dir, 0, NULL);
	if (!d)
		return 0;
	while ((name = g_dir_read_name(d))) {
		char *p = g_build_filename(dir, name, NULL);
		GStatBuf st;

		if (g_lstat(p, &st) == 0) {
			if (S_ISDIR(st.st_mode))
				sum += dir_total_bytes(p);
			else if (S_ISREG(st.st_mode))
				sum += (uint64_t)st.st_size;
		}
		g_free(p);
	}
	g_dir_close(d);
	return sum;
}

static uint64_t purge_dir_contents(const char *dir)
{
	GDir *d;
	const char *name;
	uint64_t freed = 0;

	d = g_dir_open(dir, 0, NULL);
	if (!d)
		return 0;
	while ((name = g_dir_read_name(d))) {
		char *p = g_build_filename(dir, name, NULL);
		GStatBuf st;

		if (g_lstat(p, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				freed += purge_dir_contents(p);
				g_rmdir(p);
			} else if (g_unlink(p) == 0 && S_ISREG(st.st_mode)) {
				freed += (uint64_t)st.st_size;
			}
		}
		g_free(p);
	}
	g_dir_close(d);
	return freed;
}

static bool is_leftover_tmp_name(const char *name)
{
	size_t len;

	if (!name || !*name)
		return false;
	len = strlen(name);
	if (len >= 4 && g_ascii_strcasecmp(name + len - 4, ".tmp") == 0)
		return true;
	return strstr(name, ".tmp.") != NULL ||
	       strstr(name, ".lumi_tmp.") != NULL;
}

static uint64_t scan_dir_tmp_files(const char *dir, bool remove_files)
{
	GDir *d;
	const char *name;
	uint64_t total = 0;

	if (!dir || !g_file_test(dir, G_FILE_TEST_IS_DIR))
		return 0;
	d = g_dir_open(dir, 0, NULL);
	if (!d)
		return 0;
	while ((name = g_dir_read_name(d))) {
		char *p;
		GStatBuf st;

		if (!is_leftover_tmp_name(name))
			continue;
		p = g_build_filename(dir, name, NULL);
		if (g_lstat(p, &st) == 0 && S_ISREG(st.st_mode)) {
			if (!remove_files || g_unlink(p) == 0)
				total += (uint64_t)st.st_size;
		}
		g_free(p);
	}
	g_dir_close(d);
	return total;
}

uint64_t temp_cache_bytes(void)
{
	char *root = tmp_root_dir();
	char *cdir = config_dir();
	char *adir = audio_dir();
	char *ldir = lyrics_dir();
	uint64_t total = dir_total_bytes(root) +
			 scan_dir_tmp_files(cdir, false) +
			 scan_dir_tmp_files(adir, false) +
			 scan_dir_tmp_files(ldir, false);

	g_free(ldir);
	g_free(adir);
	g_free(cdir);
	g_free(root);
	return total;
}

uint64_t clear_temp_cache(void)
{
	char *root = tmp_root_dir();
	char *cdir = config_dir();
	char *adir = audio_dir();
	char *ldir = lyrics_dir();
	uint64_t freed = purge_dir_contents(root) +
			 scan_dir_tmp_files(cdir, true) +
			 scan_dir_tmp_files(adir, true) +
			 scan_dir_tmp_files(ldir, true);

	g_free(ldir);
	g_free(adir);
	g_free(cdir);
	g_free(root);
	return freed;
}

void format_size_bytes(uint64_t bytes, char *buf, size_t cap)
{
	if (bytes == 0)
		g_snprintf(buf, cap, "0 B");
	else if (bytes < 1024ULL)
		g_snprintf(buf, cap, "%llu B", (unsigned long long)bytes);
	else if (bytes < 1024ULL * 1024ULL)
		g_snprintf(buf, cap, "%.1f KB", (double)bytes / 1024.0);
	else if (bytes < 1024ULL * 1024ULL * 1024ULL)
		g_snprintf(buf, cap, "%.1f MB",
			   (double)bytes / (1024.0 * 1024.0));
	else
		g_snprintf(buf, cap, "%.2f GB",
			   (double)bytes / (1024.0 * 1024.0 * 1024.0));
}

bool open_in_file_manager(const char *path)
{
	char *target;
	char *uri;
	char *argv[3];
	bool ok = false;

	if (!path || !*path)
		return false;
	target = g_file_test(path, G_FILE_TEST_IS_DIR)
		 ? g_strdup(path)
		 : g_path_get_dirname(path);
	/* 转换为 file:// URI 传给 xdg-open，杜绝文件名以 '-' 开头导致的参数注入 */
	uri = g_filename_to_uri(target, NULL, NULL);
	if (uri) {
		argv[0] = "xdg-open";
		argv[1] = uri;
		argv[2] = NULL;
		ok = g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
				   NULL, NULL, NULL, NULL);
		g_free(uri);
	}
	g_free(target);
	return ok;
}

char *last_line(const char *s)
{
	gchar **lines = g_strsplit(s, "\n", -1);
	char *ret = g_strdup("");
	guint i;

	for (i = 0; lines[i]; ++i) {
		char *t = g_strstrip(lines[i]);

		if (*t) {
			g_free(ret);
			ret = g_strdup(t);
		}
	}
	g_strfreev(lines);
	return ret;
}

char *tail_text(const char *s, size_t max)
{
	size_t len = strlen(s);
	const char *p = s;

	if (len > max) {
		p = s + len - max;
		while ((*p & 0xC0) == 0x80)
			++p;
	}
	return g_strstrip(g_strdup(p));
}

char *error_message(const char *prefix, const char *err)
{
	char *tail = tail_text(err ? err : "", 300);
	char *msg = g_strdup_printf("%s: %s", prefix,
				    *tail ? tail : "未知错误");

	g_free(tail);
	return msg;
}

static gchar **build_child_env(void)
{
	gchar **envp = g_get_environ();

	envp = g_environ_setenv(envp, "PYTHONUTF8", "1", TRUE);
	envp = g_environ_setenv(envp, "PYTHONIOENCODING", "utf-8", TRUE);
	return envp;
}

bool run_command(const char **argv, char **out, char **err)
{
	gchar **envp = build_child_env();
	GError *error = NULL;
	gint status = 0;
	bool ok = false;

	if (!g_spawn_sync(NULL, (char **)argv, envp, G_SPAWN_SEARCH_PATH,
			  NULL, NULL, out, err, &status, &error)) {
		if (out)
			*out = g_strdup("");
		if (err)
			*err = g_strdup(error->message);
		g_error_free(error);
		goto out;
	}
	if (!g_spawn_check_wait_status(status, &error)) {
		if (error)
			g_error_free(error);
		goto out;
	}
	ok = true;
out:
	g_strfreev(envp);
	return ok;
}

static void child_setup_pgroup(gpointer user_data)
{
	(void)user_data;
	setpgid(0, 0);
}

static void kill_proc_group(GSubprocess *proc)
{
	const char *id;

	if (!proc)
		return;
	id = g_subprocess_get_identifier(proc);
	if (id && *id) {
		pid_t pid = (pid_t)strtol(id, NULL, 10);

		if (pid > 1)
			kill(-pid, SIGKILL);
	}
	g_subprocess_force_exit(proc);
}

bool run_command_cancelable(const char **argv, char **out, char **err)
{
	GSubprocessLauncher *launcher;
	GSubprocess *proc;
	GError *error = NULL;
	char *sout = NULL;
	char *serr = NULL;
	bool ok = false;

	if (out)
		*out = NULL;
	if (err)
		*err = NULL;
	if (run_is_cancelled())
		return false;

	launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
					     G_SUBPROCESS_FLAGS_STDERR_PIPE);
	g_subprocess_launcher_setenv(launcher, "PYTHONUTF8", "1", TRUE);
	g_subprocess_launcher_setenv(launcher, "PYTHONIOENCODING", "utf-8",
				     TRUE);
	g_subprocess_launcher_set_child_setup(launcher, child_setup_pgroup,
					      NULL, NULL);
	proc = g_subprocess_launcher_spawnv(launcher, argv, &error);
	g_object_unref(launcher);
	if (!proc) {
		if (err)
			*err = g_strdup(error ? error->message : "");
		if (error)
			g_error_free(error);
		return false;
	}

	g_mutex_lock(&active_proc_lock);
	g_clear_object(&active_proc);
	active_proc = g_object_ref(proc);
	if (active_cancel_req)
		kill_proc_group(proc);
	g_mutex_unlock(&active_proc_lock);

	if (g_subprocess_communicate_utf8(proc, NULL, NULL, &sout, &serr,
					  &error)) {
		ok = g_subprocess_get_successful(proc);
	} else if (error) {
		if (!serr || !*serr) {
			g_free(serr);
			serr = g_strdup(error->message);
		}
		g_error_free(error);
	}

	g_mutex_lock(&active_proc_lock);
	if (active_proc == proc)
		g_clear_object(&active_proc);
	g_mutex_unlock(&active_proc_lock);

	g_object_unref(proc);
	if (out)
		*out = sout ? sout : g_strdup("");
	else
		g_free(sout);
	if (err)
		*err = serr ? serr : g_strdup("");
	else
		g_free(serr);
	return ok;
}

bool run_streamed(const char **argv, line_fn on_line, void *data, char **tail)
{
	GSubprocessLauncher *launcher;
	GSubprocess *proc;
	GDataInputStream *din;
	GError *error = NULL;
	GString *all = g_string_new(NULL);
	char *line;
	bool ok;

	launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
					     G_SUBPROCESS_FLAGS_STDERR_MERGE);
	g_subprocess_launcher_setenv(launcher, "PYTHONUTF8", "1", TRUE);
	g_subprocess_launcher_setenv(launcher, "PYTHONIOENCODING", "utf-8",
				     TRUE);
	g_subprocess_launcher_set_child_setup(launcher, child_setup_pgroup,
					      NULL, NULL);
	proc = g_subprocess_launcher_spawnv(launcher, argv, &error);
	g_object_unref(launcher);
	if (!proc) {
		*tail = g_strdup(error->message);
		g_error_free(error);
		g_string_free(all, TRUE);
		return false;
	}

	g_mutex_lock(&active_proc_lock);
	g_clear_object(&active_proc);
	active_proc = g_object_ref(proc);
	if (active_cancel_req)
		kill_proc_group(proc);
	g_mutex_unlock(&active_proc_lock);

	din = g_data_input_stream_new(g_subprocess_get_stdout_pipe(proc));
	g_data_input_stream_set_newline_type(din,
					     G_DATA_STREAM_NEWLINE_TYPE_ANY);
	while ((line = g_data_input_stream_read_line(din, NULL, NULL,
						     NULL))) {
		/* 限制子进程输出日志缓存上限 256 KB，防异常刷屏耗尽内存 */
		if (all->len > 262144)
			g_string_erase(all, 0, all->len - 65536);
		g_string_append(all, line);
		g_string_append_c(all, '\n');
		if (on_line)
			on_line(line, data);
		g_free(line);
	}

	ok = g_subprocess_wait_check(proc, NULL, NULL);
	*tail = tail_text(all->str, 400);

	g_mutex_lock(&active_proc_lock);
	if (active_proc == proc)
		g_clear_object(&active_proc);
	g_mutex_unlock(&active_proc_lock);

	g_string_free(all, TRUE);
	g_object_unref(din);
	g_object_unref(proc);
	return ok;
}

void run_cancel_reset(void)
{
	g_mutex_lock(&active_proc_lock);
	active_cancel_req = false;
	g_mutex_unlock(&active_proc_lock);
}

bool run_is_cancelled(void)
{
	bool c;

	g_mutex_lock(&active_proc_lock);
	c = active_cancel_req;
	g_mutex_unlock(&active_proc_lock);
	return c;
}

void run_cancel_active(void)
{
	g_mutex_lock(&active_proc_lock);
	active_cancel_req = true;
	if (active_proc)
		kill_proc_group(active_proc);
	g_mutex_unlock(&active_proc_lock);
}

static size_t trim_trailing_dots(const char *host, char *buf, size_t cap)
{
	size_t len;

	if (!host || !*host || !buf || cap < 2)
		return 0;
	len = g_strlcpy(buf, host, cap);
	if (len >= cap)
		return 0;
	while (len > 0 && buf[len - 1] == '.')
		buf[--len] = '\0';
	return len;
}

bool host_matches_domain(const char *host, const char *domain)
{
	char hbuf[256];
	size_t hlen = trim_trailing_dots(host, hbuf, sizeof(hbuf));
	size_t dlen;

	if (hlen == 0 || !domain || !*domain)
		return false;
	dlen = strlen(domain);
	if (hlen < dlen ||
	    g_ascii_strncasecmp(hbuf + hlen - dlen, domain, dlen) != 0)
		return false;
	return hlen == dlen || hbuf[hlen - dlen - 1] == '.';
}

bool is_public_hostname_syntax(const char *host)
{
	char hbuf[256];
	size_t len = trim_trailing_dots(host, hbuf, sizeof(hbuf));
	const unsigned char *p;
	bool has_alpha = false;

	if (len == 0)
		return false;
	if (g_ascii_strcasecmp(hbuf, "localhost") == 0 ||
	    host_matches_domain(hbuf, "local") ||
	    host_matches_domain(hbuf, "internal") ||
	    host_matches_domain(hbuf, "localhost") ||
	    host_matches_domain(hbuf, "arpa"))
		return false;
	for (p = (const unsigned char *)hbuf; *p; ++p) {
		if (g_ascii_isalpha(*p))
			has_alpha = true;
		else if (!g_ascii_isdigit(*p) && *p != '.' && *p != '-')
			return false;
	}
	return has_alpha && strchr(hbuf, '.') != NULL;
}

static bool is_public_ipv4_bytes(const unsigned char b[4])
{
	if (b[0] == 0 || b[0] == 10 || b[0] == 127)
		return false;
	if (b[0] == 100 && (b[1] & 0xC0) == 64)
		return false;
	if (b[0] == 169 && b[1] == 254)
		return false;
	if (b[0] == 172 && (b[1] & 0xF0) == 16)
		return false;
	if (b[0] == 192 && b[1] == 168)
		return false;
	if (b[0] == 192 && b[1] == 0 && (b[2] == 0 || b[2] == 2))
		return false;
	/* 注：保留 RFC 2544 198.18.0.0/15 以兼容 Clash/sing-box/Mihomo TUN Fake-IP 代理 */
	if (b[0] >= 224)
		return false;
	return true;
}

static bool is_public_ipv6_bytes(const unsigned char b[16])
{
	static const unsigned char v4map[12] = {
		0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF,
	};
	int i;
	bool all_zero = true;

	if (memcmp(b, v4map, 12) == 0)
		return is_public_ipv4_bytes(b + 12);
	for (i = 0; i < 15; ++i) {
		if (b[i] != 0) {
			all_zero = false;
			break;
		}
	}
	if (all_zero && (b[15] == 0 || b[15] == 1))
		return false;
	if ((b[0] & 0xFE) == 0xFC)
		return false;
	if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80)
		return false;
	if (b[0] == 0xFF)
		return false;
	return true;
}

bool is_public_hostname_dns(const char *host)
{
	char hbuf[256];
	struct addrinfo hints;
	struct addrinfo *res = NULL;
	struct addrinfo *it;
	bool saw_any = false;
	bool ok = true;

	if (!is_public_hostname_syntax(host))
		return false;
	if (trim_trailing_dots(host, hbuf, sizeof(hbuf)) == 0)
		return false;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(hbuf, NULL, &hints, &res) != 0 || !res)
		return false;
	for (it = res; it; it = it->ai_next) {
		if (it->ai_family == AF_INET) {
			const struct sockaddr_in *sa =
				(const struct sockaddr_in *)it->ai_addr;

			saw_any = true;
			if (!is_public_ipv4_bytes(
				    (const unsigned char *)&sa->sin_addr)) {
				ok = false;
				break;
			}
		} else if (it->ai_family == AF_INET6) {
			const struct sockaddr_in6 *sa6 =
				(const struct sockaddr_in6 *)it->ai_addr;

			saw_any = true;
			if (!is_public_ipv6_bytes(sa6->sin6_addr.s6_addr)) {
				ok = false;
				break;
			}
		}
	}
	freeaddrinfo(res);
	return saw_any && ok;
}

bool is_public_https_url(const char *url, bool check_dns,
			 char *out_host, size_t host_cap)
{
	GUri *uri;
	const char *scheme;
	const char *host;
	const unsigned char *p;
	bool ok = false;

	if (out_host && host_cap > 0)
		out_host[0] = '\0';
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
	if (!scheme || g_ascii_strcasecmp(scheme, "https") != 0 ||
	    g_uri_get_userinfo(uri) != NULL || !host || !*host)
		goto out;
	ok = check_dns ? is_public_hostname_dns(host)
		       : is_public_hostname_syntax(host);
	if (ok && out_host && host_cap > 0)
		trim_trailing_dots(host, out_host, host_cap);
out:
	g_uri_unref(uri);
	return ok;
}

bool is_safe_image_file(const char *path)
{
	unsigned char hdr[16];
	FILE *fp;
	size_t n;

	if (!path || !*path)
		return false;
	fp = g_fopen(path, "rb");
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
	/* WebP: RIFF....WEBP */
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
	/* AVIF / HEIF / ISO BMFF image */
	if (n >= 12 && memcmp(hdr + 4, "ftyp", 4) == 0 &&
	    (memcmp(hdr + 8, "avif", 4) == 0 ||
	     memcmp(hdr + 8, "avis", 4) == 0 ||
	     memcmp(hdr + 8, "heic", 4) == 0 ||
	     memcmp(hdr + 8, "mif1", 4) == 0))
		return true;
	return false;
}

bool resolve_public_https_redirects(const char *url, const char *ua,
				    const char *ref, const char *cookies,
				    const char *cookie_domain,
				    int max_hops, bool cancelable,
				    char *out_url, size_t out_cap)
{
	char cur[2048];
	char host[256];
	int hop;

	if (!url || !out_url || out_cap == 0)
		return false;
	if (!is_public_https_url(url, true, host, sizeof(host)))
		return false;
	if (g_strlcpy(cur, url, sizeof(cur)) >= sizeof(cur))
		return false;
	if (max_hops < 0)
		max_hops = 0;

	for (hop = 0; hop < max_hops; ++hop) {
		const char *argv[28];
		char *out = NULL;
		char *err = NULL;
		int n = 0;
		bool send_ck = cookies && *cookies &&
			       (!cookie_domain || !*cookie_domain ||
				host_matches_domain(host, cookie_domain));
		char *nl;
		int code = 0;
		const char *loc = NULL;
		char *resolved = NULL;
		char next_url[2048];

		argv[n++] = "curl";
		argv[n++] = "-sS";
		argv[n++] = "-I";
		argv[n++] = "--proto";
		argv[n++] = "=https";
		argv[n++] = "--max-redirs";
		argv[n++] = "0";
		argv[n++] = "--connect-timeout";
		argv[n++] = "6";
		argv[n++] = "--max-time";
		argv[n++] = "10";
		argv[n++] = "-o";
		argv[n++] = "/dev/null";
		argv[n++] = "-w";
		argv[n++] = "%{http_code}\n%{redirect_url}";
		if (ua && *ua) {
			argv[n++] = "-A";
			argv[n++] = ua;
		}
		if (ref && *ref) {
			argv[n++] = "-e";
			argv[n++] = ref;
		}
		if (send_ck) {
			argv[n++] = "-b";
			argv[n++] = cookies;
		}
		argv[n++] = "--";
		argv[n++] = cur;
		argv[n] = NULL;

		if (cancelable) {
			if (!run_command_cancelable(argv, &out, &err)) {
				g_free(out);
				g_free(err);
				break;
			}
		} else {
			if (!run_command(argv, &out, &err)) {
				g_free(out);
				g_free(err);
				break;
			}
		}
		g_free(err);
		if (!out || !*out) {
			g_free(out);
			break;
		}
		code = atoi(out);
		nl = strchr(out, '\n');
		if (nl) {
			loc = nl + 1;
			while (*loc == ' ' || *loc == '\t')
				++loc;
			g_strchomp((char *)loc);
		}
		if (code < 300 || code >= 400 || !loc || !*loc) {
			g_free(out);
			break;
		}
		if (g_ascii_strncasecmp(loc, "http://", 7) == 0) {
			resolved = g_strdup_printf("https://%s", loc + 7);
		} else if (g_str_has_prefix(loc, "//")) {
			resolved = g_strdup_printf("https:%s", loc);
		} else {
			resolved = g_uri_resolve_relative(
				cur, loc, G_URI_FLAGS_NONE, NULL);
		}
		g_free(out);
		if (!resolved)
			return false;
		if (g_ascii_strncasecmp(resolved, "http://", 7) == 0) {
			char *up = g_strdup_printf("https://%s", resolved + 7);

			g_free(resolved);
			resolved = up;
		}
		if (!is_public_https_url(resolved, true, host, sizeof(host)) ||
		    g_strlcpy(next_url, resolved, sizeof(next_url)) >=
			    sizeof(next_url)) {
			g_free(resolved);
			return false;
		}
		g_free(resolved);
		g_strlcpy(cur, next_url, sizeof(cur));
	}
	if (g_strlcpy(out_url, cur, out_cap) >= out_cap)
		return false;
	return true;
}

bool is_valid_media_file(const char *path)
{
	GStatBuf st;
	unsigned char hdr[32];
	FILE *fp;
	size_t n;
	size_t i = 0;

	if (!path || !*path)
		return false;
	if (g_stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 1024)
		return false;
	fp = g_fopen(path, "rb");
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

static bool parse_http_hdr_file(const char *hdr_path, int *out_code,
				char *out_loc, size_t loc_cap)
{
	FILE *fp;
	char line[2560];
	bool saw_status = false;

	*out_code = 0;
	if (out_loc && loc_cap > 0)
		out_loc[0] = '\0';
	fp = g_fopen(hdr_path, "rb");
	if (!fp)
		return false;
	while (fgets(line, sizeof(line), fp)) {
		size_t len = strlen(line);

		while (len > 0 && (line[len - 1] == '\r' ||
				   line[len - 1] == '\n'))
			line[--len] = '\0';
		if (g_ascii_strncasecmp(line, "HTTP/", 5) == 0) {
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
			   g_ascii_strncasecmp(line, "Location:", 9) == 0) {
			const char *v = line + 9;

			while (*v == ' ' || *v == '\t')
				++v;
			g_strlcpy(out_loc, v, loc_cap);
		}
	}
	fclose(fp);
	return saw_status;
}

static bool resolve_redirect_url_u8(const char *cur, const char *loc,
				    char *out_url, size_t cap)
{
	char *resolved = NULL;

	if (!cur || !loc || !*loc || !out_url || cap == 0)
		return false;
	if (g_ascii_strncasecmp(loc, "http://", 7) == 0) {
		resolved = g_strdup_printf("https://%s", loc + 7);
	} else if (g_str_has_prefix(loc, "//")) {
		resolved = g_strdup_printf("https:%s", loc);
	} else {
		resolved = g_uri_resolve_relative(cur, loc, G_URI_FLAGS_NONE,
						  NULL);
	}
	if (!resolved)
		return false;
	if (g_ascii_strncasecmp(resolved, "http://", 7) == 0) {
		char *up = g_strdup_printf("https://%s", resolved + 7);

		g_free(resolved);
		resolved = up;
	}
	if (!is_public_https_url(resolved, true, NULL, 0) ||
	    g_strlcpy(out_url, resolved, cap) >= cap) {
		g_free(resolved);
		return false;
	}
	g_free(resolved);
	return true;
}

static char *make_temp_http_path(const char *tag)
{
	static gint seq;
	char *wdir = tmp_work_dir();
	char *fname = g_strdup_printf("%s_%08x_%d.tmp", tag,
				      g_random_int(),
				      g_atomic_int_add(&seq, 1));
	char *path = g_build_filename(wdir, fname, NULL);

	g_free(fname);
	g_free(wdir);
	return path;
}

bool http_download_file(const char *url, const char *dst_path,
			const struct http_opts *opts,
			line_fn on_line, void *cb_data)
{
	char cur[2048];
	char host[256];
	char tmo_s[16];
	char max_s[32];
	char *hdr_path;
	int max_hops;
	int tmo;
	int hop;
	bool ok = false;

	if (!url || !dst_path || !*dst_path || !opts)
		return false;
	if (!is_public_https_url(url, true, host, sizeof(host)) ||
	    g_strlcpy(cur, url, sizeof(cur)) >= sizeof(cur))
		return false;
	hdr_path = make_temp_http_path("httphdr");
	max_hops = opts->max_hops > 0 ? opts->max_hops : 5;
	if (max_hops > 8)
		max_hops = 8;
	tmo = opts->timeout_sec > 0 ? opts->timeout_sec : 30;
	g_snprintf(tmo_s, sizeof(tmo_s), "%d", tmo);
	if (opts->max_bytes > 0)
		g_snprintf(max_s, sizeof(max_s), "%zu", opts->max_bytes);

	for (hop = 0; hop <= max_hops; ++hop) {
		const char *argv[36];
		char *out = NULL;
		char *err = NULL;
		char loc[2048] = { 0 };
		int code = 0;
		int n = 0;
		bool curl_ok;
		bool send_ck;

		if (opts->cancelable && run_is_cancelled())
			break;
		if (!is_public_https_url(cur, true, host, sizeof(host)))
			break;
		send_ck = opts->cookies && *opts->cookies &&
			  (!opts->cookie_domain || !*opts->cookie_domain ||
			   host_matches_domain(host, opts->cookie_domain));
		g_unlink(hdr_path);
		g_unlink(dst_path);

		argv[n++] = "curl";
		argv[n++] = opts->show_progress ? "-#" : "-sS";
		if (opts->compressed)
			argv[n++] = "--compressed";
		argv[n++] = "--proto";
		argv[n++] = "=https";
		argv[n++] = "--max-redirs";
		argv[n++] = "0";
		argv[n++] = "--connect-timeout";
		argv[n++] = "10";
		argv[n++] = "--max-time";
		argv[n++] = tmo_s;
		if (opts->show_progress) {
			argv[n++] = "--speed-limit";
			argv[n++] = "1024";
			argv[n++] = "--speed-time";
			argv[n++] = "15";
		}
		if (opts->max_bytes > 0) {
			argv[n++] = "--max-filesize";
			argv[n++] = max_s;
		}
		if (opts->ua && *opts->ua) {
			argv[n++] = "-A";
			argv[n++] = opts->ua;
		}
		if (opts->referer && *opts->referer) {
			argv[n++] = "-e";
			argv[n++] = opts->referer;
		}
		if (send_ck) {
			argv[n++] = "-b";
			argv[n++] = opts->cookies;
		}
		argv[n++] = "-D";
		argv[n++] = hdr_path;
		argv[n++] = "-o";
		argv[n++] = dst_path;
		argv[n++] = "--";
		argv[n++] = cur;
		argv[n] = NULL;

		if (opts->show_progress)
			curl_ok = run_streamed(argv, on_line, cb_data, &out);
		else if (opts->cancelable)
			curl_ok = run_command_cancelable(argv, &out, &err);
		else
			curl_ok = run_command(argv, &out, &err);
		g_free(out);
		g_free(err);

		parse_http_hdr_file(hdr_path, &code, loc, sizeof(loc));
		g_unlink(hdr_path);

		if (opts->cancelable && run_is_cancelled())
			break;
		if ((code == 301 || code == 302 || code == 303 ||
		     code == 307 || code == 308) && loc[0] &&
		    hop < max_hops) {
			char next_url[2048];

			g_unlink(dst_path);
			if (!resolve_redirect_url_u8(cur, loc, next_url,
						     sizeof(next_url)))
				goto out;
			g_strlcpy(cur, next_url, sizeof(cur));
			continue;
		}
		if (curl_ok && (code == 200 || code == 206) &&
		    g_file_test(dst_path, G_FILE_TEST_IS_REGULAR)) {
			GStatBuf st;

			if (opts->max_bytes > 0 &&
			    (g_stat(dst_path, &st) != 0 ||
			     st.st_size < 0 ||
			     (size_t)st.st_size > opts->max_bytes)) {
				g_unlink(dst_path);
				goto out;
			}
			ok = true;
			goto out;
		}
		break;
	}
out:
	g_unlink(hdr_path);
	g_free(hdr_path);
	if (!ok && (!opts->cancelable || !run_is_cancelled()))
		g_unlink(dst_path);
	return ok;
}

bool http_fetch_text(const char *url, const struct http_opts *opts,
		     char **out_text)
{
	struct http_opts eff;
	char *body_path;
	char *data = NULL;
	size_t max_b;
	size_t len = 0;

	if (!out_text || !opts)
		return false;
	*out_text = NULL;
	eff = *opts;
	max_b = eff.max_bytes > 0 ? eff.max_bytes : (4U * 1024U * 1024U);
	eff.max_bytes = max_b;
	eff.show_progress = false;
	eff.compressed = true;
	body_path = make_temp_http_path("httpbody");
	if (!http_download_file(url, body_path, &eff, NULL, NULL)) {
		g_unlink(body_path);
		g_free(body_path);
		return false;
	}
	if (!read_file_bounded(body_path, max_b, &data, &len) || len == 0) {
		g_free(data);
		g_unlink(body_path);
		g_free(body_path);
		return false;
	}
	g_unlink(body_path);
	g_free(body_path);
	*out_text = data;
	return true;
}
