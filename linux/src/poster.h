/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_POSTER_H
#define LUMIGTK_POSTER_H

#include <stdbool.h>

#include "meta.h"
#include "monet.h"

/*
 * poster_export_lyrics - 纯本地 Cairo + Pango 渲染 1080x1440 M3 莫奈歌词卡片 PNG
 */
bool poster_export_lyrics(const char *dst_png, const char *title,
			  const char *cover_path, const char *const *lines,
			  int line_count, const struct monet_palette *pal);

/*
 * poster_export_stats - 纯本地 Cairo + Pango 渲染 1080x1440 M3 莫奈听歌足迹海报 PNG
 */
bool poster_export_stats(const char *dst_png,
			 const struct stats_summary *summary,
			 const struct monet_palette *pal);

#endif /* LUMIGTK_POSTER_H */
