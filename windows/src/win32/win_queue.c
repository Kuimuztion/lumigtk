/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 纯随机无放回遍历与播放队列导航器（对齐 Android 版 QueueNavigator）。
 */
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_queue.h"

static wchar_t *dup_wide(const wchar_t *s)
{
	size_t len;
	wchar_t *out;

	if (!s)
		return NULL;
	len = wcslen(s);
	out = malloc((len + 1) * sizeof(*out));
	if (!out)
		return NULL;
	wmemcpy(out, s, len + 1);
	return out;
}

static int find_in_tracks(const struct win_queue_nav *q, const wchar_t *path)
{
	int i;

	if (!path || !*path)
		return -1;
	for (i = 0; i < q->count; ++i) {
		if (_wcsicmp(q->paths[i], path) == 0)
			return i;
	}
	return -1;
}

static void clear_bag(struct win_queue_nav *q)
{
	int i;

	for (i = 0; i < q->bag_count; ++i)
		free(q->bag[i]);
	q->bag_count = 0;
}

static void bag_remove_path(struct win_queue_nav *q, const wchar_t *path)
{
	int dst = 0;
	int i;

	if (!path || !*path)
		return;
	for (i = 0; i < q->bag_count; ++i) {
		if (_wcsicmp(q->bag[i], path) == 0) {
			free(q->bag[i]);
			continue;
		}
		q->bag[dst++] = q->bag[i];
	}
	q->bag_count = dst;
}

static void push_history(struct win_queue_nav *q, const wchar_t *path)
{
	wchar_t *copy;

	if (!path || !*path)
		return;
	copy = dup_wide(path);
	if (!copy)
		return;
	if (q->hist_count >= WIN_QUEUE_MAX_HISTORY) {
		free(q->history[0]);
		memmove(&q->history[0], &q->history[1],
			(WIN_QUEUE_MAX_HISTORY - 1) * sizeof(q->history[0]));
		q->hist_count = WIN_QUEUE_MAX_HISTORY - 1;
	}
	q->history[q->hist_count++] = copy;
}

static void fisher_yates_shuffle(wchar_t **arr, int n)
{
	int i;

	for (i = n - 1; i >= 1; --i) {
		int j = rand() % (i + 1);
		wchar_t *tmp = arr[i];

		arr[i] = arr[j];
		arr[j] = tmp;
	}
}

static void ensure_bag_cap(struct win_queue_nav *q, int need)
{
	wchar_t **nb;

	if (need <= q->bag_cap)
		return;
	nb = realloc(q->bag, (size_t)need * sizeof(*nb));
	if (!nb)
		return;
	q->bag = nb;
	q->bag_cap = need;
}

static void reset_shuffle_bag(struct win_queue_nav *q, const wchar_t *exclude)
{
	int i;

	clear_bag(q);
	if (q->count <= 0)
		return;
	ensure_bag_cap(q, q->count);
	if (q->bag_cap < q->count)
		return;
	for (i = 0; i < q->count; ++i) {
		wchar_t *copy;

		if (exclude && *exclude && _wcsicmp(q->paths[i], exclude) == 0)
			continue;
		copy = dup_wide(q->paths[i]);
		if (copy)
			q->bag[q->bag_count++] = copy;
	}
	if (q->bag_count > 1)
		fisher_yates_shuffle(q->bag, q->bag_count);
}

static void refill_fresh_round(struct win_queue_nav *q,
			       const wchar_t *last_played)
{
	int i;

	clear_bag(q);
	if (q->count <= 0)
		return;
	ensure_bag_cap(q, q->count);
	if (q->bag_cap < q->count)
		return;
	for (i = 0; i < q->count; ++i) {
		wchar_t *copy = dup_wide(q->paths[i]);

		if (copy)
			q->bag[q->bag_count++] = copy;
	}
	if (q->bag_count > 1) {
		fisher_yates_shuffle(q->bag, q->bag_count);
		/* 跨轮边界防连续重复：若新一轮首曲与刚结束的曲目相同，随机与后续互换 */
		if (last_played && *last_played &&
		    _wcsicmp(q->bag[0], last_played) == 0) {
			int swap_idx = 1 + (rand() % (q->bag_count - 1));
			wchar_t *tmp = q->bag[0];

			q->bag[0] = q->bag[swap_idx];
			q->bag[swap_idx] = tmp;
		}
	}
}

