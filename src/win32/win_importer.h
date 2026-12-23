/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_IMPORTER_H
#define LUMIGTK_WIN_IMPORTER_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>

#include "win_common.h"

/*
 * struct win_import_prog - 通过 WM_APP_IMPORT_PROGRESS 投递到主线程的进度载荷
 */
struct win_import_prog {
	double	fraction;
	wchar_t	text[128];
};

/*
 * struct win_import_res - 通过 WM_APP_IMPORT_DONE 投递到主线程的完成载荷
 */
struct win_import_res {
	bool	ok;
	wchar_t	message[512];
	wchar_t	audio_path[WIN_PATH_CAP];
};

/*
 * win_importer_extract_url - 从剪贴板或分享文本中提取首个受支持平台的视频链接
 *
 * 会遍历文本中全部 http(s):// 候选链接直至命中受支持平台（B 站/抖音/快手）。
 */
wchar_t *win_importer_extract_url(const wchar_t *text);

/*
 * win_importer_start - 在后台线程下载视频、抓取封面/字幕并转换为 M4A
 */
bool win_importer_start(HWND hwnd, const wchar_t *url);

/*
 * win_importer_start_ex - 支持可选起止时间裁剪的后台视频导入
 * @start_sec: 裁剪起始秒数（< 0 表示从头开始）
 * @end_sec:   裁剪结束秒数（<= 0 或 <= start_sec 表示到结尾）
 */
bool win_importer_start_ex(HWND hwnd, const wchar_t *url, double start_sec,
			   double end_sec);

/*
 * win_importer_cancel - 取消当前导入（终止正在运行的 yt-dlp 子进程）
 */
void win_importer_cancel(void);

/*
 * win_importer_update_ytdl - 在后台线程执行 yt-dlp -U 在线更新解析组件
 * @hwnd: 接收 WM_APP_YTDL_UPDATE_DONE 的主窗口句柄
 *
 * 返回值: true 后台更新线程已启动；false 创建线程失败。
 */
bool win_importer_update_ytdl(HWND hwnd);

#endif /* LUMIGTK_WIN_IMPORTER_H */
