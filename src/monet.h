/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_MONET_H
#define LUMIGTK_MONET_H

#include <stdbool.h>

/* 5 个与 Windows/Android 一致的精选 Monet 种子色 */
#define MONET_PRESET_COUNT	5

struct monet_rgba {
	double r;
	double g;
	double b;
	double a;
};

/*
 * struct monet_palette - Material Design 3 完整色调色板（OKLCH 推导）
 */
struct monet_palette {
	struct monet_rgba primary;
	struct monet_rgba on_primary;
	struct monet_rgba primary_container;
	struct monet_rgba on_primary_container;
	struct monet_rgba secondary_container;
	struct monet_rgba on_secondary_container;
	struct monet_rgba tertiary;
	struct monet_rgba tertiary_container;
	struct monet_rgba on_tertiary_container;
	struct monet_rgba error;
	struct monet_rgba on_error;
	struct monet_rgba surface;
	struct monet_rgba surface_lowest;
	struct monet_rgba surface_low;
	struct monet_rgba surface_container;
	struct monet_rgba surface_high;
	struct monet_rgba surface_highest;
	struct monet_rgba on_surface;
	struct monet_rgba on_surface_variant;
	struct monet_rgba outline;
	struct monet_rgba outline_variant;
};

/*
 * monet_preset_rgb - 获取第 idx 个内置预设种子色 RGB (0..255)
 */
void monet_preset_rgb(int idx, int out[3]);

/*
 * monet_swatch_color - 计算色块在深/浅模式下的自适应展示色（浅色 tone 76，深色 tone 52）
 */
struct monet_rgba monet_swatch_color(const int seed_rgb[3], bool dark);

/*
 * monet_compute_palette - 由单种子 RGB 与深浅模式推导完整 M3 色板
 */
void monet_compute_palette(const int seed_rgb[3], bool dark,
			   struct monet_palette *out);

/*
 * monet_extract_palette_from_image - 利用 GdkPixbuf 从图片提取三色 Monet 种子色板
 */
bool monet_extract_palette_from_image(const char *path, int out[3][3]);

#endif /* LUMIGTK_MONET_H */
