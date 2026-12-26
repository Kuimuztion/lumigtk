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
 * win_importer_extract_all_urls - 从粘贴文本中提取全部去重后的受支持平台链接（最多 30 条）
 * @out_urls:  输出宽字符串数组（调用者须 win_importer_free_urls）
 * @out_count: 输出提取到的链接数量
 */
void win_importer_extract_all_urls(const wchar_t *text, wchar_t ***out_urls,
				   int *out_count);

/*
 * win_importer_expand_playlist - 将 B 站多 P 视频或 YouTube 播放列表展开为子链接列表
 * @url:       原始视频或列表链接
 * @out_urls:  输出展开后的链接数组（若非多 P/列表则为空数组，调用者须释放）
 * @out_count: 输出子链接数量（> 1 表示命中多 P/列表）
 */
void win_importer_expand_playlist(const wchar_t *url, wchar_t ***out_urls,
				  int *out_count);

/*
 * win_importer_free_urls - 释放 win_importer_extract_all_urls/expand_playlist 数组
 */
void win_importer_free_urls(wchar_t **urls, int count);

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
