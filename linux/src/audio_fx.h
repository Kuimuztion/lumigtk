/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_AUDIO_FX_H
#define LUMIGTK_AUDIO_FX_H

#include <stdbool.h>
#include <stdint.h>

typedef void (*audio_fx_ready_fn)(const char *track_fname, float gain_db,
				  bool has_gain, bool has_env, void *data);
typedef void (*audio_trim_done_fn)(bool ok, const char *track_fname,
				   const char *message, void *data);

/*
 * audio_fx_envelopes_dir - 获取并确保创建 ~/.config/lumigtk/envelopes
 */
char *audio_fx_envelopes_dir(void);

/*
 * audio_fx_get_gain_db - 查询单曲缓存的响度补偿 dB 值
 */
bool audio_fx_get_gain_db(const char *track_fname, float *out_db);

/*
 * audio_fx_db_to_linear - 将响度 dB 换算为安全线性倍率 [0.15, 2.0]
 */
double audio_fx_db_to_linear(float gain_db);

/*
 * audio_fx_analyze_async - 后台线程计算曲目响度 dB 与 10Hz 归一化音频能量包络
 */
bool audio_fx_analyze_async(const char *audio_path, const char *track_fname,
			    audio_fx_ready_fn cb, void *data);

/*
 * audio_fx_load_envelope - 将曲目 10Hz 能量包络载入内存供实时 O(1) 采样
 */
bool audio_fx_load_envelope(const char *track_fname);

/*
 * audio_fx_clear_active_envelope - 释放当前内存中的活跃能量包络
 */
void audio_fx_clear_active_envelope(void);

/*
 * audio_fx_sample_energy - 按当前播放毫秒数插值采样能量 [0.0, 1.0]
 */
double audio_fx_sample_energy(int64_t pos_ms);

/*
 * audio_fx_sample_waveform - 将当前活跃能量包络重采样为固定条数波形柱 [0.0, 1.0]
 */
bool audio_fx_sample_waveform(double *out_bars, int bar_count);

/*
 * audio_fx_reload_cache - 备份恢复后强制失效内存中的响度表缓存
 */
void audio_fx_reload_cache(void);

/*
 * audio_fx_trim_async - 后台执行毫秒级无损裁剪（ffmpeg -c copy）并原子替换原文件
 */
bool audio_fx_trim_async(const char *audio_path, const char *track_fname,
			 double start_sec, double end_sec,
			 audio_trim_done_fn cb, void *data);

/*
 * audio_fx_on_rename - 曲目重命名/换扩展名时迁移响度记录并清理旧包络
 */
void audio_fx_on_rename(const char *old_fname, const char *new_fname);

/*
 * audio_fx_on_delete - 曲目删除时清理对应响度记录与能量包络
 */
void audio_fx_on_delete(const char *track_fname);

/*
 * audio_fx_shutdown - 释放模块全局内存
 */
void audio_fx_shutdown(void);

#endif /* LUMIGTK_AUDIO_FX_H */
