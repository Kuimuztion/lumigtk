/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_COMMON_H
#define LUMIGTK_WIN_COMMON_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

#define WIN_APP_NAME		L"lumigtk"
#define WIN_PATH_CAP		1024

/*
 * win_utf8_to_wide - 将 UTF-8 字符串转换为新分配的 UTF-16 宽字符串
 * @s: 源 UTF-8 字符串，可为 NULL
 *
 * 返回值: malloc 分配的宽字符串（调用者 free()），失败或 NULL 时返回 NULL。
 */
wchar_t *win_utf8_to_wide(const char *s);

/*
 * win_wide_to_utf8 - 将 UTF-16 宽字符串转换为新分配的 UTF-8 字符串
 * @w: 源宽字符串，可为 NULL
 *
 * 返回值: malloc 分配的 UTF-8 字符串（调用者 free()），失败返回 NULL。
 */
char *win_wide_to_utf8(const wchar_t *w);

/*
 * win_ensure_dir - 递归创建目录（若已存在则直接成功）
 * @path: 目标目录宽路径，非 NULL
 *
 * 返回值: true 目录可用；false 创建失败。
 */
bool win_ensure_dir(const wchar_t *path);

/*
 * win_config_dir - 获取并确保创建 %LOCALAPPDATA%\lumigtk
 * @out: 输出缓冲区，非 NULL
 * @cap: 缓冲区容量（wchar_t 个数）
 *
 * 返回值: true 成功；false 失败。
 */
bool win_config_dir(wchar_t *out, size_t cap);

/*
 * win_audio_dir - 获取并确保创建 %LOCALAPPDATA%\lumigtk\audio
 * @out: 输出缓冲区，非 NULL
 * @cap: 缓冲区容量（wchar_t 个数）
 *
 * 返回值: true 成功；false 失败。
 */
bool win_audio_dir(wchar_t *out, size_t cap);

/*
 * win_tmp_video_dir - 获取并确保创建 %TEMP%\lumigtk\video
 * @out: 输出缓冲区，非 NULL
 * @cap: 缓冲区容量（wchar_t 个数）
 *
 * 返回值: true 成功；false 失败。
 */
bool win_tmp_video_dir(wchar_t *out, size_t cap);

/*
 * win_tmp_work_dir - 获取并确保创建 %TEMP%\lumigtk\work
 * @out: 输出缓冲区，非 NULL
 * @cap: 缓冲区容量（wchar_t 个数）
 *
 * 返回值: true 成功；false 失败。
 */
bool win_tmp_work_dir(wchar_t *out, size_t cap);

/*
 * win_cookies_path - 查询可选的 %LOCALAPPDATA%\lumigtk\cookies.txt
 * @out: 输出缓冲区，非 NULL
 * @cap: 缓冲区容量（wchar_t 个数）
 *
 * 返回值: true 文件存在且路径已写入 @out；false 不存在。
 */
bool win_cookies_path(wchar_t *out, size_t cap);

/*
 * win_file_exists - 判断路径是否存在
 * @path: 宽字符串路径，非 NULL
 *
 * 返回值: true 存在；false 不存在。
 */
bool win_file_exists(const wchar_t *path);

/*
 * win_is_regular_file - 判断路径是否为常规文件（非目录）
 * @path: 宽字符串路径，非 NULL
 *
 * 返回值: true 是常规文件；false 否则。
 */
bool win_is_regular_file(const wchar_t *path);

/*
 * win_sanitize_filename - 清理 Windows 文件名中的非法字符与保留设备名
 * @src: 原始名称（不含扩展名），可为 NULL
 * @dst: 输出缓冲区，非 NULL
 * @cap: 缓冲区容量（wchar_t 个数）
 *
 * 将 <>:"/\|?* 与控制字符替换为 '_'，去除首尾空白及尾部 '.'，
 * 命中 CON/NUL/COM1 等保留名时添加前缀 '_'。
 */
void win_sanitize_filename(const wchar_t *src, wchar_t *dst, size_t cap);

/*
 * win_tail_utf8 - 截取 UTF-8 文本末尾不超过 max 字节并去首尾空白
 * @s:   源字符串，可为 NULL
 * @max: 最大字节数
 *
 * 返回值: malloc 分配的字符串，调用者须 free()。
 */
char *win_tail_utf8(const char *s, size_t max);

/*
 * win_last_line_utf8 - 提取多行文本最后一行非空内容（去除首尾空白）
 * @s: 源字符串，可为 NULL
 *
 * 返回值: malloc 分配的字符串，调用者须 free()。
 */
char *win_last_line_utf8(const char *s);

/*
 * win_error_msg - 构造带截断详情的 UTF-8 错误提示
 * @prefix: 错误前缀，非 NULL
 * @err:    原始错误文本，可为 NULL
 *
 * 返回值: malloc 分配的宽字符串，调用者须 free()。
 */
wchar_t *win_error_msg(const wchar_t *prefix, const char *err);

/* 逐行读取子进程输出时的回调（在调用线程执行，UTF-8 行内容） */
typedef void (*win_line_fn)(const char *line, void *data);

/*
 * win_run_command - 静默同步执行子进程并捕获合并后的 UTF-8 输出
 * @argv:    以 NULL 结尾的宽字符参数数组，非 NULL
 * @out_buf: 输出缓冲区指针（调用者须 free()），可为 NULL
 *
 * 自动附加 CREATE_NO_WINDOW 与 PYTHONUTF8=1 / PYTHONIOENCODING=utf-8。
 * 返回值: true 进程正常退出（退出码 0）；false 启动失败或非零退出。
 */
bool win_run_command(const wchar_t *const *argv, char **out_buf);

/*
 * win_run_streamed - 静默执行子进程并逐行回调合并后的 stdout/stderr
 * @argv:    以 NULL 结尾的宽字符参数数组，非 NULL
 * @on_line: 每行输出回调，可为 NULL
 * @data:    透传给 @on_line 的上下文指针
 * @tail:    返回末尾最多 400 字节 UTF-8 文本（调用者须 free()），可为 NULL
 *
 * 返回值: true 进程正常退出（退出码 0）；false 启动失败或非零退出。
 */
bool win_run_streamed(const wchar_t *const *argv, win_line_fn on_line,
		      void *data, char **tail);

#endif /* LUMIGTK_WIN_COMMON_H */
