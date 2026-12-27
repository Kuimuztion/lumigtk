/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_LYRICS_H
#define LUMIGTK_WIN_LYRICS_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_common.h"

#define WIN_LYRIC_MAX_WORDS	48

/*
 * struct win_lyric_line - 单条带时间轴歌词（支持原文 + 双语翻译 + ELRC 逐字时间戳）
 * @time_ms:    歌词触发时间戳（毫秒，已应用 offset_ms）
 * @text:       主歌词文本（已清除 <mm:ss.xx> 标记）
 * @trans:      可选双语翻译文本（无翻译时为空串）
 * @word_count: ELRC 逐字时间戳节点数（0 表示普通行级 LRC）
 * @word_ms:    各逐字节点时间戳（毫秒）
 * @word_pos:   各节点对应 text 中的字符偏移
 */
struct win_lyric_line {
	int64_t	time_ms;
	wchar_t	text[256];
	wchar_t	trans[256];
	int	word_count;
	int64_t	word_ms[WIN_LYRIC_MAX_WORDS];
	int	word_pos[WIN_LYRIC_MAX_WORDS];
};

/*
 * struct win_lyrics_doc - 曲目完整歌词文档（纯音乐时 count == 0）
 */
struct win_lyrics_doc {
	struct win_lyric_line	*lines;
	int			count;
	int			cap;
	int			offset_ms;
};

/*
 * struct win_lyrics_fetch_res - 异步在线匹配歌词结果（主线程释放）
 */
struct win_lyrics_fetch_res {
	bool	ok;
	wchar_t	track_fname[WIN_PATH_CAP];
	wchar_t	message[256];
};

/*
 * win_lyrics_dir - 获取并确保创建 %LOCALAPPDATA%\lumigtk\lyrics
 */
bool win_lyrics_dir(wchar_t *out, size_t cap);

/*
 * win_lyrics_free - 释放歌词文档内存
 */
void win_lyrics_free(struct win_lyrics_doc *doc);

/*
 * win_lyrics_load - 为曲目加载歌词（优先 lyrics 目录，其次音频同目录同名 .lrc）
 *
 * 对纯音乐友好：未找到或无有效时间轴行时安静返回 false，不报错。
 */
bool win_lyrics_load(const wchar_t *audio_path, const wchar_t *track_fname,
		     struct win_lyrics_doc *out);

/*
 * win_lyrics_active_index - 按当前播放毫秒数查找正在高亮的歌词行下标
 *
 * 返回值: 有效行下标 [0, count)；若尚未到达首句或无歌词则返回 -1。
 */
int win_lyrics_active_index(const struct win_lyrics_doc *doc, int64_t pos_ms);

/*
 * win_lyrics_line_progress - 计算指定歌词行在 pos_ms 处的逐字扫色进度 [0.0, 1.0]
 * 优先按 ELRC <mm:ss.xx> 节点精准插值；普通 LRC 按本行至下一行时长平滑推进。
 */
float win_lyrics_line_progress(const struct win_lyrics_doc *doc, int idx,
			       int64_t pos_ms);

/*
 * win_lyrics_read_raw - 读取曲目当前 .lrc 原文（UTF-16 堆串，调用者 free）
 */
wchar_t *win_lyrics_read_raw(const wchar_t *audio_path,
			     const wchar_t *track_fname);

/*
 * win_lyrics_save_raw - 原子保存应用内编辑后的 .lrc 文本到托管歌词目录
 */
bool win_lyrics_save_raw(const wchar_t *track_fname, const wchar_t *raw_lrc);

/*
 * win_lyrics_import_lrc - 复制用户选择的 .lrc 文件到程序 lyrics 目录
 */
bool win_lyrics_import_lrc(const wchar_t *track_fname,
			   const wchar_t *src_lrc_path);

/*
 * win_lyrics_clear - 删除指定曲目的托管 .lrc 歌词文件
 */
bool win_lyrics_clear(const wchar_t *track_fname);

/*
 * win_lyrics_on_rename - 曲目重命名或音频优化换扩展名时同步迁移 .lrc
 */
void win_lyrics_on_rename(const wchar_t *old_fname, const wchar_t *new_fname);

/*
 * win_lyrics_on_delete - 曲目删除时同步清理对应托管 .lrc
 */
void win_lyrics_on_delete(const wchar_t *track_fname);

/*
 * win_lyrics_set_source - 记录曲目来源视频链接（持久化于 sources.tsv）
 *
 * 用于后续“匹配歌词”时优先拉取原视频平台字幕；曲目重命名/删除时自动同步。
 */
bool win_lyrics_set_source(const wchar_t *track_fname,
			   const wchar_t *source_url);

/*
 * win_lyrics_get_source - 读取曲目已记录的来源视频链接
 */
bool win_lyrics_get_source(const wchar_t *track_fname, wchar_t *out_url,
			   size_t cap);

/*
 * win_lyrics_convert_srt_to_lrc - 将视频字幕（SRT/VTT）智能转为 .lrc 并过滤噪声
 * @srt_path:    临时字幕文件路径
 * @track_fname: 目标曲目文件名（不含目录）
 *
 * 宽松策略：若字幕过短或无有效语句则静默跳过，不强行污染纯音乐。
 */
bool win_lyrics_convert_srt_to_lrc(const wchar_t *srt_path,
				   const wchar_t *track_fname);

/*
 * win_lyrics_convert_srt_to_lrc_ex - 支持可选覆盖策略的 SRT/VTT 转 .lrc
 */
bool win_lyrics_convert_srt_to_lrc_ex(const wchar_t *srt_path,
				      const wchar_t *track_fname,
				      bool overwrite);

/*
 * win_lyrics_convert_bili_json_to_lrc - 将 B 站字幕 JSON 转为标准 .lrc
 * @json_text:   B 站字幕接口返回的 UTF-8 JSON 文本
 * @track_fname: 目标曲目文件名（不含目录）
 * @overwrite:   是否允许覆盖已有托管歌词
 */
bool win_lyrics_convert_bili_json_to_lrc(const char *json_text,
					 const wchar_t *track_fname,
					 bool overwrite);

/*
 * win_lyrics_shift_offset - 调整并持久化曲目 LRC 时间轴偏移（[offset:ms]）
 * @audio_path:    音频完整路径（用于将同目录 .lrc 纳管）
 * @track_fname:   曲目文件名（不含目录）
 * @delta_ms:      本次增减毫秒数（+500 提前 0.5s，-500 延后 0.5s，0 表示归零）
 * @out_offset_ms: 可选输出更新后的总偏移毫秒数
 */
bool win_lyrics_shift_offset(const wchar_t *audio_path,
			     const wchar_t *track_fname, int delta_ms,
			     int *out_offset_ms);

/*
 * win_lyrics_fetch_online_async - 多源异步匹配同步歌词（零本地模型）
 * @hwnd:        接收 WM_APP_LYRICS_FETCH_DONE 的主窗口句柄
 * @track_fname: 曲目文件名（不含目录）
 * @title:       曲目标题（自动清理括号/版本号噪声）
 *
 * 依次尝试：原视频/B 站 CC 字幕（兼容 1.3.0 旧导入曲目检索）-> 网易云音乐 -> LRCLIB。
 */
bool win_lyrics_fetch_online_async(HWND hwnd, const wchar_t *track_fname,
				   const wchar_t *title);

#endif /* LUMIGTK_WIN_LYRICS_H */
