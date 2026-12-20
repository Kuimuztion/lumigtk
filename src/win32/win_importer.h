/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_IMPORTER_H
#define LUMIGTK_WIN_IMPORTER_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>

#include "win_common.h"

/*
 * struct win_import_prog - 通过 WM_APP_IMPORT_PROGRESS 投递到主线程的进度载荷
 * @fraction: 进度比例 [0.0, 1.0]
 * @text:     状态描述宽字符串
 *
 * 所有权: 工作线程 malloc 分配，主线程收到消息后 free()。
 */
struct win_import_prog {
	double	fraction;
	wchar_t	text[128];
};

/*
 * struct win_import_res - 通过 WM_APP_IMPORT_DONE 投递到主线程的完成载荷
 * @ok:         true 导入成功；false 失败
 * @message:    结果或错误提示宽字符串
 * @audio_path: 成功时为生成的 FLAC 完整路径，失败时为空串
 *
 * 所有权: 工作线程 malloc 分配，主线程收到消息后 free()。
 */
struct win_import_res {
	bool	ok;
	wchar_t	message[512];
	wchar_t	audio_path[WIN_PATH_CAP];
};

/*
 * win_importer_extract_url - 从剪贴板文本中提取首个受支持平台的视频链接
 * @text: UTF-16 剪贴板文本，可为 NULL
 *
 * 支持 B 站、抖音、快手及其短链。
 * 返回值: malloc 分配的 UTF-16 URL（调用者须 free()），无匹配则返回 NULL。
 */
wchar_t *win_importer_extract_url(const wchar_t *text);

/*
 * win_importer_start - 在后台线程下载视频并转换为 FLAC，通过消息回报进度与结果
 * @hwnd: 接收 WM_APP_IMPORT_PROGRESS 与 WM_APP_IMPORT_DONE 的主窗口句柄
 * @url:  待导入的视频链接（内部深拷贝）
 *
 * 返回值: true 后台线程已启动；false 内存不足或线程创建失败。
 */
bool win_importer_start(HWND hwnd, const wchar_t *url);

#endif /* LUMIGTK_WIN_IMPORTER_H */