static int move_to_index(struct win_queue_nav *q, int target_idx)
{
	if (target_idx < 0 || target_idx >= q->count)
		return -1;
	if (q->current[0] && _wcsicmp(q->current, q->paths[target_idx]) != 0)
		push_history(q, q->current);
	win_swprintf(q->current, WIN_PATH_CAP, L"%ls", q->paths[target_idx]);
	q->current[WIN_PATH_CAP - 1] = L'\0';
	return target_idx;
}

static int next_shuffle(struct win_queue_nav *q)
{
	if (q->count <= 0)
		return -1;
	if (q->bag_count == 0)
		refill_fresh_round(q, q->current);
	while (q->bag_count > 0) {
		wchar_t *head = q->bag[0];
		int hit;

		if (q->bag_count > 1)
			memmove(&q->bag[0], &q->bag[1],
				(size_t)(q->bag_count - 1) * sizeof(q->bag[0]));
		--q->bag_count;
		hit = find_in_tracks(q, head);
		free(head);
		if (hit >= 0)
			return move_to_index(q, hit);
	}
	return move_to_index(q, 0);
}

void win_queue_init(struct win_queue_nav *q)
{
	if (!q)
		return;
	memset(q, 0, sizeof(*q));
	q->mode = WIN_MODE_SEQUENTIAL;
}

void win_queue_free(struct win_queue_nav *q)
{
	int i;

	if (!q)
		return;
	for (i = 0; i < q->count; ++i)
		free(q->paths[i]);
	free(q->paths);
	clear_bag(q);
	free(q->bag);
	for (i = 0; i < q->hist_count; ++i)
		free(q->history[i]);
	for (i = 0; i < q->up_next_count; ++i)
		free(q->up_next[i]);
	free(q->up_next);
	memset(q, 0, sizeof(*q));
}

void win_queue_set_tracks(struct win_queue_nav *q, const wchar_t *const *paths,
			  int count)
{
	wchar_t **np = NULL;
	int i;
	int dst;

	if (!q)
		return;
	if (count > 0 && paths) {
		np = calloc((size_t)count, sizeof(*np));
		if (!np)
			return;
		for (i = 0; i < count; ++i) {
			np[i] = dup_wide(paths[i] ? paths[i] : L"");
			if (!np[i]) {
				while (i-- > 0)
					free(np[i]);
				free(np);
				return;
			}
		}
	} else {
		count = 0;
	}

	for (i = 0; i < q->count; ++i)
		free(q->paths[i]);
	free(q->paths);
	q->paths = np;
	q->count = count;

	/* 过滤洗牌袋中已从曲库删除的曲目 */
	dst = 0;
	for (i = 0; i < q->bag_count; ++i) {
		if (find_in_tracks(q, q->bag[i]) >= 0)
			q->bag[dst++] = q->bag[i];
		else
			free(q->bag[i]);
	}
	q->bag_count = dst;

	/* 过滤随机历史中已从曲库删除的曲目 */
	dst = 0;
	for (i = 0; i < q->hist_count; ++i) {
		if (find_in_tracks(q, q->history[i]) >= 0)
			q->history[dst++] = q->history[i];
		else
			free(q->history[i]);
	}
	q->hist_count = dst;

	/* 过滤待播队列中已不存在的曲目，保留跨列表真实存在的插播曲目 */
	dst = 0;
	for (i = 0; i < q->up_next_count; ++i) {
		if (find_in_tracks(q, q->up_next[i]) >= 0 ||
		    win_is_regular_file(q->up_next[i]))
			q->up_next[dst++] = q->up_next[i];
		else
			free(q->up_next[i]);
	}
	q->up_next_count = dst;

	if (q->current[0] && find_in_tracks(q, q->current) < 0)
		q->current[0] = L'\0';
	if (q->resume_path[0] && find_in_tracks(q, q->resume_path) < 0)
		q->resume_path[0] = L'\0';
}

void win_queue_set_mode(struct win_queue_nav *q, enum win_play_mode mode)
{
	if (!q)
		return;
	if (q->mode != mode) {
		q->mode = mode;
		if (mode == WIN_MODE_SHUFFLE)
			reset_shuffle_bag(q, q->current);
	}
}

void win_queue_on_selected(struct win_queue_nav *q, const wchar_t *path)
{
	if (!q)
		return;
	if (!path || !*path) {
		q->current[0] = L'\0';
		return;
	}
	if (q->current[0] && _wcsicmp(q->current, path) != 0)
		push_history(q, q->current);
	win_swprintf(q->current, WIN_PATH_CAP, L"%ls", path);
	q->current[WIN_PATH_CAP - 1] = L'\0';
	if (find_in_tracks(q, path) >= 0)
		q->resume_path[0] = L'\0';
	bag_remove_path(q, path);
}

