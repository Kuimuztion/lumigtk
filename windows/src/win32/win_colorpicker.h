/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_COLORPICKER_H
#define LUMIGTK_WIN_COLORPICKER_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>

#include "win_draw.h"
#include "win_settings.h"

/*
 * win_rgb_to_hsv - 将 RGB (0..255) 转换为 HSV (h: 0..360, s: 0..1, v: 0..1)
 */
void win_rgb_to_hsv(const int rgb[3], float *out_h, float *out_s, float *out_v);

/*
 * win_hsv_to_rgb - 将 HSV (h: 0..360, s: 0..1, v: 0..1) 转换为 RGB (0..255)
 */
void win_hsv_to_rgb(float h, float s, float v, int out_rgb[3]);

/*
 * win_parse_hex_color - 解析 #RRGGBB 或 RRGGBB 十六进制颜色文本
 *
 * 返回值: true 解析成功并写入 out_rgb；false 格式非法。
 */
bool win_parse_hex_color(const wchar_t *raw, int out_rgb[3]);

/*
 * win_open_color_picker_dialog - 弹出 M3 自定义 HSV 主题色盘模态对话框
 * @owner:   父窗口句柄，非 NULL
 * @gfx:     全局共享图形工厂，非 NULL
 * @cfg:     当前主题配置（决定深浅模式与初始色），非 NULL
 * @out_rgb: 用户确认后输出的 RGB 种子色 (0..255)，非 NULL
 *
 * 提供 2D 饱和度/明度色板 + 360° 彩虹色相滑条 + HEX 输入框 + 实时 OKLCH 按钮预览。
 * 返回值: true 用户点击“应用配色”；false 用户取消。
 */
bool win_open_color_picker_dialog(HWND owner, struct win_gfx *gfx,
				  const struct win_settings *cfg,
				  int out_rgb[3]);

#endif /* LUMIGTK_WIN_COLORPICKER_H */
