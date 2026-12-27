/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 单曲响度均衡（ReplayGain）、10Hz 音频能量律动包络与无损片头/片尾裁剪模块：
 * - 通过 ffmpeg -nostdin -protocol_whitelist file 安全解码低采样单声道 PCM，
 *   一次扫描同步产出响度补偿 dB（目标 -14 dBFS）与 10Hz 归一化能量包络（约 2.4KB/首）；
 * - 零系统录音权限、播放期 O(1) 线性插值采样、暂停 0% CPU；
 * - 无损裁剪使用 -c copy 毫秒级截取并原子替换，自动失效旧响度/包络缓存。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_audio_fx.h"
#include "win_messages.h"

#define RG_HEADER	"# lumigtk-replaygain v1"
#define RG_TARGET_DBFS	(-14.0f)
#define ENV_MAGIC	"LENV"
#define ENV_HZ		10
#define ENV_MAX_SAMPLES	72000	/* 最多 2 小时 10Hz 包络（72 KB） */

struct rg_rec {
	wchar_t	fname[WIN_PATH_CAP];
	float	gain_db;
};

struct rg_table {
	struct rg_rec	*items;
	int		count;
	int		cap;
};

struct fx_job {
	HWND	hwnd;
	wchar_t	audio_path[WIN_PATH_CAP];
	wchar_t	track_fname[WIN_PATH_CAP];
};

struct trim_job {
	HWND	hwnd;
	wchar_t	audio_path[WIN_PATH_CAP];
	wchar_t	track_fname[WIN_PATH_CAP];
	double	start_sec;
	double	end_sec;
};

static CRITICAL_SECTION g_fx_cs;
static INIT_ONCE g_fx_once = INIT_ONCE_STATIC_INIT;
static struct rg_table g_rg_cache;
static bool g_rg_loaded;
static uint8_t *g_active_env;
static int g_active_env_len;
static wchar_t g_active_env_track[WIN_PATH_CAP];
static volatile LONG g_fx_busy;
static volatile LONG g_fx_inflight;

static BOOL CALLBACK init_fx_cs(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	(void)once;
	(void)param;
	(void)ctx;
	InitializeCriticalSection(&g_fx_cs);
	return TRUE;
}

static void lock_fx(void)
{
	InitOnceExecuteOnce(&g_fx_once, init_fx_cs, NULL, NULL);
	EnterCriticalSection(&g_fx_cs);
}

static void unlock_fx(void)
{
	LeaveCriticalSection(&g_fx_cs);
}

static uint64_t fnv1a_wide_lower(const wchar_t *s)
{
	uint64_t h = 14695981039346656037ULL;

	if (!s)
		return h;
	for (; *s; ++s) {
		wchar_t c = *s;

		if (c >= L'A' && c <= L'Z')
			c = (wchar_t)(c - L'A' + L'a');
		h ^= (uint64_t)(uint16_t)c;
		h *= 1099511628211ULL;
	}
	return h;
}

bool win_audio_fx_envelopes_dir(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	if (win_swprintf(out, cap, L"%ls\\envelopes", base) <= 0)
		return false;
	return win_ensure_dir(out);
}

static bool rg_file_path(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	return win_swprintf(out, cap, L"%ls\\replaygain.tsv", base) > 0;
}

static bool envelope_path_for(const wchar_t *track_fname, wchar_t *out,
			      size_t cap)
{
	wchar_t dir[WIN_PATH_CAP];
	uint64_t h;

	if (!track_fname || !*track_fname)
		return false;
	if (!win_audio_fx_envelopes_dir(dir, WIN_PATH_CAP))
		return false;
	h = fnv1a_wide_lower(track_fname);
	return win_swprintf(out, cap, L"%ls\\%016llx.env", dir,
			    (unsigned long long)h) > 0;
}

static float clamp_gain_db(float db)
{
	if (db < -12.0f)
		return -12.0f;
	if (db > 8.0f)
		return 8.0f;
	return db;
}

static void rg_free(struct rg_table *t)
{
	free(t->items);
	memset(t, 0, sizeof(*t));
}

static int rg_find(const struct rg_table *t, const wchar_t *fname)
{
	int i;

	for (i = 0; i < t->count; ++i) {
		if (_wcsicmp(t->items[i].fname, fname) == 0)
			return i;
	}
	return -1;
}

