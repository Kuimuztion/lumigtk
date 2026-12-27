/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 纯随机无放回 Fisher-Yates 播放队列（与 Windows win_queue.c / Android QueueNavigator 1:1 一致）。
 */
#include <string.h>

#include "queue.h"

#define MAX_HISTORY	128

static bool contains_path(GPtrArray *arr, const char *path)
{
	guint i;

	if (!path)
		return false;
	for (i = 0; i < arr->len; ++i) {
		if (strcmp(g_ptr_array_index(arr, i), path) == 0)
			return true;
	}
	return false;
}

static int index_of(GPtrArray *arr, const char *path)
{
	guint i;

	if (!path)
		return -1;
	for (i = 0; i < arr->len; ++i) {
		if (strcmp(g_ptr_array_index(arr, i), path) == 0)
			return (int)i;
	}
	return -1;
}

static void remove_matching(GPtrArray *arr, const char *path)
{
	guint i;

	if (!path)
		return;
	for (i = arr->len; i > 0; --i) {
		if (strcmp(g_ptr_array_index(arr, i - 1), path) == 0)
			g_ptr_array_remove_index(arr, i - 1);
	}
}

static void fisher_yates(GPtrArray *arr)
{
	guint i;

	for (i = arr->len; i > 1; --i) {
		guint j = (guint)g_random_int_range(0, (gint32)i);
		gpointer tmp = arr->pdata[i - 1];

		arr->pdata[i - 1] = arr->pdata[j];
		arr->pdata[j] = tmp;
	}
}

static void push_history(struct play_queue *q, const char *path)
{
	if (!path || !*path)
		return;
	if (q->history->len >= MAX_HISTORY)
		g_ptr_array_remove_index(q->history, 0);
	g_ptr_array_add(q->history, g_strdup(path));
}

static void reset_bag(struct play_queue *q, const char *exclude,
		      bool avoid_first_only)
{
	guint i;

	g_ptr_array_set_size(q->shuffle_bag, 0);
	for (i = 0; i < q->tracks->len; ++i) {
		const char *p = g_ptr_array_index(q->tracks, i);

		if (!avoid_first_only && exclude && strcmp(p, exclude) == 0)
			continue;
		g_ptr_array_add(q->shuffle_bag, g_strdup(p));
	}
	fisher_yates(q->shuffle_bag);
	if (avoid_first_only && exclude && q->shuffle_bag->len > 1 &&
	    strcmp(g_ptr_array_index(q->shuffle_bag, 0), exclude) == 0) {
		guint swap = (guint)g_random_int_range(
			1, (gint32)q->shuffle_bag->len);
		gpointer tmp = q->shuffle_bag->pdata[0];

		q->shuffle_bag->pdata[0] = q->shuffle_bag->pdata[swap];
		q->shuffle_bag->pdata[swap] = tmp;
	}
}

void queue_init(struct play_queue *q)
{
	memset(q, 0, sizeof(*q));
	q->tracks = g_ptr_array_new_with_free_func(g_free);
	q->shuffle_bag = g_ptr_array_new_with_free_func(g_free);
	q->history = g_ptr_array_new_with_free_func(g_free);
	q->up_next = g_ptr_array_new_with_free_func(g_free);
	q->mode = MODE_SEQUENTIAL;
}

void queue_free(struct play_queue *q)
{
	g_clear_pointer(&q->tracks, g_ptr_array_unref);
	g_clear_pointer(&q->shuffle_bag, g_ptr_array_unref);
	g_clear_pointer(&q->history, g_ptr_array_unref);
	g_clear_pointer(&q->up_next, g_ptr_array_unref);
	g_clear_pointer(&q->current, g_free);
	g_clear_pointer(&q->resume_path, g_free);
}

static void replace_path_in_array(GPtrArray *arr, const char *old_path,
				  const char *new_path)
{
	guint i;

	if (!arr)
		return;
	for (i = 0; i < arr->len; ++i) {
		const char *p = g_ptr_array_index(arr, i);

		if (p && strcmp(p, old_path) == 0) {
			g_free(g_ptr_array_index(arr, i));
			arr->pdata[i] = g_strdup(new_path);
		}
	}
}

static void remove_path_in_array(GPtrArray *arr, const char *path)
{
	guint k;

	if (!arr)
		return;
	for (k = arr->len; k > 0; --k) {
		const char *p = g_ptr_array_index(arr, k - 1);

		if (p && strcmp(p, path) == 0)
			g_ptr_array_remove_index(arr, k - 1);
	}
}

