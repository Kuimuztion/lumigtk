/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_META_H
#define LUMIGTK_WIN_META_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_common.h"

#define WIN_META_MAX_TAGS_TEXT	256
#define WIN_META_MAX_UNIQUE	64

/*
 * struct win_track_stat - 单曲本地听歌足迹记录
 */
struct win_track_stat {
	wchar_t		fname[WIN_PATH_CAP];
	uint32_t	play_count;
	uint64_t	listen_sec;
	int64_t		last_played_epoch;
};

/*
 * struct win_stats_summary - 纯本地听歌足迹总览与 Top 10
 */
struct win_stats_summary {
	uint64_t		total_plays;
	uint64_t		total_listen_sec;
	int			tracked_songs;
	struct win_track_stat	top[10];
	int			top_count;
};

/*
 * win_meta_get_tags - 读取指定曲目的逗号分隔标签串
 */
bool win_meta_get_tags(const wchar_t *track_fname, wchar_t *out, size_t cap);

/*
 * win_meta_set_tags - 设置并原子保存指定曲目的标签（逗号/空格/顿号分隔，空串则清除）
 */
bool win_meta_set_tags(const wchar_t *track_fname, const wchar_t *tags_csv);

/*
 * win_meta_track_has_tag - 判断指定曲目是否包含某标签（不区分大小写）
 */
bool win_meta_track_has_tag(const wchar_t *track_fname, const wchar_t *tag);

/*
 * win_meta_list_all_tags - 枚举当前所有曲目使用过的去重标签列表
 * @out_tags: 输出标签宽字符数组（调用者须 win_meta_free_tags）
 * @out_cnt:  输出标签数量
 */
void win_meta_list_all_tags(wchar_t ***out_tags, int *out_cnt);

/*
 * win_meta_free_tags - 释放 win_meta_list_all_tags() 分配的数组
 */
void win_meta_free_tags(wchar_t **tags, int count);

/*
 * win_meta_record_play - 记录一次有效播放与累计听歌秒数（纯本地 stats.tsv）
 * @track_fname: 曲目文件名
 * @add_play:    是否累加播放次数（如连续播放 >= 15s）
 * @add_sec:     本次新增累计播放秒数
 */
void win_meta_record_play(const wchar_t *track_fname, bool add_play,
			  uint32_t add_sec);

/*
 * win_meta_get_summary - 汇总本地听歌统计与 Top 10 最常听曲目
 */
void win_meta_get_summary(struct win_stats_summary *out);

/*
 * win_meta_on_rename - 曲目重命名时同步迁移标签与听歌统计
 */
void win_meta_on_rename(const wchar_t *old_fname, const wchar_t *new_fname);

/*
 * win_meta_on_delete - 曲目删除时清理对应标签与听歌统计
 */
void win_meta_on_delete(const wchar_t *track_fname);

/*
 * win_meta_merge_tags_tsv - 合并来自局域网同步或备份的 tags.tsv UTF-8 文本
 */
int win_meta_merge_tags_tsv(const char *tsv_utf8);

/*
 * win_meta_reload_cache - 备份恢复后强制失效内存中的标签与统计缓存
 */
void win_meta_reload_cache(void);

/*
 * win_meta_get_track_stat - 查询单曲播放次数与最近播放时间戳（走内存缓存）
 */
bool win_meta_get_track_stat(const wchar_t *track_fname,
			     uint32_t *out_plays,
			     int64_t *out_last_epoch);

#endif /* LUMIGTK_WIN_META_H */