static void rg_upsert(struct rg_table *t, const wchar_t *fname, float db)
{
	int idx = rg_find(t, fname);
	struct rg_rec *r;

	db = clamp_gain_db(db);
	if (idx >= 0) {
		t->items[idx].gain_db = db;
		return;
	}
	if (t->count >= t->cap) {
		int ncap = t->cap ? t->cap * 2 : 32;
		struct rg_rec *ni = realloc(t->items,
					    (size_t)ncap * sizeof(*ni));

		if (!ni)
			return;
		t->items = ni;
		t->cap = ncap;
	}
	r = &t->items[t->count++];
	memset(r, 0, sizeof(*r));
	win_swprintf(r->fname, WIN_PATH_CAP, L"%ls", fname);
	r->gain_db = db;
}

static void rg_load_locked(struct rg_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	char line[WIN_PATH_CAP * 4 + 64];
	FILE *fp;

	memset(t, 0, sizeof(*t));
	if (!rg_file_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *tab;
		size_t len = strlen(line);
		wchar_t *wf;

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
		if (wf && *wf)
			rg_upsert(t, wf, (float)strtod(tab, NULL));
		free(wf);
	}
	fclose(fp);
}

static bool rg_save_locked(const struct rg_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!rg_file_path(path, WIN_PATH_CAP))
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;
	fprintf(fp, "%s\n", RG_HEADER);
	for (i = 0; i < t->count; ++i) {
		char *uf = win_wide_to_utf8(t->items[i].fname);

		if (uf && *uf)
			fprintf(fp, "%s\t%.2f\n", uf,
				(double)t->items[i].gain_db);
		free(uf);
	}
	return win_atomic_fclose_replace(fp, tmp, path);
}

static void rg_ensure_loaded_locked(void)
{
	if (g_rg_loaded)
		return;
	rg_load_locked(&g_rg_cache);
	g_rg_loaded = true;
}

void win_audio_fx_reload_cache(void)
{
	lock_fx();
	rg_free(&g_rg_cache);
	g_rg_loaded = false;
	unlock_fx();
}

bool win_audio_fx_get_gain_db(const wchar_t *track_fname, float *out_db)
{
	int idx;
	bool ok = false;

	if (!track_fname || !*track_fname || !out_db)
		return false;
	lock_fx();
	rg_ensure_loaded_locked();
	idx = rg_find(&g_rg_cache, track_fname);
	if (idx >= 0) {
		*out_db = g_rg_cache.items[idx].gain_db;
		ok = true;
	}
	unlock_fx();
	return ok;
}

float win_audio_fx_db_to_linear(float gain_db)
{
	float lin = powf(10.0f, clamp_gain_db(gain_db) / 20.0f);

	if (lin < 0.15f)
		lin = 0.15f;
	if (lin > 2.0f)
		lin = 2.0f;
	return lin;
}

static bool write_envelope_file(const wchar_t *env_path, const uint8_t *vals,
				int count)
{
	wchar_t tmp[WIN_PATH_CAP];
	uint32_t hdr[2];
	FILE *fp;

	if (!env_path || !vals || count <= 0)
		return false;
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", env_path);
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return false;
	hdr[0] = ENV_HZ;
	hdr[1] = (uint32_t)count;
	fwrite(ENV_MAGIC, 1, 4, fp);
	fwrite(hdr, sizeof(uint32_t), 2, fp);
	fwrite(vals, 1, (size_t)count, fp);
	return win_atomic_fclose_replace(fp, tmp, env_path);
}

/*
 * 调用 ffmpeg 将音频以 4000Hz 单声道 16-bit PCM 解码到临时文件，
 * 单遍扫描同时计算整曲 RMS 响度补偿 dB 与 10Hz 归一化能量包络。
 */
