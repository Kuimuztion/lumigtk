/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_QUEUE_H
#define LUMIGTK_QUEUE_H

#include <glib.h>
#include <stdbool.h>

enum play_mode {
	MODE_SEQUENTIAL = 0,
	MODE_LOOP = 1,
	MODE_REPEAT_ONE = 2,
	MODE_SHUFFLE = 3,
};

/*
 * struct play_queue - 纯随机无放回遍历与作用域播放队列
 */
struct play_queue {
	GPtrArray	*tracks;	/* char * 完整路径（拥有所有权） */
	GPtrArray	*shuffle_bag;	/* char * 剩余未播路径 */
	GPtrArray	*history;	/* char * 历史栈 */
	GPtrArray	*up_next;	/* char * 临时待播队列 */
	char		*current;	/* 当前曲目路径 */
	char		*resume_path;	/* 跨列表插播前的原列表回退路径 */
	enum play_mode	mode;
};

void queue_init(struct play_queue *q);
void queue_free(struct play_queue *q);
void queue_set_tracks(struct play_queue *q, const char *const *paths, int n);
void queue_on_rename(struct play_queue *q, const char *old_path,
		     const char *new_path);
void queue_on_delete(struct play_queue *q, const char *path);
void queue_set_mode(struct play_queue *q, enum play_mode mode);
void queue_on_selected(struct play_queue *q, const char *path);

/*
 * queue_next - 计算下一首路径（返回值由队列内部持有，可能为 NULL）
 */
const char *queue_next(struct play_queue *q, bool natural_end);

/*
 * queue_prev - 计算上一首路径（返回值由队列内部持有，可能为 NULL）
 */
const char *queue_prev(struct play_queue *q);

bool queue_play_next(struct play_queue *q, const char *path);
bool queue_enqueue(struct play_queue *q, const char *path);
int queue_up_next_count(const struct play_queue *q);
const char *queue_up_next_get(const struct play_queue *q, int index);
void queue_up_next_remove(struct play_queue *q, int index);
void queue_up_next_clear(struct play_queue *q);

#endif /* LUMIGTK_QUEUE_H */
