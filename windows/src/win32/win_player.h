/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_PLAYER_H
#define LUMIGTK_WIN_PLAYER_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * win_player_init - 初始化 Media Foundation 播放后端并绑定消息目标窗口
 * @notify_hwnd: 接收 WM_APP_PLAYER_EOS 的主窗口句柄，可为 NULL
 *
 * 返回值: true 成功；false COM 或 Media Foundation 启动失败。
 * 线程安全: 否，须在主线程调用。
 */
bool win_player_init(HWND notify_hwnd);

/*
 * win_player_shutdown - 停止播放并释放 Media Foundation 资源
 *
 * 线程安全: 否，须在主线程调用。
 */
void win_player_shutdown(void);

/*
 * win_player_is_current_gen - 校验 WM_APP_PLAYER_EOS 携带的播放代次是否有效
 * @gen: 消息中 wParam 传入的播放代次
 *
 * 返回值: true 为当前曲目的有效结束事件；false 为切歌或停止前的过期事件。
 */
bool win_player_is_current_gen(uintptr_t gen);

/*
 * win_player_open - 打开并立即播放本地宽字符路径音频（支持 FLAC/MP3/M4A/WAV 等）
 * @path: UTF-16 音频文件路径，非 NULL
 *
 * 自动应用当前已设置的播放倍速、音量与静音状态。
 * 返回值: true 已开始播放；false 打开或启动失败。
 * 线程安全: 否，须在主线程调用。
 */
bool win_player_open(const wchar_t *path);

/*
 * win_player_open_at - 打开本地音频并在就绪后定位到指定位置（可选以暂停态载入）
 * @path:         UTF-16 音频文件路径，非 NULL
 * @start_ns:     初始定位位置（纳秒），<= 0 表示从头开始
 * @start_paused: true 载入并停留在目标位置；false 立即开始播放
 */
bool win_player_open_at(const wchar_t *path, int64_t start_ns,
			bool start_paused);

/*
 * win_player_toggle - 在播放与暂停之间切换状态
 */
void win_player_toggle(void);

/*
 * win_player_play - 若当前已暂停则恢复播放
 */
void win_player_play(void);

/*
 * win_player_pause - 若正在播放则立即暂停（用于睡眠定时触发）
 */
void win_player_pause(void);

/*
 * win_player_stop - 停止当前播放并立即释放底层文件句柄
 */
void win_player_stop(void);

/*
 * win_player_is_playing - 查询当前是否处于播放状态
 *
 * 返回值: true 正在播放；false 已暂停或已停止。
 */
bool win_player_is_playing(void);

/*
 * win_player_position - 查询当前播放位置（纳秒），不可用时返回 -1
 */
int64_t win_player_position(void);

/*
 * win_player_duration - 查询当前曲目精确时长（纳秒），不可用时返回 -1
 */
int64_t win_player_duration(void);

/*
 * win_player_seek - 跳转到指定播放位置
 * @ns: 目标位置（纳秒），自动钳制至 [0, duration]
 */
void win_player_seek(int64_t ns);

/*
 * win_player_set_volume - 设置应用内音量（跨曲目保持，范围 [0.0, 1.0]）
 */
void win_player_set_volume(float vol);

/*
 * win_player_get_volume - 查询当前应用内音量 [0.0, 1.0]
 */
float win_player_get_volume(void);

/*
 * win_player_set_mute - 设置静音状态（跨曲目保持）
 * @mute: true 静音；false 恢复发声
 */
void win_player_set_mute(bool mute);

/*
 * win_player_is_muted - 查询当前是否处于用户静音状态
 */
bool win_player_is_muted(void);

/*
 * win_player_set_drag_mute - 拖拽进度条期间的临时静音，不影响用户静音状态
 */
void win_player_set_drag_mute(bool drag_mute);

/*
 * win_player_set_speed - 设置播放倍速（跨曲目保持，范围 [0.5, 2.0]）
 * @speed: 目标播放倍速（如 0.75f, 1.0f, 1.25f, 1.5f, 2.0f）
 *
 * 返回值: true 底层接受速率或已记录待下次播放应用；false 当前媒体不支持该速率。
 */
bool win_player_set_speed(float speed);

/*
 * win_player_on_ready - 收到 WM_APP_PLAYER_READY 后在主线程补应用播放倍速
 * @gen: 消息中 wParam 传入的播放代次
 */
void win_player_on_ready(uintptr_t gen);

/*
 * win_player_get_speed - 查询当前播放倍速
 */
float win_player_get_speed(void);

/*
 * win_player_set_gain_linear - 设置当前曲目响度均衡线性增益倍率（[0.15, 2.0]）
 */
void win_player_set_gain_linear(float gain);

/*
 * win_player_set_fade_factor - 设置淡入淡出过渡音量因子（[0.0, 1.0]）
 */
void win_player_set_fade_factor(float factor);

/*
 * win_player_set_eq - 设置原生 5 段参数均衡器开关与频段增益 [-12, +12] dB
 * 频段中心频率：60Hz / 230Hz / 910Hz / 3.6kHz / 14kHz。
 */
void win_player_set_eq(bool enabled, const int bands_db[5]);

#endif /* LUMIGTK_WIN_PLAYER_H */
