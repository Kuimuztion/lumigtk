/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_AUDIO_OPT_H
#define LUMIGTK_WIN_AUDIO_OPT_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_common.h"

/*
 * 音频体积优化模块版本号：
 * - 普通软件更新保持此版本号不变时，已记录的曲目绝不会重复转码；
 * - 仅当未来升级压缩策略/编码参数并递增此版本号后，才会对所有旧版记录
 *   与新增曲目重新执行体积优化。
 */
#define WIN_AUDIO_OPT_VERSION	1

/*
 * struct win_opt_prog - 曲库体积优化单步进度事件（主线程负责 free）
 * @done:      已完成数
 * @total:     待优化总数
 * @old_fname: 若发生扩展名变更（如 .flac -> .m4a），记录原文件名
 * @new_fname: 对应新文件名（便于主线程同步更新曲目排序与界面）
 * @text:      状态栏展示文本
 */
struct win_opt_prog {
	int		done;
	int		total;
	wchar_t		old_fname[WIN_PATH_CAP];
	wchar_t		new_fname[WIN_PATH_CAP];
	wchar_t		text[160];
};

/*
 * struct win_opt_done - 曲库体积优化完成汇总事件（主线程负责 free）
 * @optimized:     本次实际减小体积的曲目数
 * @skipped_busy:  因正在播放被延后的曲目数
 * @failed:        优化失败的曲目数
 * @bytes_saved:   本次累计释放字节数
 */
struct win_opt_done {
	int		optimized;
	int		skipped_busy;
	int		failed;
	uint64_t	bytes_saved;
};

/*
 * win_audio_opt_set_bitrate - 设置 AAC 压缩目标码率（128 / 192 / 256 kbps）
 */
void win_audio_opt_set_bitrate(int kbps);

/*
 * win_audio_opt_get_bitrate - 读取当前 AAC 目标码率（128 / 192 / 256 kbps）
 */
int win_audio_opt_get_bitrate(void);

/*
 * win_audio_opt_remux_m4a_cancelable - 零重编码快速封装 AAC/M4S 音轨为 M4A
 * @src_path: 源音频流路径（如 B 站 DASH .m4s / .m4a），非 NULL
 * @dst_path: 目标 .m4a 路径，非 NULL
 * @err_out:  可选错误输出缓冲（调用方 free）
 *
 * 返回值: true 封装成功且产物有效；false 失败（调用方可回退重编码）。
 */
bool win_audio_opt_remux_m4a_cancelable(const wchar_t *src_path,
					const wchar_t *dst_path,
					char **err_out);

/*
 * win_audio_opt_encode_m4a - 使用 ffmpeg 将任意音视频源转码为高压缩比 M4A
 * @src_path: 源文件路径（音频或视频），非 NULL
 * @dst_path: 目标 .m4a 路径，非 NULL
 * @err_out:  可选输出错误详情缓冲（调用方 free）
 *
 * 返回值: true 转码成功且目标文件有效；false 失败。
 */
bool win_audio_opt_encode_m4a(const wchar_t *src_path, const wchar_t *dst_path,
			      char **err_out);

/*
 * win_audio_opt_encode_m4a_cancelable - 同 win_audio_opt_encode_m4a，但可被
 * win_run_cancel 终止（供在线导入转换阶段取消使用）
 */
bool win_audio_opt_encode_m4a_cancelable(const wchar_t *src_path,
					 const wchar_t *dst_path,
					 char **err_out);

/*
 * win_audio_opt_encode_m4a_range_cancelable - 支持可选起止时间裁剪的可取消转码
 * @start_sec: 起始秒数（< 0 表示从头开始）
 * @end_sec:   结束秒数（<= 0 或 <= start_sec 表示到结尾）
 */
bool win_audio_opt_encode_m4a_range_cancelable(const wchar_t *src_path,
					       const wchar_t *dst_path,
					       double start_sec,
					       double end_sec,
					       char **err_out);

/*
 * win_audio_opt_mark_current - 将曲库内指定文件登记为当前优化模块版本
 * @audio_path: 曲库中音频完整路径，非 NULL
 *
 * 用于在线导入直接生成已优化音频后登记记录，避免后台再次重编码。
 */
void win_audio_opt_mark_current(const wchar_t *audio_path);

/*
 * win_audio_opt_rename_record - 曲目重命名时同步更新优化记录表中的文件名
 * @old_fname: 原文件名（不含目录）
 * @new_fname: 新文件名（不含目录）
 */
void win_audio_opt_rename_record(const wchar_t *old_fname,
				 const wchar_t *new_fname);

/*
 * win_audio_opt_remove_record - 删除曲目时同步移除对应的优化记录
 * @fname: 文件名（不含目录）
 */
void win_audio_opt_remove_record(const wchar_t *fname);

/*
 * win_audio_opt_set_playing - 更新当前正在播放的音频路径供后台优化实时避让
 * @playing_path: 当前播放路径，停止播放时传 NULL 或空串
 */
void win_audio_opt_set_playing(const wchar_t *playing_path);

/*
 * win_audio_opt_start_library - 异步扫描曲库并优化未达当前版本的音频文件
 * @hwnd:         接收 WM_APP_OPT_PROGRESS / WM_APP_OPT_DONE 的主窗口
 * @playing_path: 当前正在播放的音频完整路径（可为 NULL 或空串，将自动避让）
 *
 * 返回值: true 已启动后台优化线程；false 正在运行或启动失败。
 */
bool win_audio_opt_start_library(HWND hwnd, const wchar_t *playing_path);

/*
 * win_audio_opt_is_running - 查询后台曲库体积优化线程是否正在运行
 */
bool win_audio_opt_is_running(void);

/*
 * win_audio_opt_request_stop - 通知后台优化线程尽快安全结束（如应用退出前）
 */
void win_audio_opt_request_stop(void);

/*
 * win_audio_opt_shutdown_wait - 请求停止并有界等待后台优化线程完成当前落盘
 */
void win_audio_opt_shutdown_wait(DWORD timeout_ms);

#endif /* LUMIGTK_WIN_AUDIO_OPT_H */
