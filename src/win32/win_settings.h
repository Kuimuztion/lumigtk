/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_SETTINGS_H
#define LUMIGTK_WIN_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

#include "win_common.h"

enum win_theme_mode {
	WIN_THEME_LIGHT = 0,	/* 浅色主题 */
	WIN_THEME_DARK = 1,	/* 深色主题 */
};

/*
 * struct win_settings - 应用持久化配置与运行时配色
 * @mode:            浅色或深色主题
 * @wallpaper:       壁纸绝对路径（无壁纸时为空串）
 * @panel_alpha:     面板与标题栏不透明度，范围 [0.3, 1.0]
 * @play_mode:       播放模式：0 顺序，1 列表循环，2 单曲循环，3 随机
 * @autoplay_import: 导入完成后是否自动播放
 * @playback_speed:  播放倍速，范围 [0.5, 2.0]，默认 1.0
 * @keep_screen_on:  是否阻止系统熄屏/休眠，默认 false
 * @optimize_audio:  是否自动把曲库音频压缩为 128k AAC 并替换原文件，默认 true（可在 settings.ini 写 false 关闭）
 * @colors:          三色主题色板（主色种子、辅色、强调色，RGB 0..255）
 */
struct win_settings {
	enum win_theme_mode	mode;
	wchar_t			wallpaper[WIN_PATH_CAP];
	double			panel_alpha;
	int			play_mode;
	bool			autoplay_import;
	double			playback_speed;
	bool			keep_screen_on;
	bool			optimize_audio;
	int			colors[3][3];
};

/*
 * struct win_image_buf - 预乘 BGRA 位图缓冲（供异步加载后上传 Direct2D）
 */
struct win_image_buf {
	uint8_t		*pixels;
	uint32_t	width;
	uint32_t	height;
	uint32_t	stride;
};

/*
 * win_settings_load - 读取 %LOCALAPPDATA%\lumigtk\settings.ini（向后兼容旧版）
 */
void win_settings_load(struct win_settings *s);

/*
 * win_settings_save - 原子保存配置到 %LOCALAPPDATA%\lumigtk\settings.ini
 */
void win_settings_save(const struct win_settings *s);

/*
 * win_settings_set_wallpaper - 设置壁纸并利用 WIC 提取三色配色
 */
void win_settings_set_wallpaper(struct win_settings *s, const wchar_t *path);

/*
 * win_settings_clear_wallpaper - 清除当前壁纸路径（保留现有配色）
 */
void win_settings_clear_wallpaper(struct win_settings *s);

/*
 * win_track_order_load - 读取用户自定义曲目文件名顺序
 * @out_names: 输出堆分配的宽字符串数组（调用者须 win_track_order_free）
 * @out_count: 输出条目数量
 */
void win_track_order_load(wchar_t ***out_names, int *out_count);

/*
 * win_track_order_save - 原子保存用户自定义曲目文件名顺序
 * @names: 文件名（不含目录）数组
 * @count: 数量
 */
void win_track_order_save(const wchar_t *const *names, int count);

/*
 * win_track_order_free - 释放 win_track_order_load() 返回的数组
 */
void win_track_order_free(wchar_t **names, int count);

/*
 * win_decode_wallpaper - 通过 WIC 解码壁纸并等比缩放至 max_dim 以内
 */
bool win_decode_wallpaper(const wchar_t *path, uint32_t max_dim,
			  struct win_image_buf *out);

/*
 * win_image_free - 释放 win_decode_wallpaper() 分配的像素缓冲
 */
void win_image_free(struct win_image_buf *img);

#endif /* LUMIGTK_WIN_SETTINGS_H */
