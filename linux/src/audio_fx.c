/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 端单曲响度均衡（ReplayGain）、10Hz 音频能量律动包络与无损裁剪模块。
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "audio_fx.h"
#include "common.h"

#define RG_HEADER	"# lumigtk-replaygain v1\n"
#define RG_TARGET_DBFS	(-14.0f)
#define ENV_MAGIC	"LENV"
#define ENV_HZ		10U
#define ENV_MAX_SAMPLES	72000U

struct fx_job {
	char			*audio_path;
	char			*track_fname;
	audio_fx_ready_fn	cb;
	void			*data;
	float			gain_db;
	bool			has_gain;
	bool			has_env;
};

struct trim_job {
	char			*audio_path;
	char			*track_fname;
	double			start_sec;
	double			end_sec;
	audio_trim_done_fn	cb;
	void			*data;
	bool			ok;
	char			*message;
};

static GMutex fx_lock;
static GHashTable *rg_cache;
static uint8_t *active_env;
static uint32_t active_env_len;
static char *active_env_track;
static gint fx_busy;

static uint64_t fnv1a_lower(const char *s)
{
	uint64_t h = 14695981039346656037ULL;

	if (!s)
		return h;
	for (; *s; ++s) {
		unsigned char c = (unsigned char)*s;

		if (c >= 'A' && c <= 'Z')
			c = (unsigned char)(c - 'A' + 'a');
		h ^= (uint64_t)c;
		h *= 1099511628211ULL;
	}
	return h;
}

static float clamp_db(float db)
{
	if (db < -12.0f)
		return -12.0f;
	if (db > 8.0f)
		return 8.0f;
	return db;
}

char *audio_fx_envelopes_dir(void)
{
	char *cfg = config_dir();
	char *dir = g_build_filename(cfg, "envelopes", NULL);

	g_mkdir_with_parents(dir, 0755);
	g_free(cfg);
	return dir;
}

static char *rg_file_path(void)
{
	char *cfg = config_dir();
	char *p = g_build_filename(cfg, "replaygain.tsv", NULL);

	g_free(cfg);
	return p;
}

static char *env_path_for(const char *track_fname)
{
	char *dir;
	char name[32];
	char *p;

	if (!track_fname || !*track_fname)
		return NULL;
	dir = audio_fx_envelopes_dir();
	g_snprintf(name, sizeof(name), "%016llx.env",
		   (unsigned long long)fnv1a_lower(track_fname));
	p = g_build_filename(dir, name, NULL);
	g_free(dir);
	return p;
}

