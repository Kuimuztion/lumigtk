/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_BACKUP_H
#define LUMIGTK_WIN_BACKUP_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_common.h"

#define WIN_UPDATE_NOTES_CAP	8192

/*
 * struct win_update_check_res - 官方服务器检查更新结果载荷（主线程释放）
 * @ok:            是否成功连通官方服务器
 * @has_update:    远端版本是否高于当前版本
 * @current_ver:   当前本地版本（如 v1.4.3）
 * @latest_ver:    线上最新版本（如 v1.4.4）
 * @release_title: Release 标题（如 LumiGTK v1.4.4）
 * @published:     发布日期（如 2026-12-26）
 * @summary:       一行简明状态摘要
 * @release_notes: 完整更新内容说明（已转码为可读文本，供弹窗展开滚动阅读）
 * @download_url:  网页备用下载链接
 * @asset_name:    Windows 安装包文件名（如 LumiGTK-v1.4.4-windows-x64-setup.exe）
 * @asset_url:     官方直链 HTTPS 安装包地址
 * @asset_sha256:  官方 64 位 SHA-256 校验值（强制核验，防止供应链篡改）
 * @asset_size:    安装包预期字节大小
 */
struct win_update_check_res {
	bool		ok;
	bool		has_update;
	wchar_t		current_ver[32];
	wchar_t		latest_ver[32];
	wchar_t		release_title[128];
	wchar_t		published[32];
	wchar_t		summary[256];
	wchar_t		release_notes[WIN_UPDATE_NOTES_CAP];
	wchar_t		download_url[256];
	wchar_t		asset_name[128];
	wchar_t		asset_url[512];
	wchar_t		asset_sha256[65];
	uint64_t	asset_size;
};

/*
 * struct win_update_dl_prog - 自动更新下载实时进度（投递至更新弹窗）
 */
struct win_update_dl_prog {
	uint64_t	downloaded;
	uint64_t	total;
	wchar_t		status[160];
};

/*
 * struct win_update_dl_done - 自动更新下载与 SHA-256 校验完成载荷
 */
struct win_update_dl_done {
	bool	ok;
	bool	cancelled;
	wchar_t	installer_path[WIN_PATH_CAP];
	wchar_t	message[256];
};

/*
 * win_backup_export - 打包导出三端互通的 .lumibak 迁移包
 */
bool win_backup_export(const wchar_t *dst_path, bool include_audio,
		       int *out_files, wchar_t *err_msg, size_t err_cap);

/*
 * win_backup_import - 安全校验并导入 .lumibak 迁移包（自动阻断路径穿越、炸弹与非法后缀）
 */
bool win_backup_import(const wchar_t *src_path, int *out_files,
		       wchar_t *err_msg, size_t err_cap);

/*
 * win_update_check_async - 异步检查官方服务器新版本、完整更新说明与安装包校验元数据
 */
bool win_update_check_async(HWND hwnd);

/*
 * win_update_download_async - 后台下载官方 Windows 安装包并强制验证 SHA-256 与 PE 头
 */
bool win_update_download_async(HWND notify_hwnd, const wchar_t *asset_url,
			       const wchar_t *asset_name,
			       const wchar_t *expected_sha256,
			       uint64_t expected_size);

/*
 * win_update_cancel_download - 取消进行中的安装包下载
 */
void win_update_cancel_download(void);

/*
 * win_update_launch_installer - 以静默平滑升级模式启动已校验的安装程序
 *
 * 使用 CreateProcessW 独立传参（无 shell 拼接），安装结束后自动重启新版 LumiGTK。
 */
bool win_update_launch_installer(const wchar_t *installer_path);

#endif /* LUMIGTK_WIN_BACKUP_H */
