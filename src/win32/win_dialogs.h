/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_DIALOGS_H
#define LUMIGTK_WIN_DIALOGS_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

#include "win_draw.h"
#include "win_settings.h"

/* 设置发生变更时的回调（wallpaper_changed 表示需要重新异步加载壁纸位图） */
typedef void (*win_settings_changed_fn)(bool wallpaper_changed, void *ctx);

/*
 * win_pick_wallpaper - 弹出系统原生文件选择对话框选取壁纸图片
 * @owner: 父窗口句柄，可为 NULL
 * @out:   输出选中的图片宽路径，非 NULL
 * @cap:   输出缓冲区容量（wchar_t 个数）
 *
 * 返回值: true 用户确认选择了文件；false 用户取消或失败。
 */
bool win_pick_wallpaper(HWND owner, wchar_t *out, size_t cap);

/*
 * win_open_rename_dialog - 弹出 M3 风格模态重命名对话框
 * @owner:     父窗口句柄，非 NULL
 * @gfx:       全局共享图形工厂，非 NULL
 * @cfg:       当前主题配置（推导 Monet 深浅色板），非 NULL
 * @old_title: 原曲目名（不含 .flac），非 NULL
 * @out_title: 输出用户输入的新名称，非 NULL
 * @cap:       输出缓冲区容量（wchar_t 个数）
 *
 * 返回值: true 用户点击确定或回车；false 用户取消。
 */
bool win_open_rename_dialog(HWND owner, struct win_gfx *gfx,
			    const struct win_settings *cfg,
			    const wchar_t *old_title, wchar_t *out_title,
			    size_t cap);

/*
 * win_settings_open - 打开（或前置已有）Direct2D 设置窗口
 * @owner:      主窗口句柄，非 NULL
 * @gfx:        全局共享图形工厂，非 NULL
 * @cfg:        配置结构体指针（在窗口内直接修改），非 NULL
 * @on_changed: 设置变化时的通知回调，非 NULL
 * @ctx:        透传给 @on_changed 的上下文指针
 */
void win_settings_open(HWND owner, struct win_gfx *gfx,
		       struct win_settings *cfg,
		       win_settings_changed_fn on_changed, void *ctx);

/*
 * win_settings_close - 若设置窗口已打开则关闭之
 */
void win_settings_close(void);

#endif /* LUMIGTK_WIN_DIALOGS_H */
