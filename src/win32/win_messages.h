/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_MESSAGES_H
#define LUMIGTK_WIN_MESSAGES_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/*
 * 跨线程投递到主窗口的自定义消息编号：
 * - WM_APP_PLAYER_EOS:       wParam = (WPARAM)gen（播放代次），lParam = 0
 * - WM_APP_IMPORT_PROGRESS:  wParam = 0，lParam = struct win_import_prog *
 * - WM_APP_IMPORT_DONE:      wParam = 0，lParam = struct win_import_res *
 * - WM_APP_WALLPAPER_READY:  wParam = (WPARAM)req_id，
 *                            lParam = struct win_image_buf *
 * - WM_APP_YTDL_UPDATE_DONE: wParam = (WPARAM)ok，
 *                            lParam = wchar_t *（堆分配结果提示，主线程 free）
 * - WM_APP_PLAYER_READY:     wParam = (WPARAM)gen（播放代次），lParam = 0，
 *                            表示媒体拓扑就绪，可在主线程安全应用播放倍速
 * - WM_APP_OPT_PROGRESS:     wParam = 0，lParam = struct win_opt_prog *
 * - WM_APP_OPT_DONE:         wParam = 0，lParam = struct win_opt_done *
 * - WM_APP_PLAYER_ERROR:     wParam = (WPARAM)gen（播放代次），lParam = HRESULT
 */
#define WM_APP_PLAYER_EOS	(WM_APP + 1)
#define WM_APP_IMPORT_PROGRESS	(WM_APP + 2)
#define WM_APP_IMPORT_DONE	(WM_APP + 3)
#define WM_APP_WALLPAPER_READY	(WM_APP + 4)
#define WM_APP_YTDL_UPDATE_DONE	(WM_APP + 5)
#define WM_APP_PLAYER_READY	(WM_APP + 6)
#define WM_APP_OPT_PROGRESS	(WM_APP + 7)
#define WM_APP_OPT_DONE		(WM_APP + 8)
#define WM_APP_PLAYER_ERROR	(WM_APP + 9)

#endif /* LUMIGTK_WIN_MESSAGES_H */
