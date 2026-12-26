/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_DESKTOP_EXT_H
#define LUMIGTK_DESKTOP_EXT_H

#include <gtk/gtk.h>
#include <stdbool.h>

#include "monet.h"

/*
 * float_lyrics_show - 显示或隐藏 Linux GTK4 原生悬浮歌词条窗口
 */
void float_lyrics_show(GtkApplication *app, bool show);

/*
 * float_lyrics_update - 刷新悬浮歌词文本（支持双语原文+译文）与当前 Monet 配色
 */
void float_lyrics_update(const char *primary, const char *trans,
			 const struct monet_palette *pal);

/*
 * float_lyrics_is_visible - 查询悬浮歌词窗口当前是否可见
 */
bool float_lyrics_is_visible(void);

/*
 * float_lyrics_shutdown - 关闭并释放悬浮歌词窗口资源
 */
void float_lyrics_shutdown(void);

#endif /* LUMIGTK_DESKTOP_EXT_H */
