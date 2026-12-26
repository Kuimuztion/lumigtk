/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_BACKUP_H
#define LUMIGTK_WIN_BACKUP_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_common.h"

/*
 * struct win_update_check_res - 官方服务器检查更新结果载荷（主线程释放）
 */
struct win_update_check_res {
	bool	ok;
	bool	has_update;
	wchar_t	current_ver[32];
	wchar_t	latest_ver[32];
	wchar_t	summary[256];
	wchar_t	download_url[256];
};

/*
 * win_backup_export - 打包导出三端互通的 .lumibak 迁移包
 * @dst_path:      目标 .lumibak 路径
 * @include_audio: true 包含本地音频；false 仅包含配置/歌单/收藏/标签/统计/封面/歌词
 * @out_files:     可选输出写入文件数
 * @err_msg:       失败时的中文错误提示缓冲区
 * @err_cap:       err_msg 容量
 */
bool win_backup_export(const wchar_t *dst_path, bool include_audio,
		       int *out_files, wchar_t *err_msg, size_t err_cap);

/*
 * win_backup_import - 安全校验并导入 .lumibak 迁移包（自动阻断路径穿越）
 * @src_path:  源 .lumibak 路径
 * @out_files: 可选输出恢复文件数
 * @err_msg:   失败时的中文错误提示缓冲区
 * @err_cap:   err_msg 容量
 */
bool win_backup_import(const wchar_t *src_path, int *out_files,
		       wchar_t *err_msg, size_t err_cap);

/*
 * win_update_check_async - 异步请求 https://lumigtk.mikutrive.us.ci/api/overview 检查新版本
 * @hwnd: 接收 WM_APP_UPDATE_CHECK_DONE 的主窗口句柄
 */
bool win_update_check_async(HWND hwnd);

#endif /* LUMIGTK_WIN_BACKUP_H */