int win_queue_next(struct win_queue_nav *q, bool natural_end)
{
	int cur;

	if (!q || q->count <= 0)
		return -1;
	/* 待播队列优先消费（仅在非单曲循环自然播完时触发） */
	if (!(natural_end && q->mode == WIN_MODE_REPEAT_ONE)) {
		while (q->up_next_count > 0) {
			wchar_t *head = q->up_next[0];
			int hit;

			if (q->up_next_count > 1)
				memmove(&q->up_next[0], &q->up_next[1],
					(size_t)(q->up_next_count - 1) *
					sizeof(q->up_next[0]));
			--q->up_next_count;
			hit = find_in_tracks(q, head);
			if (hit >= 0) {
				free(head);
				q->resume_path[0] = L'\0';
				return move_to_index(q, hit);
			}
			if (win_is_regular_file(head)) {
				/* 跨列表插播：记录原列表回退点并保留当前作用域 */
				if (!q->resume_path[0] &&
				    find_in_tracks(q, q->current) >= 0)
					win_swprintf(q->resume_path,
						     WIN_PATH_CAP, L"%ls",
						     q->current);
				if (q->current[0] &&
				    _wcsicmp(q->current, head) != 0)
					push_history(q, q->current);
				win_swprintf(q->current, WIN_PATH_CAP, L"%ls",
					     head);
				q->current[WIN_PATH_CAP - 1] = L'\0';
				free(head);
				return WIN_QUEUE_EXTERNAL;
			}
			free(head);
		}
	}
	/* 单曲曲库：任意模式下自然播完或切歌均持续重播 */
	if (q->count == 1) {
		q->resume_path[0] = L'\0';
		win_swprintf(q->current, WIN_PATH_CAP, L"%ls", q->paths[0]);
		q->current[WIN_PATH_CAP - 1] = L'\0';
		return 0;
	}
	cur = find_in_tracks(q, q->current);
	if (cur < 0 && q->resume_path[0])
		cur = find_in_tracks(q, q->resume_path);
	q->resume_path[0] = L'\0';
	switch (q->mode) {
	case WIN_MODE_REPEAT_ONE:
		if (natural_end && cur >= 0)
			return cur;
		return move_to_index(q, (cur + 1) % q->count);
	case WIN_MODE_SEQUENTIAL:
		if (cur < 0)
			return move_to_index(q, 0);
		if (cur + 1 < q->count)
			return move_to_index(q, cur + 1);
		return -1;
	case WIN_MODE_LOOP:
		return move_to_index(q, cur < 0 ? 0 : (cur + 1) % q->count);
	case WIN_MODE_SHUFFLE:
		return next_shuffle(q);
	default:
		return -1;
	}
}

int win_queue_prev(struct win_queue_nav *q)
{
	int cur;
	int prev;

	if (!q || q->count <= 0)
		return -1;
	if (q->count == 1) {
		win_swprintf(q->current, WIN_PATH_CAP, L"%ls", q->paths[0]);
		q->current[WIN_PATH_CAP - 1] = L'\0';
		return 0;
	}
	if (q->mode == WIN_MODE_SHUFFLE) {
		while (q->hist_count > 0) {
			wchar_t *p = q->history[--q->hist_count];
			int hit = find_in_tracks(q, p);
			bool diff = q->current[0] == L'\0' ||
				    _wcsicmp(p, q->current) != 0;

			free(p);
			if (hit >= 0 && diff) {
				win_swprintf(q->current, WIN_PATH_CAP, L"%ls",
					   q->paths[hit]);
				q->current[WIN_PATH_CAP - 1] = L'\0';
				return hit;
			}
		}
		return next_shuffle(q);
	}
	cur = find_in_tracks(q, q->current);
	if (cur < 0)
		prev = 0;
	else if (cur > 0)
		prev = cur - 1;
	else if (q->mode == WIN_MODE_LOOP || q->mode == WIN_MODE_REPEAT_ONE)
		prev = q->count - 1;
	else
		prev = 0;
	win_swprintf(q->current, WIN_PATH_CAP, L"%ls", q->paths[prev]);
	q->current[WIN_PATH_CAP - 1] = L'\0';
	return prev;
}

static bool ensure_up_next_cap(struct win_queue_nav *q, int need)
{
	wchar_t **nu;

	if (need <= q->up_next_cap)
		return true;
	{
		int ncap = q->up_next_cap ? q->up_next_cap * 2 : 16;

		while (ncap < need)
			ncap *= 2;
		nu = realloc(q->up_next, (size_t)ncap * sizeof(*nu));
		if (!nu)
			return false;
		q->up_next = nu;
		q->up_next_cap = ncap;
		return true;
	}
}

