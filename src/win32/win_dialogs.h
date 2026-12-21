/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_DIALOGS_H
#define LUMIGTK_WIN_DIALOGS_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_draw.h"
#include "win_settings.h"

/*
 * struct win_settings_info - 设置窗口展示的实时曲库与运行时状态快照
 */
struct win_settings_info {
	int		track_count;
	uint64_t	total_library_bytes;
	uint64_t	temp_cache_bytes;
	int		sleep_remaining_sec;
	int		sleep_selected_min;
	bool		has_cookies;
	bool		updating_ytdl;
};

/*
 * struct win_settings_callbacks - 设置窗口向主窗口派发事件的回调集合
 */
struct win_settings_callbacks {
	void	(*on_changed)(bool wallpaper_changed, bool persist, void *ctx);
	void	(*on_speed_changed)(double speed, void *ctx);
	void	(*on_keep_screen_changed)(bool keep_on, void *ctx);
	void	(*on_sleep_timer_select)(int minutes, void *ctx);
	void	(*on_import_local_audio)(void *ctx);
	void	(*on_clear_temp_cache)(void *ctx);
	void	(*on_import_cookies)(void *ctx);
	void	(*on_clear_cookies)(void *ctx);
	void	(*on_update_ytdl)(void *ctx);
	void	*ctx;
};

/*
 * win_pick_wallpaper - 弹出系统原生文件选择对话框选取壁纸图片
 */
bool win_pick_wallpaper(HWND owner, wchar_t *out, size_t cap);

/*
 * win_pick_local_audio - 弹出系统原生文件选择对话框选取本地音频文件
 */
bool win_pick_local_audio(HWND owner, wchar_t *out, size_t cap);

/*
 * win_pick_cookies_file - 弹出系统原生文件选择对话框选取 cookies.txt
 */
bool win_pick_cookies_file(HWND owner, wchar_t *out, size_t cap);

/*
 * win_pick_export_audio - 弹出系统原生保存对话框导出音频文件副本
 */
bool win_pick_export_audio(HWND owner, const wchar_t *default_name,
			   wchar_t *out, size_t cap);

/*
 * win_open_rename_dialog - 弹出 M3 风格模态重命名对话框
 */
bool win_open_rename_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const wchar_t *old_title, wchar_t *out_title,
			    size_t cap);

/*
 * win_open_delete_dialog - 弹出 M3 风格删除确认模态对话框
 *
 * 返回值: true 用户确认删除；false 用户取消。
 */
bool win_open_delete_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const wchar_t *track_title);

/*
 * win_open_import_dialog - 弹出 M3 风格导入音乐对话框（支持粘贴链接与选择本地音频）
 * @out_text:       输出用户输入的链接/分享口令文本
 * @cap:            输出缓冲区容量
 * @out_pick_local: 若用户点击“本地音频”，置为 true 并返回 false
 *
 * 返回值: true 用户点击“开始导入”并提供了文本；false 取消或转本地音频选择。
 */
bool win_open_import_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    wchar_t *out_text, size_t cap,
			    bool *out_pick_local);

/*
 * win_settings_open - 打开（或前置已有）可滚动 Direct2D 设置窗口
 */
void win_settings_open(HWND owner, struct win_gfx *gfx,
		       struct win_settings *cfg,
		       const struct win_settings_info *info,
		       const struct win_settings_callbacks *cbs);

/*
 * win_settings_refresh - 刷新已打开设置窗口的实时统计与状态（如定时倒计时）
 */
void win_settings_refresh(const struct win_settings_info *info);

/*
 * win_settings_close - 若设置窗口已打开则关闭之
 */
void win_settings_close(void);

#endif /* LUMIGTK_WIN_DIALOGS_H */
