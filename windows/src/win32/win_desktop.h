/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_DESKTOP_H
#define LUMIGTK_WIN_DESKTOP_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

#include "win_draw.h"

/* 桌面悬浮歌词窗口回传命令（WM_APP_FLOAT_LRC_CMD 的 wParam） */
enum win_float_lrc_cmd {
	WIN_FLRC_TOGGLE_LOCK = 1,
	WIN_FLRC_HIDE = 2,
};

/*
 * win_float_lrc_show - 显示或隐藏桌面悬浮歌词条（独立透明置顶分层窗口）
 */
void win_float_lrc_show(HWND owner, bool show, bool locked);

/*
 * win_float_lrc_set_locked - 设置桌面悬浮歌词条的鼠标穿透锁定状态
 */
void win_float_lrc_set_locked(bool locked);

/*
 * win_float_lrc_update - 刷新悬浮歌词文本（支持双语主行+译文）与当前 Monet 主题色
 */
void win_float_lrc_update(const wchar_t *primary, const wchar_t *trans,
			  const struct win_palette *pal);

/*
 * win_float_lrc_is_visible - 查询桌面悬浮歌词窗口当前是否可见
 */
bool win_float_lrc_is_visible(void);

/*
 * win_float_lrc_shutdown - 销毁悬浮歌词窗口并释放资源
 */
void win_float_lrc_shutdown(void);

#endif /* LUMIGTK_WIN_DESKTOP_H */