static bool analyze_pcm_file(const wchar_t *audio_path,
			     const wchar_t *env_path,
			     float *out_gain_db)
{
	wchar_t tmp_dir[WIN_PATH_CAP];
	wchar_t pcm_path[WIN_PATH_CAP];
	const wchar_t *argv[18];
	char *out = NULL;
	FILE *fp = NULL;
	int16_t buf[400];	/* 4000Hz / 10Hz = 400 样本/帧 (100ms) */
	uint8_t *env = NULL;
	float *rms_arr = NULL;
	int cap = 1024;
	int count = 0;
	double total_sq = 0.0;
	uint64_t total_n = 0;
	float peak_rms = 0.001f;
	bool ok = false;
	int i;

	if (!win_tmp_work_dir(tmp_dir, WIN_PATH_CAP))
		return false;
	win_swprintf(pcm_path, WIN_PATH_CAP, L"%ls\\fx_%lu.pcm", tmp_dir,
		     (unsigned long)GetCurrentThreadId());

	argv[0] = L"ffmpeg";
	argv[1] = L"-nostdin";
	argv[2] = L"-protocol_whitelist";
	argv[3] = L"file";
	argv[4] = L"-y";
	argv[5] = L"-v";
	argv[6] = L"error";
	argv[7] = L"-i";
	argv[8] = audio_path;
	argv[9] = L"-vn";
	argv[10] = L"-ac";
	argv[11] = L"1";
	argv[12] = L"-ar";
	argv[13] = L"4000";
	argv[14] = L"-f";
	argv[15] = L"s16le";
	argv[16] = pcm_path;
	argv[17] = NULL;

	if (!win_run_command(argv, &out))
		goto cleanup;

	fp = _wfopen(pcm_path, L"rb");
	if (!fp)
		goto cleanup;
	rms_arr = malloc((size_t)cap * sizeof(*rms_arr));
	if (!rms_arr)
		goto cleanup;

	while (count < ENV_MAX_SAMPLES) {
		size_t nr = fread(buf, sizeof(int16_t), 400, fp);
		double sq = 0.0;
		float rms;

		if (nr == 0)
			break;
		for (i = 0; i < (int)nr; ++i) {
			double v = (double)buf[i] / 32768.0;

			sq += v * v;
		}
		total_sq += sq;
		total_n += (uint64_t)nr;
		rms = (float)sqrt(sq / (double)nr);
		if (rms > peak_rms)
			peak_rms = rms;
		if (count >= cap) {
			int ncap = cap * 2;
			float *na;

			if (ncap > ENV_MAX_SAMPLES)
				ncap = ENV_MAX_SAMPLES;
			na = realloc(rms_arr, (size_t)ncap * sizeof(*na));
			if (!na)
				break;
			rms_arr = na;
			cap = ncap;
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

		*out_gain_db = clamp_gain_db(RG_TARGET_DBFS - dbfs);
	}

	env = malloc((size_t)count);
	if (!env)
		goto cleanup;
	for (i = 0; i < count; ++i) {
		float norm = rms_arr[i] / peak_rms;
		/* 轻微伽马压缩使中等鼓点也有清晰律动感 */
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
	free(env);
	free(rms_arr);
	if (fp)
		fclose(fp);
	DeleteFileW(pcm_path);
	free(out);
	return ok;
}

static DWORD WINAPI analyze_worker(LPVOID arg)
{
	struct fx_job *job = arg;
	wchar_t env_path[WIN_PATH_CAP];
	float gain_db = 0.0f;
	bool has_gain = false;
	bool has_env = false;
	struct win_audio_fx_ready *res;

	if (envelope_path_for(job->track_fname, env_path, WIN_PATH_CAP)) {
		bool need_scan = !win_is_regular_file(env_path) ||
				 !win_audio_fx_get_gain_db(job->track_fname,
							   &gain_db);
		if (need_scan) {
			if (analyze_pcm_file(job->audio_path, env_path,
					     &gain_db)) {
				lock_fx();
				rg_ensure_loaded_locked();
				rg_upsert(&g_rg_cache, job->track_fname,
					  gain_db);
				rg_save_locked(&g_rg_cache);
				unlock_fx();
				has_gain = true;
				has_env = true;
			}
		} else {
			has_gain = true;
			has_env = true;
		}
	}

	InterlockedExchange(&g_fx_busy, 0);
	InterlockedDecrement(&g_fx_inflight);

	res = calloc(1, sizeof(*res));
	if (res) {
		win_swprintf(res->track_fname, WIN_PATH_CAP, L"%ls",
			     job->track_fname);
		res->gain_db = gain_db;
		res->has_gain = has_gain;
		res->has_envelope = has_env;
		if (!PostMessageW(job->hwnd, WM_APP_AUDIO_FX_READY, 0,
				  (LPARAM)res))
			free(res);
	}
	free(job);
	return 0;
}

bool win_audio_fx_analyze_async(HWND hwnd, const wchar_t *audio_path,
				const wchar_t *track_fname)
{
	struct fx_job *job;
	HANDLE th;

	if (!hwnd || !audio_path || !*audio_path ||
	    !track_fname || !*track_fname)
		return false;
	if (InterlockedCompareExchange(&g_fx_busy, 1, 0) != 0)
		return false;
	job = calloc(1, sizeof(*job));
	if (!job) {
		InterlockedExchange(&g_fx_busy, 0);
		return false;
	}
	job->hwnd = hwnd;
	win_swprintf(job->audio_path, WIN_PATH_CAP, L"%ls", audio_path);
	win_swprintf(job->track_fname, WIN_PATH_CAP, L"%ls", track_fname);
	InterlockedIncrement(&g_fx_inflight);
	th = CreateThread(NULL, 0, analyze_worker, job, 0, NULL);
	if (!th) {
		InterlockedDecrement(&g_fx_inflight);
		InterlockedExchange(&g_fx_busy, 0);
		free(job);
		return false;
	}
	CloseHandle(th);
	return true;
}

bool win_audio_fx_load_envelope(const wchar_t *track_fname)
{
	wchar_t path[WIN_PATH_CAP];
	char magic[4];
	uint32_t hdr[2];
	uint8_t *buf = NULL;
	FILE *fp = NULL;
	bool ok = false;

	if (!track_fname || !*track_fname)
		return false;
	if (!envelope_path_for(track_fname, path, WIN_PATH_CAP))
		return false;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return false;
	if (fread(magic, 1, 4, fp) != 4 || memcmp(magic, ENV_MAGIC, 4) != 0)
		goto out;
	if (fread(hdr, sizeof(uint32_t), 2, fp) != 2)
		goto out;
	if (hdr[0] != ENV_HZ || hdr[1] == 0 || hdr[1] > ENV_MAX_SAMPLES)
		goto out;
	buf = malloc(hdr[1]);
	if (!buf)
		goto out;
	if (fread(buf, 1, hdr[1], fp) != hdr[1])
		goto out;

	lock_fx();
	free(g_active_env);
	g_active_env = buf;
	g_active_env_len = (int)hdr[1];
	win_swprintf(g_active_env_track, WIN_PATH_CAP, L"%ls", track_fname);
	unlock_fx();
	buf = NULL;
	ok = true;

out:
	free(buf);
	if (fp)
		fclose(fp);
	return ok;
}

void win_audio_fx_clear_active_envelope(void)
{
	lock_fx();
	free(g_active_env);
	g_active_env = NULL;
	g_active_env_len = 0;
	g_active_env_track[0] = L'\0';
	unlock_fx();
}

float win_audio_fx_sample_energy(int64_t pos_ms)
{
	float res = 0.0f;

	if (pos_ms < 0)
		pos_ms = 0;
	lock_fx();
	if (g_active_env && g_active_env_len > 0) {
		double fidx = ((double)pos_ms / 1000.0) * (double)ENV_HZ;
		int i0 = (int)fidx;
		float frac = (float)(fidx - (double)i0);

		if (i0 < 0)
			i0 = 0;
		if (i0 >= g_active_env_len - 1) {
			res = (float)g_active_env[g_active_env_len - 1] /
			      255.0f;
		} else {
			float v0 = (float)g_active_env[i0] / 255.0f;
			float v1 = (float)g_active_env[i0 + 1] / 255.0f;

			res = v0 + (v1 - v0) * frac;
		}
	}
	unlock_fx();
	return res;
}

bool win_audio_fx_sample_waveform(float *out_bars, int bar_count)
{
	bool ok = false;
	int i;

	if (!out_bars || bar_count <= 0)
		return false;
	lock_fx();
	if (g_active_env && g_active_env_len > 0) {
		float min_v = 1.0f;
		float max_v = 0.0f;

		for (i = 0; i < bar_count; ++i) {
			int s0 = (int)(((int64_t)i * g_active_env_len) /
				       bar_count);
			int s1 = (int)(((int64_t)(i + 1) * g_active_env_len) /
				       bar_count);
			double sum_sq = 0.0;
			int n = 0;
			float rms;
			int k;

			if (s0 < 0)
				s0 = 0;
			if (s0 >= g_active_env_len)
				s0 = g_active_env_len - 1;
			if (s1 <= s0)
				s1 = s0 + 1;
			if (s1 > g_active_env_len)
				s1 = g_active_env_len;
			for (k = s0; k < s1; ++k) {
				double v = (double)g_active_env[k] / 255.0;

				sum_sq += v * v;
				++n;
			}
			rms = n > 0 ? (float)sqrt(sum_sq / (double)n) : 0.0f;
			out_bars[i] = rms;
			if (rms < min_v)
				min_v = rms;
			if (rms > max_v)
				max_v = rms;
		}
		/* 动态对比度拉伸 + 轻微伽马曲线：让前奏/副歌起伏清晰分明 */
		{
			float span = max_v - min_v;

			if (span > 0.03f) {
				for (i = 0; i < bar_count; ++i) {
					float nv = (out_bars[i] - min_v) / span;

					if (nv < 0.0f)
						nv = 0.0f;
					if (nv > 1.0f)
						nv = 1.0f;
					out_bars[i] = 0.08f +
						      0.92f * powf(nv, 1.35f);
				}
			}
		}
		ok = true;
	}
	unlock_fx();
	return ok;
}

static bool is_valid_trimmed_file(const wchar_t *path)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;
	uint64_t sz;

	if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad))
		return false;
	if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		return false;
	sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
	return sz >= 1024ULL;
}

