/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_SMTC_H
#define LUMIGTK_WIN_SMTC_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>

/*
 * enum win_smtc_cmd - 由系统媒体控制面板/蓝牙耳机/多媒体键投递的播放指令
 */
enum win_smtc_cmd {
	WIN_SMTC_PLAY = 1,
	WIN_SMTC_PAUSE = 2,
	WIN_SMTC_TOGGLE = 3,
	WIN_SMTC_NEXT = 4,
	WIN_SMTC_PREV = 5,
	WIN_SMTC_STOP = 6,
};

/*
 * win_smtc_init - 绑定主窗口并初始化 Windows 10/11 原生 SMTC 媒体控制
 * @hwnd: 主窗口句柄（接收 WM_APP_SMTC_CMD）
 *
 * 返回值: true SMTC 已激活；false 当前环境不支持（自动静默降级）。
 */
bool win_smtc_init(HWND hwnd);

/*
 * win_smtc_shutdown - 解除按钮监听并释放 SMTC COM 对象
 */
void win_smtc_shutdown(void);

/*
 * win_smtc_update_state - 同步播放状态到系统媒体控制面板
 * @playing: true 正在播放；false 暂停或停止
 * @stopped: true 完全停止（隐藏播放态）
 */
void win_smtc_update_state(bool playing, bool stopped);

/*
 * win_smtc_update_metadata - 更新系统媒体控制面板显示的曲目标题与封面
 * @title:      曲目标题（可为 NULL 或空串）
 * @cover_path: 本地封面图片绝对路径（可为 NULL 或空串）
 */
void win_smtc_update_metadata(const wchar_t *title, const wchar_t *cover_path);

#endif /* LUMIGTK_WIN_SMTC_H */
