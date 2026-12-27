/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_META_H
#define LUMIGTK_META_H

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

struct track_stat_rec {
	char		*fname;
	uint32_t	play_count;
	uint64_t	listen_sec;
	int64_t		last_played_epoch;
};

struct stats_summary {
	uint64_t		total_plays;
	uint64_t		total_listen_sec;
	int			tracked_songs;
	struct track_stat_rec	top[10];
	int			top_count;
};

/*
 * meta_get_tags - 读取指定曲目的逗号分隔自定义标签（调用者须 g_free）
 */
char *meta_get_tags(const char *track_fname);

/*
 * meta_set_tags - 设置并原子保存指定曲目的标签（空串清除）
 */
bool meta_set_tags(const char *track_fname, const char *tags_csv);

/*
 * meta_track_has_tag - 判断曲目是否包含指定标签（不区分大小写）
 */
bool meta_track_has_tag(const char *track_fname, const char *tag);

/*
 * meta_record_play - 记录一次有效播放与累计听歌秒数（纯本地 stats.tsv）
 */
void meta_record_play(const char *track_fname, bool add_play, uint32_t add_sec);

/*
 * meta_get_summary - 汇总本地听歌统计与 Top 10
 */
void meta_get_summary(struct stats_summary *out);

/*
 * meta_free_summary - 释放 stats_summary 内部字符串
 */
void meta_free_summary(struct stats_summary *s);

/*
 * meta_on_rename - 曲目重命名时同步迁移标签与统计
 */
void meta_on_rename(const char *old_fname, const char *new_fname);

/*
 * meta_on_delete - 曲目删除时清理对应标签与统计
 */
void meta_on_delete(const char *track_fname);

/*
 * meta_merge_tags_tsv - 合并来自局域网同步或迁移包的 tags.tsv 内容
 */
int meta_merge_tags_tsv(const char *tsv_utf8);

/*
 * meta_reload_cache - 备份恢复后强制失效内存中的标签与统计缓存
 */
void meta_reload_cache(void);

/*
 * meta_get_track_stat - 查询单曲播放次数与最近播放时间戳（走内存缓存）
 */
bool meta_get_track_stat(const char *track_fname, uint32_t *out_plays,
			 int64_t *out_last_epoch);

#endif /* LUMIGTK_META_H */
