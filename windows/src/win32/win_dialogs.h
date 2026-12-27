/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_DIALOGS_H
#define LUMIGTK_WIN_DIALOGS_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_backup.h"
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
	void	(*on_optimize_changed)(bool enabled, void *ctx);
	void	(*on_bitrate_changed)(int kbps, void *ctx);
	void	(*on_tray_changed)(bool enabled, void *ctx);
	void	(*on_hotkeys_changed)(bool enabled, void *ctx);
	void	(*on_replay_gain_changed)(bool enabled, void *ctx);
	void	(*on_eq_changed)(bool enabled, int preset, const int bands[5],
				 void *ctx);
	void	(*on_audio_reactive_changed)(bool enabled, void *ctx);
	void	(*on_crossfade_changed)(int ms, void *ctx);
	void	(*on_desktop_lyrics_changed)(bool enabled, void *ctx);
	void	(*on_desktop_lyrics_lock_changed)(bool locked, void *ctx);
	void	(*on_toggle_mini_mode)(void *ctx);
	void	(*on_open_stats)(void *ctx);
	void	(*on_export_stats_poster)(void *ctx);
	void	(*on_open_lan_sync)(void *ctx);
	void	(*on_export_backup)(void *ctx);
	void	(*on_import_backup)(void *ctx);
	void	(*on_check_update)(void *ctx);
	void	(*on_import_local_audio)(void *ctx);
	void	(*on_import_local_folder)(void *ctx);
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
 * win_pick_cover_image - 弹出系统原生文件选择对话框选取歌曲封面图片
 */
bool win_pick_cover_image(HWND owner, wchar_t *out, size_t cap);

/*
 * win_pick_lrc_file - 弹出系统原生文件选择对话框选取 .lrc 歌词文件
 */
bool win_pick_lrc_file(HWND owner, wchar_t *out, size_t cap);

/*
 * win_pick_local_audio - 弹出系统原生文件选择对话框选取本地音频文件
 */
bool win_pick_local_audio(HWND owner, wchar_t *out, size_t cap);

/*
 * win_pick_folder - 弹出系统原生文件夹选择框（用于整夹扫描导入本地音乐）
 */
bool win_pick_folder(HWND owner, wchar_t *out, size_t cap);

/*
 * win_pick_save_png - 弹出系统保存对话框选择 PNG 海报导出路径
 */
bool win_pick_save_png(HWND owner, const wchar_t *default_name,
		       wchar_t *out, size_t cap);

/*
 * win_open_lyrics_editor - 弹出应用内多行 LRC 歌词编辑模态窗口
 * @out_text: 输出新分配的 UTF-16 歌词全文（调用者 free），取消时置 NULL
 */
bool win_open_lyrics_editor(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const wchar_t *track_title,
			    const wchar_t *init_text, wchar_t **out_text);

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
 * win_pick_backup_save - 弹出系统保存对话框选择 .lumibak 导出路径
 */
bool win_pick_backup_save(HWND owner, wchar_t *out, size_t cap);

/*
 * win_pick_backup_open - 弹出系统打开对话框选择 .lumibak 迁移包文件
 */
bool win_pick_backup_open(HWND owner, wchar_t *out, size_t cap);

/*
 * win_open_name_dialog - 弹出通用 M3 风格单行文本输入模态对话框（新建/重命名）
 */
bool win_open_name_dialog(HWND owner, struct win_gfx *gfx,
			  const struct win_settings *cfg,
			  const wchar_t *dlg_title,
			  const wchar_t *init_text,
			  wchar_t *out_text, size_t cap);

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
 * win_open_import_dialog - 弹出 M3 风格导入音乐对话框（支持粘贴链接、可选裁剪与本地音频）
 * @out_text:       输出用户输入的链接/分享口令文本
 * @cap:            输出缓冲区容量
 * @out_pick_local: 若用户点击“本地音频”，置为 true 并返回 false
 * @out_start_sec:  可选输出裁剪起始秒数（未填时置为 -1.0）
 * @out_end_sec:    可选输出裁剪结束秒数（未填时置为 -1.0）
 *
 * 返回值: true 用户点击“开始导入”并提供了文本；false 取消或转本地音频选择。
 */
bool win_open_import_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    wchar_t *out_text, size_t cap,
			    bool *out_pick_local,
			    double *out_start_sec, double *out_end_sec);

/*
 * win_open_crop_dialog - 弹出 M3 风格可视化图片位置调整与裁剪模态窗口
 * @dlg_title:     窗口标题（如“调整歌单封面位置”）
 * @img_path:      源图片绝对路径
 * @target_aspect: 目标裁剪框宽高比（如 1.0 表示正方形，16.0/9.0 表示宽屏壁纸）
 * @circle_guide:  true 叠加圆形内切参考辅助线（适用于歌单/歌曲圆形封面）
 * @out_cx..ch:    输出源图归一化裁剪区域 [0..1]
 *
 * 返回值: true 用户点击“应用裁剪”；false 取消或图片解码失败。
 */
bool win_open_crop_dialog(HWND owner, struct win_gfx *gfx,
			  const struct win_settings *cfg,
			  const wchar_t *dlg_title, const wchar_t *img_path,
			  float target_aspect, bool circle_guide,
			  float *out_cx, float *out_cy,
			  float *out_cw, float *out_ch);

/*
 * win_open_update_dialog - 弹出版本更新详情窗口（展开完整更新日志 + 自动下载升级）
 * @info:               检查更新返回的完整结果载荷
 * @out_installer_path: 若已校验通过并准备安装，写入安装包绝对路径（主进程释锁退出前拉起）
 * @path_cap:           @out_installer_path 缓冲区宽字符容量
 */
void win_open_update_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const struct win_update_check_res *info,
			    wchar_t *out_installer_path, size_t path_cap);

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
 * win_settings_is_open - 查询设置窗口当前是否处于打开状态
 */
bool win_settings_is_open(void);

/*
 * win_settings_close - 若设置窗口已打开则关闭之
 */
void win_settings_close(void);

#endif /* LUMIGTK_WIN_DIALOGS_H */
