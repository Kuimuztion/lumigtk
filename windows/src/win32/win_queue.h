/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_QUEUE_H
#define LUMIGTK_WIN_QUEUE_H

#include <stdbool.h>
#include <stddef.h>

#include "win_common.h"

/*
 * 播放模式枚举（与 Android 版 PlayMode 编号和语义完全一致）。
 */
enum win_play_mode {
	WIN_MODE_SEQUENTIAL = 0,	/* 顺序播放 */
	WIN_MODE_LOOP = 1,		/* 列表循环 */
	WIN_MODE_REPEAT_ONE = 2,	/* 单曲循环 */
	WIN_MODE_SHUFFLE = 3,		/* 随机播放（无放回洗牌袋） */
};

#define WIN_QUEUE_MAX_HISTORY	128
#define WIN_QUEUE_EXTERNAL	(-2)

/*
 * struct win_queue_nav - 纯随机无放回遍历与播放队列导航器
 *
 * 与 Android 版 QueueNavigator 保持 1:1 语义一致：
 * - 随机播放采用 Fisher-Yates 无放回洗牌袋，完整遍历一轮后重新生成全新随机序列，
 *   且跨轮边界绝不连续重复同一首曲目。
 * - 维护最多 128 条随机播放历史，随机模式下点击上一首可真实回溯历史曲目。
 * - 单曲曲库特例：当曲库仅有 1 首曲目时，任意模式下自然播完或切歌均持续重播。
 */
struct win_queue_nav {
	wchar_t			**paths;
	int			count;
	enum win_play_mode	mode;
	wchar_t			current[WIN_PATH_CAP];
	wchar_t			resume_path[WIN_PATH_CAP];
	wchar_t			**bag;
	int			bag_count;
	int			bag_cap;
	wchar_t			*history[WIN_QUEUE_MAX_HISTORY];
	int			hist_count;
	wchar_t			**up_next;
	int			up_next_count;
	int			up_next_cap;
};

/*
 * win_queue_init - 初始化播放队列导航器
 * @q: 队列导航器指针，非 NULL
 */
void win_queue_init(struct win_queue_nav *q);

/*
 * win_queue_free - 释放播放队列导航器持有的全部动态内存
 * @q: 队列导航器指针，可为 NULL
 */
void win_queue_free(struct win_queue_nav *q);

/*
 * win_queue_set_tracks - 同步最新曲库路径列表，自动清理失效袋内项与历史项
 * @q:     队列导航器指针，非 NULL
 * @paths: 曲目完整路径指针数组，可为 NULL（当 count == 0）
 * @count: 曲目数量
 */
void win_queue_set_tracks(struct win_queue_nav *q, const wchar_t *const *paths,
			  int count);

/*
 * win_queue_set_mode - 切换播放模式（切入随机模式时自动重置洗牌袋并排除当前曲）
 * @q:    队列导航器指针，非 NULL
 * @mode: 目标播放模式
 */
void win_queue_set_mode(struct win_queue_nav *q, enum win_play_mode mode);

/*
 * win_queue_on_selected - 记录用户主动选播某首曲目，同步更新历史栈与洗牌袋
 * @q:    队列导航器指针，非 NULL
 * @path: 选中的曲目完整路径，可为 NULL 或空串（清空当前播放记录）
 */
void win_queue_on_selected(struct win_queue_nav *q, const wchar_t *path);

/*
 * win_queue_next - 计算下一首曲目在当前曲库中的下标
 * @q:           队列导航器指针，非 NULL
 * @natural_end: true 表示当前曲目自然播完；false 表示用户主动点击下一首
 *
 * 返回值: 目标曲目在 tracks 中的下标 [0, count)；仅多曲目顺序播放到末尾时返回 -1。
 */
int win_queue_next(struct win_queue_nav *q, bool natural_end);

/*
 * win_queue_prev - 计算上一首曲目在当前曲库中的下标
 * @q: 队列导航器指针，非 NULL
 *
 * 返回值: 目标曲目在 tracks 中的下标 [0, count)；曲库为空时返回 -1。
 */
int win_queue_prev(struct win_queue_nav *q);

/*
 * win_queue_play_next - 将曲目插入待播队列队首（下一首优先播放）
 */
bool win_queue_play_next(struct win_queue_nav *q, const wchar_t *path);

/*
 * win_queue_enqueue - 将曲目追加到待播队列末尾
 */
bool win_queue_enqueue(struct win_queue_nav *q, const wchar_t *path);

/*
 * win_queue_up_next_count - 查询当前临时待播队列中的曲目数量
 */
int win_queue_up_next_count(const struct win_queue_nav *q);

/*
 * win_queue_up_next_get - 获取待播队列第 index 条路径（只读内部指针）
 */
const wchar_t *win_queue_up_next_get(const struct win_queue_nav *q, int index);

/*
 * win_queue_up_next_remove - 移除待播队列指定下标条目
 */
void win_queue_up_next_remove(struct win_queue_nav *q, int index);

/*
 * win_queue_on_rename - 曲目改名或优化换扩展名时同步更新队列/历史/待播与回退路径
 */
void win_queue_on_rename(struct win_queue_nav *q, const wchar_t *old_path,
			 const wchar_t *new_path);

/*
 * win_queue_on_delete - 曲目删除时从队列/历史/待播与回退路径中移除
 */
void win_queue_on_delete(struct win_queue_nav *q, const wchar_t *path);

/*
 * win_queue_up_next_clear - 清空待播队列
 */
void win_queue_up_next_clear(struct win_queue_nav *q);

#endif /* LUMIGTK_WIN_QUEUE_H */
