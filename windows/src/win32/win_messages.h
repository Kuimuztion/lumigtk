/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_MESSAGES_H
#define LUMIGTK_WIN_MESSAGES_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/*
 * 跨线程投递到主窗口的自定义消息编号：
 * - WM_APP_PLAYER_EOS:         wParam = (WPARAM)gen（播放代次），lParam = 0
 * - WM_APP_IMPORT_PROGRESS:    wParam = 0，lParam = struct win_import_prog *
 * - WM_APP_IMPORT_DONE:        wParam = 0，lParam = struct win_import_res *
 * - WM_APP_WALLPAPER_READY:    wParam = (WPARAM)req_id，
 *                              lParam = struct win_image_buf *
 * - WM_APP_YTDL_UPDATE_DONE:   wParam = (WPARAM)ok，
 *                              lParam = wchar_t *（堆分配结果提示，主线程 free）
 * - WM_APP_PLAYER_READY:       wParam = (WPARAM)gen（播放代次），lParam = 0，
 *                              表示媒体拓扑就绪，可在主线程安全应用播放倍速与定位
 * - WM_APP_OPT_PROGRESS:       wParam = 0，lParam = struct win_opt_prog *
 * - WM_APP_OPT_DONE:           wParam = 0，lParam = struct win_opt_done *
 * - WM_APP_PLAYER_ERROR:       wParam = (WPARAM)gen（播放代次），lParam = HRESULT
 * - WM_APP_COVER_READY:        wParam = (WPARAM)req_id，
 *                              lParam = struct win_cover_load_res *
 * - WM_APP_LYRICS_FETCH_DONE:  wParam = (WPARAM)ok，
 *                              lParam = struct win_lyrics_fetch_res *
 * - WM_APP_SMTC_CMD:           wParam = enum win_smtc_cmd，lParam = 0
 * - WM_APP_TRAY_ICON:          系统托盘回调消息
 * - WM_APP_THUMB_READY:        wParam = (WPARAM)req_gen，
 *                              lParam = struct win_thumb_res *（异步缩略图）
 */
#define WM_APP_PLAYER_EOS		(WM_APP + 1)
#define WM_APP_IMPORT_PROGRESS		(WM_APP + 2)
#define WM_APP_IMPORT_DONE		(WM_APP + 3)
#define WM_APP_WALLPAPER_READY		(WM_APP + 4)
#define WM_APP_YTDL_UPDATE_DONE		(WM_APP + 5)
#define WM_APP_PLAYER_READY		(WM_APP + 6)
#define WM_APP_OPT_PROGRESS		(WM_APP + 7)
#define WM_APP_OPT_DONE			(WM_APP + 8)
#define WM_APP_PLAYER_ERROR		(WM_APP + 9)
#define WM_APP_COVER_READY		(WM_APP + 10)
#define WM_APP_LYRICS_FETCH_DONE	(WM_APP + 11)
#define WM_APP_SMTC_CMD			(WM_APP + 12)
#define WM_APP_TRAY_ICON		(WM_APP + 13)
#define WM_APP_THUMB_READY		(WM_APP + 14)
#define WM_APP_LOCAL_IMPORT_DONE	(WM_APP + 15)
#define WM_APP_AUDIO_FX_READY		(WM_APP + 16)
#define WM_APP_TRIM_DONE		(WM_APP + 17)
#define WM_APP_UPDATE_CHECK_DONE	(WM_APP + 18)
#define WM_APP_LAN_SYNC_DONE		(WM_APP + 19)
#define WM_APP_FLOAT_LRC_CMD		(WM_APP + 20)
#define WM_APP_UPDATE_DL_PROGRESS	(WM_APP + 21)
#define WM_APP_UPDATE_DL_DONE		(WM_APP + 22)
#define WM_APP_BACKUP_DONE		(WM_APP + 23)

#endif /* LUMIGTK_WIN_MESSAGES_H */