static GHashTable *rg_load_locked(void)
{
	GHashTable *map = g_hash_table_new_full(g_str_hash, g_str_equal,
						g_free, g_free);
	char *p = rg_file_path();
	char *content = NULL;

	if (read_file_bounded(p, 2U * 1024U * 1024U, &content, NULL) &&
	    content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		guint i;

		for (i = 0; lines[i]; ++i) {
			gchar **cols;

			if (!lines[i][0] || lines[i][0] == '#')
				continue;
			cols = g_strsplit(lines[i], "\t", 2);
			if (g_strv_length(cols) == 2 && cols[0][0] &&
			    cols[1][0]) {
				g_hash_table_replace(
					map, g_strdup(cols[0]),
					g_strdup(g_strstrip(cols[1])));
			}
			g_strfreev(cols);
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
	return map;
}

static void rg_save_locked(GHashTable *map)
{
	GString *buf = g_string_new(RG_HEADER);
	GHashTableIter it;
	gpointer k, v;
	char *p = rg_file_path();

	g_hash_table_iter_init(&it, map);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		if (k && *(const char *)k && v && *(const char *)v)
			g_string_append_printf(buf, "%s\t%s\n",
					       (const char *)k,
					       (const char *)v);
	}
	atomic_write_file(p, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(p);
}

static void rg_ensure_loaded_locked(void)
{
	if (!rg_cache)
		rg_cache = rg_load_locked();
}

void audio_fx_reload_cache(void)
{
	g_mutex_lock(&fx_lock);
	g_clear_pointer(&rg_cache, g_hash_table_unref);
	g_mutex_unlock(&fx_lock);
}

bool audio_fx_get_gain_db(const char *track_fname, float *out_db)
{
	const char *val;
	bool ok = false;

	if (!track_fname || !*track_fname || !out_db)
		return false;
	g_mutex_lock(&fx_lock);
	rg_ensure_loaded_locked();
	val = g_hash_table_lookup(rg_cache, track_fname);
	if (val) {
		*out_db = clamp_db((float)g_ascii_strtod(val, NULL));
		ok = true;
	}
	g_mutex_unlock(&fx_lock);
	return ok;
}

double audio_fx_db_to_linear(float gain_db)
{
	double lin = pow(10.0, (double)clamp_db(gain_db) / 20.0);

	if (lin < 0.15)
		lin = 0.15;
	if (lin > 2.0)
		lin = 2.0;
	return lin;
}

static bool write_envelope_file(const char *env_path, const uint8_t *vals,
				uint32_t count)
{
	size_t total = 12 + count;
	char *buf;
	uint32_t hdr[2] = { ENV_HZ, count };
	bool ok;

	if (!env_path || !vals || count == 0)
		return false;
	buf = g_malloc(total);
	memcpy(buf, ENV_MAGIC, 4);
	memcpy(buf + 4, hdr, 8);
	memcpy(buf + 12, vals, count);
	ok = atomic_write_file(env_path, buf, total);
	g_free(buf);
	return ok;
}

static bool analyze_pcm_file(const char *audio_path, const char *env_path,
			     float *out_gain_db)
{
	char *work = tmp_work_dir();
	char *pcm = g_strdup_printf("%s/fx_%p.pcm", work, (void *)&work);
	const char *argv[] = {
		"ffmpeg", "-nostdin", "-protocol_whitelist", "file",
		"-y", "-v", "error", "-i", audio_path,
		"-vn", "-ac", "1", "-ar", "4000", "-f", "s16le", pcm, NULL,
	};
	char *out = NULL;
	char *err = NULL;
	FILE *fp = NULL;
	int16_t frame[400];
	float *rms_arr = NULL;
	uint8_t *env = NULL;
	uint32_t cap = 1024;
	uint32_t count = 0;
	double total_sq = 0.0;
	uint64_t total_n = 0;
	float peak_rms = 0.001f;
	bool ok = false;
	uint32_t i;

	g_free(work);
	if (!run_command(argv, &out, &err))
		goto cleanup;
	fp = fopen(pcm, "rb");
	if (!fp)
		goto cleanup;
	rms_arr = g_malloc((size_t)cap * sizeof(*rms_arr));

	while (count < ENV_MAX_SAMPLES) {
		size_t nr = fread(frame, sizeof(int16_t), 400, fp);
		double sq = 0.0;
		float rms;
		size_t k;

		if (nr == 0)
			break;
		for (k = 0; k < nr; ++k) {
			double v = (double)frame[k] / 32768.0;

			sq += v * v;
		}
		total_sq += sq;
		total_n += (uint64_t)nr;
		rms = (float)sqrt(sq / (double)nr);
		if (rms > peak_rms)
			peak_rms = rms;
		if (count >= cap) {
			cap *= 2;
			if (cap > ENV_MAX_SAMPLES)
				cap = ENV_MAX_SAMPLES;
			rms_arr = g_realloc(rms_arr,
					    (size_t)cap * sizeof(*rms_arr));
		}
		rms_arr[count++] = rms;
	}
	if (count == 0 || total_n == 0)
		goto cleanup;

	{
		double global_rms = sqrt(total_sq / (double)total_n);
		float dbfs = global_rms > 1e-6
			     ? (float)(20.0 * log10(global_rms))
			     : -40.0f;

		*out_gain_db = clamp_db(RG_TARGET_DBFS - dbfs);
	}

	env = g_malloc(count);
	for (i = 0; i < count; ++i) {
		float norm = rms_arr[i] / peak_rms;
		float shaped = powf(norm < 0.0f ? 0.0f : norm, 0.72f);
		int q = (int)(shaped * 255.0f + 0.5f);

		if (q < 0)
			q = 0;
		if (q > 255)
			q = 255;
		env[i] = (uint8_t)q;
	}
	ok = write_envelope_file(env_path, env, count);

cleanup:
	g_free(env);
	g_free(rms_arr);
	if (fp)
		fclose(fp);
	g_unlink(pcm);
	g_free(pcm);
	g_free(out);
	g_free(err);
	return ok;
}

static gboolean fx_done_idle(gpointer p)
{
	struct fx_job *job = p;

	if (job->cb)
		job->cb(job->track_fname, job->gain_db, job->has_gain,
			job->has_env, job->data);
	g_free(job->audio_path);
	g_free(job->track_fname);
	g_free(job);
	return G_SOURCE_REMOVE;
}

static gpointer fx_worker(gpointer p)
{
	struct fx_job *job = p;
	char *env_path = env_path_for(job->track_fname);
	float gain_db = 0.0f;

	if (env_path) {
		bool need = !g_file_test(env_path, G_FILE_TEST_IS_REGULAR) ||
			    !audio_fx_get_gain_db(job->track_fname, &gain_db);
		if (need) {
			if (analyze_pcm_file(job->audio_path, env_path,
					     &gain_db)) {
				char db_s[32];

				g_ascii_formatd(db_s, sizeof(db_s), "%.2f",
						(double)gain_db);
				g_mutex_lock(&fx_lock);
				rg_ensure_loaded_locked();
				g_hash_table_replace(
					rg_cache, g_strdup(job->track_fname),
					g_strdup(db_s));
				rg_save_locked(rg_cache);
				g_mutex_unlock(&fx_lock);
				job->gain_db = gain_db;
				job->has_gain = true;
				job->has_env = true;
			}
		} else {
			job->gain_db = gain_db;
			job->has_gain = true;
			job->has_env = true;
		}
		g_free(env_path);
	}
	g_atomic_int_set(&fx_busy, 0);
	g_idle_add(fx_done_idle, job);
	return NULL;
}

bool audio_fx_analyze_async(const char *audio_path, const char *track_fname,
			    audio_fx_ready_fn cb, void *data)
{
	struct fx_job *job;
	GThread *th;

	if (!audio_path || !*audio_path || !track_fname || !*track_fname)
		return false;
	if (!g_atomic_int_compare_and_exchange(&fx_busy, 0, 1))
		return false;
	job = g_new0(struct fx_job, 1);
	job->audio_path = g_strdup(audio_path);
	job->track_fname = g_strdup(track_fname);
	job->cb = cb;
	job->data = data;
	th = g_thread_try_new("audio-fx", fx_worker, job, NULL);
	if (!th) {
		g_atomic_int_set(&fx_busy, 0);
		g_free(job->audio_path);
		g_free(job->track_fname);
		g_free(job);
		return false;
	}
	g_thread_unref(th);
	return true;
}

bool audio_fx_load_envelope(const char *track_fname)
{
	char *path = env_path_for(track_fname);
	char *raw = NULL;
	size_t len = 0;
	uint32_t hdr[2];
	bool ok = false;

	if (!path)
		return false;
	if (!read_file_bounded(path, 12 + ENV_MAX_SAMPLES, &raw, &len) ||
	    len < 12 || memcmp(raw, ENV_MAGIC, 4) != 0)
		goto out;
	memcpy(hdr, raw + 4, 8);
	if (hdr[0] != ENV_HZ || hdr[1] == 0 || hdr[1] > ENV_MAX_SAMPLES ||
	    len < 12 + hdr[1])
		goto out;

	g_mutex_lock(&fx_lock);
	g_free(active_env);
	active_env = g_memdup2(raw + 12, hdr[1]);
	active_env_len = hdr[1];
	g_free(active_env_track);
	active_env_track = g_strdup(track_fname);
	g_mutex_unlock(&fx_lock);
	ok = true;

out:
	g_free(raw);
	g_free(path);
	return ok;
}

void audio_fx_clear_active_envelope(void)
{
	g_mutex_lock(&fx_lock);
	g_clear_pointer(&active_env, g_free);
	active_env_len = 0;
	g_clear_pointer(&active_env_track, g_free);
	g_mutex_unlock(&fx_lock);
}

double audio_fx_sample_energy(int64_t pos_ms)
{
	double res = 0.0;

	if (pos_ms < 0)
		pos_ms = 0;
	g_mutex_lock(&fx_lock);
	if (active_env && active_env_len > 0) {
		double fidx = ((double)pos_ms / 1000.0) * (double)ENV_HZ;
		uint32_t i0 = (uint32_t)fidx;
		double frac = fidx - (double)i0;

		if (i0 >= active_env_len - 1) {
			res = (double)active_env[active_env_len - 1] / 255.0;
		} else {
			double v0 = (double)active_env[i0] / 255.0;
			double v1 = (double)active_env[i0 + 1] / 255.0;

			res = v0 + (v1 - v0) * frac;
		}
	}
	g_mutex_unlock(&fx_lock);
	return res;
}

bool audio_fx_sample_waveform(double *out_bars, int bar_count)
{
	bool ok = false;
	int i;

	if (!out_bars || bar_count <= 0)
		return false;
	g_mutex_lock(&fx_lock);
	if (active_env && active_env_len > 0) {
		double min_v = 1.0;
		double max_v = 0.0;

		for (i = 0; i < bar_count; ++i) {
			uint32_t s0 = (uint32_t)(((uint64_t)i * active_env_len) /
						 (uint64_t)bar_count);
			uint32_t s1 = (uint32_t)(((uint64_t)(i + 1) *
						  active_env_len) /
						 (uint64_t)bar_count);
			double sum_sq = 0.0;
			int n = 0;
			double rms;
			uint32_t k;

			if (s0 >= active_env_len)
				s0 = active_env_len - 1;
			if (s1 <= s0)
				s1 = s0 + 1;
			if (s1 > active_env_len)
				s1 = active_env_len;
			for (k = s0; k < s1; ++k) {
				double v = (double)active_env[k] / 255.0;

				sum_sq += v * v;
				++n;
			}
			rms = n > 0 ? sqrt(sum_sq / (double)n) : 0.0;
			out_bars[i] = rms;
			if (rms < min_v)
				min_v = rms;
			if (rms > max_v)
				max_v = rms;
		}
		{
			double span = max_v - min_v;

			if (span > 0.03) {
				for (i = 0; i < bar_count; ++i) {
					double nv = (out_bars[i] - min_v) / span;

					if (nv < 0.0)
						nv = 0.0;
					if (nv > 1.0)
						nv = 1.0;
					out_bars[i] = 0.08 +
						      0.92 * pow(nv, 1.35);
				}
			}
		}
		ok = true;
	}
	g_mutex_unlock(&fx_lock);
	return ok;
}

static gboolean trim_done_idle(gpointer p)
{
	struct trim_job *job = p;

	if (job->cb)
		job->cb(job->ok, job->track_fname, job->message, job->data);
	g_free(job->audio_path);
	g_free(job->track_fname);
	g_free(job->message);
	g_free(job);
	return G_SOURCE_REMOVE;
}

static gpointer trim_worker(gpointer p)
{
	struct trim_job *job = p;
	const char *ext = strrchr(job->audio_path, '.');
	char *parent;
	char *tmpl;
	char *stage_dir;
	char *tmp = NULL;
	char ss[32];
	char to[32];
	char *out = NULL;
	char *err = NULL;

	if (!ext || strlen(ext) > 12)
		ext = ".m4a";
	parent = g_path_get_dirname(job->audio_path);
	tmpl = g_build_filename(parent, ".lumi_trim_XXXXXX", NULL);
	g_free(parent);
	stage_dir = g_mkdtemp(tmpl);
	tmpl = NULL;
	if (!stage_dir) {
		job->ok = false;
		job->message = g_strdup("无损裁剪失败（无法创建临时目录）");
		g_idle_add(trim_done_idle, job);
		return NULL;
	}
	tmp = g_strdup_printf("%s/out%s", stage_dir, ext);
	g_ascii_formatd(ss, sizeof(ss), "%.3f", job->start_sec);
	g_ascii_formatd(to, sizeof(to), "%.3f", job->end_sec);
	{
		const char *argv[] = {
			"ffmpeg", "-nostdin", "-protocol_whitelist", "file",
			"-y", "-v", "error", "-ss", ss, "-to", to,
			"-i", job->audio_path, "-map", "0:a:0",
			"-map", "0:v?", "-c", "copy", tmp, NULL,
		};
		struct stat st;

		/* 强制校验输出文件 >= 1024 字节，杜绝 0 字节或空壳覆盖原音频 */
		if (run_command(argv, &out, &err) &&
		    stat(tmp, &st) == 0 && S_ISREG(st.st_mode) &&
		    st.st_size >= 1024 &&
		    move_or_copy_replace(tmp, job->audio_path)) {
			audio_fx_on_delete(job->track_fname);
			job->ok = true;
			job->message = g_strdup_printf(
				"已完成无损裁剪 (%.1fs - %.1fs)",
				job->start_sec, job->end_sec);
		} else {
			job->ok = false;
			job->message = error_message("无损裁剪失败", err);
		}
	}
	g_unlink(tmp);
	g_rmdir(stage_dir);
	g_free(stage_dir);
	g_free(tmp);
	g_free(out);
	g_free(err);
	g_idle_add(trim_done_idle, job);
	return NULL;
}

bool audio_fx_trim_async(const char *audio_path, const char *track_fname,
			 double start_sec, double end_sec,
			 audio_trim_done_fn cb, void *data)
{
	struct trim_job *job;
	GThread *th;

	if (!audio_path || !*audio_path || !track_fname || !*track_fname)
		return false;
	if (start_sec < 0.0 || end_sec <= start_sec + 0.5)
		return false;
	job = g_new0(struct trim_job, 1);
	job->audio_path = g_strdup(audio_path);
	job->track_fname = g_strdup(track_fname);
	job->start_sec = start_sec;
	job->end_sec = end_sec;
	job->cb = cb;
	job->data = data;
	th = g_thread_try_new("audio-trim", trim_worker, job, NULL);
	if (!th) {
		g_free(job->audio_path);
		g_free(job->track_fname);
		g_free(job);
		return false;
	}
	g_thread_unref(th);
	return true;
}

void audio_fx_on_rename(const char *old_fname, const char *new_fname)
{
	char *old_env;
	const char *val;

	if (!old_fname || !*old_fname || !new_fname || !*new_fname)
		return;
	old_env = env_path_for(old_fname);
	if (old_env) {
		g_unlink(old_env);
		g_free(old_env);
	}
	g_mutex_lock(&fx_lock);
	rg_ensure_loaded_locked();
	val = g_hash_table_lookup(rg_cache, old_fname);
	if (val) {
		char *cp = g_strdup(val);

		g_hash_table_remove(rg_cache, old_fname);
		g_hash_table_replace(rg_cache, g_strdup(new_fname), cp);
		rg_save_locked(rg_cache);
	}
	g_mutex_unlock(&fx_lock);
}

void audio_fx_on_delete(const char *track_fname)
{
	char *env;

	if (!track_fname || !*track_fname)
		return;
	env = env_path_for(track_fname);
	if (env) {
		g_unlink(env);
		g_free(env);
	}
	g_mutex_lock(&fx_lock);
	if (active_env_track && strcmp(active_env_track, track_fname) == 0) {
		g_clear_pointer(&active_env, g_free);
		active_env_len = 0;
		g_clear_pointer(&active_env_track, g_free);
	}
	rg_ensure_loaded_locked();
	if (g_hash_table_remove(rg_cache, track_fname))
		rg_save_locked(rg_cache);
	g_mutex_unlock(&fx_lock);
}

void audio_fx_shutdown(void)
{
	audio_fx_clear_active_envelope();
	g_mutex_lock(&fx_lock);
	g_clear_pointer(&rg_cache, g_hash_table_unref);
	g_mutex_unlock(&fx_lock);
}
