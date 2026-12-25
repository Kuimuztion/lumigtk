/* SPDX-License-Identifier: GPL-3.0-only */
#include <glib.h>
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
		g_subprocess_force_exit(proc);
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
		g_subprocess_force_exit(proc);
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
		g_subprocess_force_exit(active_proc);
	g_mutex_unlock(&active_proc_lock);
}