bool win_queue_play_next(struct win_queue_nav *q, const wchar_t *path)
{
	wchar_t *copy;

	if (!q || !path || !*path || q->up_next_count >= 256)
		return false;
	if (!ensure_up_next_cap(q, q->up_next_count + 1))
		return false;
	copy = dup_wide(path);
	if (!copy)
		return false;
	if (q->up_next_count > 0)
		memmove(&q->up_next[1], &q->up_next[0],
			(size_t)q->up_next_count * sizeof(q->up_next[0]));
	q->up_next[0] = copy;
	++q->up_next_count;
	return true;
}

bool win_queue_enqueue(struct win_queue_nav *q, const wchar_t *path)
{
	wchar_t *copy;

	if (!q || !path || !*path || q->up_next_count >= 256)
		return false;
	if (!ensure_up_next_cap(q, q->up_next_count + 1))
		return false;
	copy = dup_wide(path);
	if (!copy)
		return false;
	q->up_next[q->up_next_count++] = copy;
	return true;
}

int win_queue_up_next_count(const struct win_queue_nav *q)
{
	return q ? q->up_next_count : 0;
}

const wchar_t *win_queue_up_next_get(const struct win_queue_nav *q, int index)
{
	if (!q || index < 0 || index >= q->up_next_count)
		return NULL;
	return q->up_next[index];
}

void win_queue_up_next_remove(struct win_queue_nav *q, int index)
{
	if (!q || index < 0 || index >= q->up_next_count)
		return;
	free(q->up_next[index]);
	if (index + 1 < q->up_next_count)
		memmove(&q->up_next[index], &q->up_next[index + 1],
			(size_t)(q->up_next_count - index - 1) *
			sizeof(q->up_next[0]));
	--q->up_next_count;
}

void win_queue_up_next_clear(struct win_queue_nav *q)
{
	int i;

	if (!q)
		return;
	for (i = 0; i < q->up_next_count; ++i)
		free(q->up_next[i]);
	q->up_next_count = 0;
}

static void replace_path_in_list(wchar_t **arr, int count,
				 const wchar_t *old_path,
				 const wchar_t *new_path)
{
	int i;

	for (i = 0; i < count; ++i) {
		if (arr[i] && _wcsicmp(arr[i], old_path) == 0) {
			wchar_t *cp = dup_wide(new_path);

			if (cp) {
				free(arr[i]);
				arr[i] = cp;
			}
		}
	}
}

static int remove_path_in_list(wchar_t **arr, int count, const wchar_t *path)
{
	int i;
	int dst = 0;

	for (i = 0; i < count; ++i) {
		if (arr[i] && _wcsicmp(arr[i], path) == 0)
			free(arr[i]);
		else
			arr[dst++] = arr[i];
	}
	return dst;
}

void win_queue_on_rename(struct win_queue_nav *q, const wchar_t *old_path,
			 const wchar_t *new_path)
{
	if (!q || !old_path || !*old_path || !new_path || !*new_path ||
	    _wcsicmp(old_path, new_path) == 0)
		return;
	replace_path_in_list(q->paths, q->count, old_path, new_path);
	replace_path_in_list(q->bag, q->bag_count, old_path, new_path);
	replace_path_in_list(q->history, q->hist_count, old_path, new_path);
	replace_path_in_list(q->up_next, q->up_next_count, old_path, new_path);
	if (q->current[0] && _wcsicmp(q->current, old_path) == 0) {
		win_swprintf(q->current, WIN_PATH_CAP, L"%ls", new_path);
		q->current[WIN_PATH_CAP - 1] = L'\0';
	}
	if (q->resume_path[0] && _wcsicmp(q->resume_path, old_path) == 0) {
		win_swprintf(q->resume_path, WIN_PATH_CAP, L"%ls", new_path);
		q->resume_path[WIN_PATH_CAP - 1] = L'\0';
	}
}

void win_queue_on_delete(struct win_queue_nav *q, const wchar_t *path)
{
	if (!q || !path || !*path)
		return;
	q->count = remove_path_in_list(q->paths, q->count, path);
	q->bag_count = remove_path_in_list(q->bag, q->bag_count, path);
	q->hist_count = remove_path_in_list(q->history, q->hist_count, path);
	q->up_next_count =
		remove_path_in_list(q->up_next, q->up_next_count, path);
	if (q->current[0] && _wcsicmp(q->current, path) == 0)
		q->current[0] = L'\0';
	if (q->resume_path[0] && _wcsicmp(q->resume_path, path) == 0)
		q->resume_path[0] = L'\0';
}