static DWORD WINAPI trim_worker(LPVOID arg)
{
	struct trim_job *job = arg;
	static volatile LONG trim_seq;
	wchar_t stage_dir[WIN_PATH_CAP] = { 0 };
	wchar_t parent_dir[WIN_PATH_CAP];
	wchar_t tmp_path[WIN_PATH_CAP] = { 0 };
	wchar_t ss_buf[32];
	wchar_t to_buf[32];
	const wchar_t *ext;
	const wchar_t *slash;
	const wchar_t *argv[24];
	char *out = NULL;
	struct win_trim_res *res;
	bool ok = false;

	ext = wcsrchr(job->audio_path, L'.');
	if (!ext || wcslen(ext) > 12)
		ext = L".m4a";
	win_swprintf(parent_dir, WIN_PATH_CAP, L"%ls", job->audio_path);
	slash = wcsrchr(parent_dir, L'\\');
	if (!slash)
		slash = wcsrchr(parent_dir, L'/');
	if (slash)
		parent_dir[slash - parent_dir] = L'\0';
	else
		win_swprintf(parent_dir, WIN_PATH_CAP, L".");
	win_swprintf(stage_dir, WIN_PATH_CAP, L"%ls\\.lumi_trim_%lu_%lu_%ld",
		     parent_dir, (unsigned long)GetCurrentProcessId(),
		     (unsigned long)GetTickCount(),
		     (long)InterlockedIncrement(&trim_seq));
	if (!CreateDirectoryW(stage_dir, NULL)) {
		stage_dir[0] = L'\0';
		goto done_notify;
	}
	win_swprintf(tmp_path, WIN_PATH_CAP, L"%ls\\out%ls", stage_dir, ext);
	win_swprintf(ss_buf, 32, L"%.3f", job->start_sec);
	win_swprintf(to_buf, 32, L"%.3f", job->end_sec);

	argv[0] = L"ffmpeg";
	argv[1] = L"-nostdin";
	argv[2] = L"-protocol_whitelist";
	argv[3] = L"file";
	argv[4] = L"-y";
	argv[5] = L"-v";
	argv[6] = L"error";
	argv[7] = L"-ss";
	argv[8] = ss_buf;
	argv[9] = L"-to";
	argv[10] = to_buf;
	argv[11] = L"-i";
	argv[12] = job->audio_path;
	argv[13] = L"-map";
	argv[14] = L"0:a:0";
	argv[15] = L"-map";
	argv[16] = L"0:v?";
	argv[17] = L"-c";
	argv[18] = L"copy";
	argv[19] = tmp_path;
	argv[20] = NULL;

	/* 强制校验输出文件 >= 1024 字节，杜绝 0 字节或空壳文件覆盖用户原音频 */
	if (win_run_command(argv, &out) && is_valid_trimmed_file(tmp_path)) {
		if (MoveFileExW(tmp_path, job->audio_path,
				MOVEFILE_REPLACE_EXISTING |
				MOVEFILE_WRITE_THROUGH)) {
			ok = true;
			win_audio_fx_on_delete(job->track_fname);
		}
	}

done_notify:
	if (tmp_path[0])
		DeleteFileW(tmp_path);
	if (stage_dir[0])
		RemoveDirectoryW(stage_dir);

	InterlockedDecrement(&g_fx_inflight);
	res = calloc(1, sizeof(*res));
	if (res) {
		res->ok = ok;
		win_swprintf(res->track_fname, WIN_PATH_CAP, L"%ls",
			     job->track_fname);
		if (ok) {
			win_swprintf(res->message, 256,
				     L"已完成无损裁剪 (%.1fs - %.1fs)",
				     job->start_sec, job->end_sec);
		} else {
			wchar_t *err = win_error_msg(L"无损裁剪失败", out);

			win_swprintf(res->message, 256, L"%ls",
				     err ? err : L"无损裁剪失败（裁剪区间无效或缺少 ffmpeg）");
			free(err);
		}
		if (!PostMessageW(job->hwnd, WM_APP_TRIM_DONE, 0, (LPARAM)res))
			free(res);
	}
	free(out);
	free(job);
	return 0;
}

