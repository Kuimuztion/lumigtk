/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_POSTER_H
#define LUMIGTK_WIN_POSTER_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

#include "win_draw.h"
#include "win_meta.h"

/*
 * win_poster_export_lyrics - 纯本地离屏渲染 M3 莫奈配色高清歌词分享卡片 PNG (1080x1440)
 * @dst_png:    输出 PNG 完整路径
 * @title:      曲目标题
 * @cover_path: 可选封面图片路径（可为 NULL 或空串）
 * @lines:      最多 4 句精选歌词宽字符串数组
 * @line_count: 歌词行数
 * @pal:        当前 Material Design 3 莫奈配色板
 */
bool win_poster_export_lyrics(const wchar_t *dst_png, const wchar_t *title,
			      const wchar_t *cover_path,
			      const wchar_t *const *lines, int line_count,
			      const struct win_palette *pal);

/*
 * win_poster_export_stats - 纯本地离屏渲染 M3 莫奈配色听歌足迹海报 PNG (1080x1440)
 * @dst_png: 输出 PNG 完整路径
 * @summary: 本地听歌统计总览
 * @pal:     当前 Material Design 3 莫奈配色板
 */
bool win_poster_export_stats(const wchar_t *dst_png,
			     const struct win_stats_summary *summary,
			     const struct win_palette *pal);

#endif /* LUMIGTK_WIN_POSTER_H */
