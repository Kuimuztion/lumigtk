/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_AUDIO_FX_H
#define LUMIGTK_WIN_AUDIO_FX_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_common.h"

/*
 * struct win_audio_fx_ready - 异步响度与能量包络分析完成载荷
 */
struct win_audio_fx_ready {
	wchar_t		track_fname[WIN_PATH_CAP];
	float		gain_db;
	bool		has_gain;
	bool		has_envelope;
};

/*
 * struct win_trim_res - 异步无损裁剪结果载荷（主线程释放）
 */
struct win_trim_res {
	bool	ok;
	wchar_t	track_fname[WIN_PATH_CAP];
	wchar_t	message[256];
};

/*
 * win_audio_fx_envelopes_dir - 获取并确保创建 %LOCALAPPDATA%\lumigtk\envelopes
 */
bool win_audio_fx_envelopes_dir(wchar_t *out, size_t cap);

/*
 * win_audio_fx_get_gain_db - 查询曲目缓存的响度补偿 dB 值
 * @track_fname: 曲目文件名（不含目录）
 * @out_db:      输出补偿分贝值，范围 [-12.0, +8.0]
 *
 * 返回值: true 命中缓存；false 尚未分析。
 */
bool win_audio_fx_get_gain_db(const wchar_t *track_fname, float *out_db);

/*
 * win_audio_fx_db_to_linear - 将响度补偿 dB 换算为安全线性增益倍率 [0.15, 2.0]
 */
float win_audio_fx_db_to_linear(float gain_db);

/*
 * win_audio_fx_analyze_async - 在后台线程为当前曲目计算响度与 10Hz 音频能量包络
 * @hwnd:        接收 WM_APP_AUDIO_FX_READY 的主窗口句柄
 * @audio_path:  音频完整路径
 * @track_fname: 曲目文件名（不含目录）
 */
bool win_audio_fx_analyze_async(HWND hwnd, const wchar_t *audio_path,
				const wchar_t *track_fname);

/*
 * win_audio_fx_load_envelope - 将指定曲目的 10Hz 能量包络载入内存供实时采样
 * @track_fname: 曲目文件名（不含目录）
 *
 * 返回值: true 载入成功；false 无缓存包络。
 */
bool win_audio_fx_load_envelope(const wchar_t *track_fname);

/*
 * win_audio_fx_clear_active_envelope - 释放当前内存中的活跃能量包络
 */
void win_audio_fx_clear_active_envelope(void);

/*
 * win_audio_fx_sample_energy - 按当前播放毫秒数 O(1) 插值采样归一化能量 [0.0, 1.0]
 * @pos_ms: 当前播放位置（毫秒）
 */
float win_audio_fx_sample_energy(int64_t pos_ms);

/*
 * win_audio_fx_sample_waveform - 将当前活跃能量包络重采样为固定条数波形柱 [0.0, 1.0]
 * @out_bars: 输出浮点数组，长度 >= @bar_count
 * @bar_count: 目标波形柱数量（例如 48..120）
 *
 * 返回值: true 存在有效包络并已填充；false 无活跃包络。
 */
bool win_audio_fx_sample_waveform(float *out_bars, int bar_count);

/*
 * win_audio_fx_reload_cache - 备份恢复后强制失效内存中的响度表缓存
 */
void win_audio_fx_reload_cache(void);

/*
 * win_audio_fx_trim_async - 后台执行毫秒级无损裁剪（ffmpeg -c copy）并原子替换原文件
 * @hwnd:        接收 WM_APP_TRIM_DONE 的主窗口句柄
 * @audio_path:  原音频完整路径
 * @track_fname: 曲目文件名（不含目录）
 * @start_sec:   起始秒数（>= 0）
 * @end_sec:     结束秒数（> start_sec）
 */
bool win_audio_fx_trim_async(HWND hwnd, const wchar_t *audio_path,
			     const wchar_t *track_fname,
			     double start_sec, double end_sec);

/*
 * win_audio_fx_on_rename - 曲目重命名/换扩展名时迁移响度记录并清理旧包络
 */
void win_audio_fx_on_rename(const wchar_t *old_fname, const wchar_t *new_fname);

/*
 * win_audio_fx_on_delete - 曲目删除时清理对应响度记录与能量包络文件
 */
void win_audio_fx_on_delete(const wchar_t *track_fname);

/*
 * win_audio_fx_shutdown - 释放模块全局内存资源
 */
void win_audio_fx_shutdown(void);

#endif /* LUMIGTK_WIN_AUDIO_FX_H */