bool win_audio_fx_trim_async(HWND hwnd, const wchar_t *audio_path,
			     const wchar_t *track_fname,
			     double start_sec, double end_sec)
{
	struct trim_job *job;
	HANDLE th;

	if (!hwnd || !audio_path || !*audio_path ||
	    !track_fname || !*track_fname)
		return false;
	if (start_sec < 0.0 || end_sec <= start_sec + 0.5)
		return false;
	job = calloc(1, sizeof(*job));
	if (!job)
		return false;
	job->hwnd = hwnd;
	win_swprintf(job->audio_path, WIN_PATH_CAP, L"%ls", audio_path);
	win_swprintf(job->track_fname, WIN_PATH_CAP, L"%ls", track_fname);
	job->start_sec = start_sec;
	job->end_sec = end_sec;
	InterlockedIncrement(&g_fx_inflight);
	th = CreateThread(NULL, 0, trim_worker, job, 0, NULL);
	if (!th) {
		InterlockedDecrement(&g_fx_inflight);
		free(job);
		return false;
	}
	CloseHandle(th);
	return true;
}

void win_audio_fx_on_rename(const wchar_t *old_fname, const wchar_t *new_fname)
{
	wchar_t old_env[WIN_PATH_CAP];
	int idx;

	if (!old_fname || !*old_fname || !new_fname || !*new_fname)
		return;
	if (envelope_path_for(old_fname, old_env, WIN_PATH_CAP))
		DeleteFileW(old_env);
	lock_fx();
	rg_ensure_loaded_locked();
	idx = rg_find(&g_rg_cache, old_fname);
	if (idx >= 0) {
		float db = g_rg_cache.items[idx].gain_db;

		if (idx + 1 < g_rg_cache.count)
			memmove(&g_rg_cache.items[idx],
				&g_rg_cache.items[idx + 1],
				(size_t)(g_rg_cache.count - idx - 1) *
				sizeof(*g_rg_cache.items));
		--g_rg_cache.count;
		rg_upsert(&g_rg_cache, new_fname, db);
		rg_save_locked(&g_rg_cache);
	}
	unlock_fx();
}

