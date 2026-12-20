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
 * @colors:          三色主题色板（主色、辅色、强调色，RGB 0..255）
 */
struct win_settings {
	enum win_theme_mode	mode;
	wchar_t			wallpaper[WIN_PATH_CAP];
	double			panel_alpha;
	int			play_mode;
	bool			autoplay_import;
	int			colors[3][3];
};

/*
 * struct win_image_buf - 预乘 BGRA 位图缓冲（供异步加载后上传 Direct2D）
 * @pixels: 32bpp PBGRA 像素数据，由 malloc 分配；调用者用 win_image_free 释放
 * @width:  宽度（像素）
 * @height: 高度（像素）
 * @stride: 每行字节数（width * 4）
 */
struct win_image_buf {
	uint8_t		*pixels;
	uint32_t	width;
	uint32_t	height;
	uint32_t	stride;
};

/*
 * win_settings_load - 读取 %LOCALAPPDATA%\lumigtk\settings.ini（兼容 GKeyFile）
 * @s: 目标配置结构体，非 NULL
 */
void win_settings_load(struct win_settings *s);

/*
 * win_settings_save - 原子保存配置到 %LOCALAPPDATA%\lumigtk\settings.ini
 * @s: 源配置结构体，非 NULL
 */
void win_settings_save(const struct win_settings *s);

/*
 * win_settings_set_wallpaper - 设置壁纸并利用 WIC 提取三色配色
 * @s:    目标配置结构体，非 NULL
 * @path: 壁纸宽字符绝对路径，非 NULL
 */
void win_settings_set_wallpaper(struct win_settings *s, const wchar_t *path);

/*
 * win_settings_clear_wallpaper - 清除当前壁纸路径（保留现有配色）
 * @s: 目标配置结构体，非 NULL
 */
void win_settings_clear_wallpaper(struct win_settings *s);

/*
 * win_decode_wallpaper - 通过 WIC 解码壁纸并等比缩放至 max_dim 以内
 * @path:    图片宽路径，非 NULL
 * @max_dim: 最长边像素上限（0 表示不缩放）
 * @out:     输出图像缓冲，非 NULL
 *
 * 线程安全: 可在已调用 CoInitializeEx 的工作线程中执行。
 * 返回值: true 成功；false 解码或缩放失败。
 */
bool win_decode_wallpaper(const wchar_t *path, uint32_t max_dim,
			  struct win_image_buf *out);

/*
 * win_image_free - 释放 win_decode_wallpaper() 分配的像素缓冲
 * @img: 图像缓冲指针，可为 NULL
 */
void win_image_free(struct win_image_buf *img);

#endif /* LUMIGTK_WIN_SETTINGS_H */