void queue_on_rename(struct play_queue *q, const char *old_path,
		     const char *new_path)
{
	if (!q || !old_path || !*old_path || !new_path || !*new_path ||
	    strcmp(old_path, new_path) == 0)
		return;
	replace_path_in_array(q->tracks, old_path, new_path);
	replace_path_in_array(q->shuffle_bag, old_path, new_path);
	replace_path_in_array(q->history, old_path, new_path);
	replace_path_in_array(q->up_next, old_path, new_path);
	if (q->current && strcmp(q->current, old_path) == 0) {
		g_free(q->current);
		q->current = g_strdup(new_path);
	}
	if (q->resume_path && strcmp(q->resume_path, old_path) == 0) {
		g_free(q->resume_path);
		q->resume_path = g_strdup(new_path);
	}
}

void queue_on_delete(struct play_queue *q, const char *path)
{
	if (!q || !path || !*path)
		return;
	remove_path_in_array(q->tracks, path);
	remove_path_in_array(q->shuffle_bag, path);
	remove_path_in_array(q->history, path);
	remove_path_in_array(q->up_next, path);
	if (q->current && strcmp(q->current, path) == 0)
		g_clear_pointer(&q->current, g_free);
	if (q->resume_path && strcmp(q->resume_path, path) == 0)
		g_clear_pointer(&q->resume_path, g_free);
}

void queue_set_tracks(struct play_queue *q, const char *const *paths, int n)
{
	int i;
	guint k;

	g_ptr_array_set_size(q->tracks, 0);
	for (i = 0; i < n; ++i) {
		if (paths[i] && *paths[i])
			g_ptr_array_add(q->tracks, g_strdup(paths[i]));
	}
	for (k = q->shuffle_bag->len; k > 0; --k) {
		const char *p = g_ptr_array_index(q->shuffle_bag, k - 1);

		if (!contains_path(q->tracks, p))
			g_ptr_array_remove_index(q->shuffle_bag, k - 1);
	}
	for (k = q->history->len; k > 0; --k) {
		const char *p = g_ptr_array_index(q->history, k - 1);

		if (!contains_path(q->tracks, p))
			g_ptr_array_remove_index(q->history, k - 1);
	}
	for (k = q->up_next->len; k > 0; --k) {
		const char *p = g_ptr_array_index(q->up_next, k - 1);

		if (!contains_path(q->tracks, p) &&
		    !g_file_test(p, G_FILE_TEST_IS_REGULAR))
			g_ptr_array_remove_index(q->up_next, k - 1);
	}
	if (q->current && !contains_path(q->tracks, q->current))
		g_clear_pointer(&q->current, g_free);
	if (q->resume_path && !contains_path(q->tracks, q->resume_path))
		g_clear_pointer(&q->resume_path, g_free);
}

void queue_set_mode(struct play_queue *q, enum play_mode mode)
{
	if (q->mode == mode)
		return;
	q->mode = mode;
	if (mode == MODE_SHUFFLE)
		reset_bag(q, q->current, false);
}

void queue_on_selected(struct play_queue *q, const char *path)
{
	if (!path || !*path)
		return;
	if (q->current && strcmp(q->current, path) != 0)
		push_history(q, q->current);
	g_free(q->current);
	q->current = g_strdup(path);
	remove_matching(q->shuffle_bag, path);
}

static const char *move_to(struct play_queue *q, const char *target)
{
	if (!target)
		return NULL;
	if (q->current && strcmp(q->current, target) != 0)
		push_history(q, q->current);
	g_free(q->current);
	q->current = g_strdup(target);
	return q->current;
}

static const char *next_shuffle(struct play_queue *q)
{
	if (q->tracks->len == 0)
		return NULL;
	if (q->shuffle_bag->len == 0)
		reset_bag(q, q->current, true);
	while (q->shuffle_bag->len > 0) {
		char *cand = g_strdup(g_ptr_array_index(q->shuffle_bag, 0));

		g_ptr_array_remove_index(q->shuffle_bag, 0);
		if (contains_path(q->tracks, cand)) {
			const char *res = move_to(q, cand);

			g_free(cand);
			return res;
		}
		g_free(cand);
	}
	return move_to(q, g_ptr_array_index(q->tracks, 0));
}