void win_audio_fx_on_delete(const wchar_t *track_fname)
{
	wchar_t env_path[WIN_PATH_CAP];
	int idx;

	if (!track_fname || !*track_fname)
		return;
	if (envelope_path_for(track_fname, env_path, WIN_PATH_CAP))
		DeleteFileW(env_path);
	lock_fx();
	if (_wcsicmp(g_active_env_track, track_fname) == 0) {
		free(g_active_env);
		g_active_env = NULL;
		g_active_env_len = 0;
		g_active_env_track[0] = L'\0';
	}
	rg_ensure_loaded_locked();
	idx = rg_find(&g_rg_cache, track_fname);
	if (idx >= 0) {
		if (idx + 1 < g_rg_cache.count)
			memmove(&g_rg_cache.items[idx],
				&g_rg_cache.items[idx + 1],
				(size_t)(g_rg_cache.count - idx - 1) *
				sizeof(*g_rg_cache.items));
		--g_rg_cache.count;
		rg_save_locked(&g_rg_cache);
	}
	unlock_fx();
}

void win_audio_fx_shutdown(void)
{
	ULONGLONG deadline = GetTickCount64() + 2000ULL;

	while (InterlockedCompareExchange(&g_fx_inflight, 0, 0) > 0 &&
	       GetTickCount64() < deadline)
		Sleep(25);
	win_audio_fx_clear_active_envelope();
	lock_fx();
	rg_free(&g_rg_cache);
	g_rg_loaded = false;
	unlock_fx();
}