const char *queue_next(struct play_queue *q, bool natural_end)
{
	int n = (int)q->tracks->len;
	int cur;

	if (n == 0)
		return NULL;
	if (!(natural_end && q->mode == MODE_REPEAT_ONE)) {
		while (q->up_next->len > 0) {
			char *head = g_strdup(g_ptr_array_index(q->up_next, 0));

			g_ptr_array_remove_index(q->up_next, 0);
			if (contains_path(q->tracks, head)) {
				const char *res = move_to(q, head);

				g_clear_pointer(&q->resume_path, g_free);
				g_free(head);
				return res;
			}
			if (g_file_test(head, G_FILE_TEST_IS_REGULAR)) {
				const char *res;

				if (!q->resume_path && q->current &&
				    contains_path(q->tracks, q->current))
					q->resume_path = g_strdup(q->current);
				res = move_to(q, head);
				g_free(head);
				return res;
			}
			g_free(head);
		}
	}
	/* 单曲曲库特例：任何模式下自然播完或切歌均持续重播 */
	if (n == 1) {
		g_clear_pointer(&q->resume_path, g_free);
		return move_to(q, g_ptr_array_index(q->tracks, 0));
	}
	cur = index_of(q->tracks, q->current);
	if (cur < 0 && q->resume_path)
		cur = index_of(q->tracks, q->resume_path);
	g_clear_pointer(&q->resume_path, g_free);
	switch (q->mode) {
	case MODE_REPEAT_ONE:
		if (natural_end && cur >= 0)
			return g_ptr_array_index(q->tracks, cur);
		return move_to(q, g_ptr_array_index(q->tracks, (cur + 1) % n));
	case MODE_SEQUENTIAL:
		if (cur < 0)
			return move_to(q, g_ptr_array_index(q->tracks, 0));
		if (cur + 1 < n)
			return move_to(q, g_ptr_array_index(q->tracks, cur + 1));
		return NULL;
	case MODE_LOOP:
		return move_to(q, g_ptr_array_index(
			q->tracks, cur < 0 ? 0 : (cur + 1) % n));
	case MODE_SHUFFLE:
		return next_shuffle(q);
	}
	return NULL;
}

const char *queue_prev(struct play_queue *q)
{
	int n = (int)q->tracks->len;
	int cur;
	int prev;
	bool wrap;

	if (n == 0)
		return NULL;
	if (n == 1)
		return move_to(q, g_ptr_array_index(q->tracks, 0));
	if (q->mode == MODE_SHUFFLE) {
		while (q->history->len > 0) {
			char *hp = g_strdup(g_ptr_array_index(
				q->history, q->history->len - 1));

			g_ptr_array_remove_index(q->history,
						 q->history->len - 1);
			if (contains_path(q->tracks, hp) &&
			    (!q->current || strcmp(hp, q->current) != 0)) {
				g_free(q->current);
				q->current = hp;
				return q->current;
			}
			g_free(hp);
		}
		return next_shuffle(q);
	}
	cur = index_of(q->tracks, q->current);
	wrap = q->mode == MODE_LOOP || q->mode == MODE_REPEAT_ONE;
	if (cur < 0)
		prev = 0;
	else if (cur > 0)
		prev = cur - 1;
	else
		prev = wrap ? n - 1 : 0;
	g_free(q->current);
	q->current = g_strdup(g_ptr_array_index(q->tracks, prev));
	return q->current;
}

bool queue_play_next(struct play_queue *q, const char *path)
{
	if (!q || !path || !*path || q->up_next->len >= 256)
		return false;
	g_ptr_array_insert(q->up_next, 0, g_strdup(path));
	return true;
}

bool queue_enqueue(struct play_queue *q, const char *path)
{
	if (!q || !path || !*path || q->up_next->len >= 256)
		return false;
	g_ptr_array_add(q->up_next, g_strdup(path));
	return true;
}

int queue_up_next_count(const struct play_queue *q)
{
	return q && q->up_next ? (int)q->up_next->len : 0;
}

const char *queue_up_next_get(const struct play_queue *q, int index)
{
	if (!q || !q->up_next || index < 0 || index >= (int)q->up_next->len)
		return NULL;
	return g_ptr_array_index(q->up_next, (guint)index);
}

void queue_up_next_remove(struct play_queue *q, int index)
{
	if (!q || !q->up_next || index < 0 || index >= (int)q->up_next->len)
		return;
	g_ptr_array_remove_index(q->up_next, (guint)index);
}

void queue_up_next_clear(struct play_queue *q)
{
	if (q && q->up_next)
		g_ptr_array_set_size(q->up_next, 0);
}
