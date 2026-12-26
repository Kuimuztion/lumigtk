/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_PLAYLISTS_H
#define LUMIGTK_WIN_PLAYLISTS_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

#include "win_common.h"

/*
 * struct win_playlist - 单个自定义歌单数据结构
 * @id:          持久化唯一标识（十六进制串）
 * @name:        用户自定义歌单名称
 * @cover_file:  位于 %LOCALAPPDATA%\lumigtk\playlists\ 下的封面文件名（可空）
 * @tracks:      属于该歌单的曲目文件名数组（不含目录）
 * @track_count: 当前歌单内曲目数量
 * @track_cap:   曲目数组已分配容量
 */
struct win_playlist {
	wchar_t		id[48];
	wchar_t		name[128];
	wchar_t		cover_file[256];
	wchar_t		(*tracks)[WIN_PATH_CAP];
	int		track_count;
	int		track_cap;
};

/*
 * struct win_playlist_store - 全部自定义歌单的集合容器
 */
struct win_playlist_store {
	struct win_playlist	*items;
	int			count;
	int			cap;
};

/*
 * win_playlists_dir - 获取并确保创建 %LOCALAPPDATA%\lumigtk\playlists
 */
bool win_playlists_dir(wchar_t *out, size_t cap);

/*
 * win_playlists_load - 从 %LOCALAPPDATA%\lumigtk\playlists.tsv 加载全部歌单
 */
void win_playlists_load(struct win_playlist_store *store);

/*
 * win_playlists_free - 释放歌单集合及其曲目数组内存
 */
void win_playlists_free(struct win_playlist_store *store);

/*
 * win_playlists_save - 将歌单集合原子持久化写入磁盘
 */
bool win_playlists_save(const struct win_playlist_store *store);

/*
 * win_playlists_create - 创建指定名称的新歌单并立即保存
 *
 * 返回值: 新歌单在 store->items 中的索引；失败返回 -1。
 */
int win_playlists_create(struct win_playlist_store *store,
			 const wchar_t *name);

/*
 * win_playlists_rename - 修改指定歌单名称并保存
 */
bool win_playlists_rename(struct win_playlist_store *store, int idx,
			  const wchar_t *new_name);

/*
 * win_playlists_delete - 删除指定歌单及其未被引用的歌单封面并保存
 */
bool win_playlists_delete(struct win_playlist_store *store, int idx);

#define WIN_COVER_NONE		L":none"

/*
 * win_playlists_set_cover - 将用户选中的图片转存为歌单封面并保存
 */
bool win_playlists_set_cover(struct win_playlist_store *store, int idx,
			     const wchar_t *src_image);

/*
 * win_playlists_set_cover_cropped - 按归一化裁剪框将图片保存为歌单封面
 */
bool win_playlists_set_cover_cropped(struct win_playlist_store *store, int idx,
				     const wchar_t *src_image,
				     float cx, float cy, float cw, float ch);

/*
 * win_playlists_set_cover_none - 切换歌单为初始无图封面（禁用自动跟随歌曲封面）
 */
bool win_playlists_set_cover_none(struct win_playlist_store *store, int idx);

/*
 * win_playlists_clear_cover - 恢复歌单自动跟随第一首有封面的歌曲
 */
bool win_playlists_clear_cover(struct win_playlist_store *store, int idx);

/*
 * win_playlists_cover_is_none - 判断歌单是否显式设为初始无图封面
 */
bool win_playlists_cover_is_none(const struct win_playlist *pl);

/*
 * win_playlists_cover_path - 查询歌单封面的绝对路径
 *
 * 返回值: true 存在有效封面文件并写入 out；false 无封面。
 */
bool win_playlists_cover_path(const struct win_playlist *pl, wchar_t *out,
			      size_t cap);

/*
 * win_playlists_contains - 判断歌单内是否已包含指定曲目文件名
 */
bool win_playlists_contains(const struct win_playlist *pl,
			    const wchar_t *track_fname);

/*
 * win_playlists_add_track - 向指定歌单加入曲目（自动去重）并保存
 *
 * 返回值: 1 成功新增；0 曲目已在该歌单中；-1 参数无效或失败。
 */
int win_playlists_add_track(struct win_playlist_store *store, int idx,
			    const wchar_t *track_fname);

/*
 * win_playlists_remove_track - 从指定歌单移除曲目（不删除曲库原文件）并保存
 */
bool win_playlists_remove_track(struct win_playlist_store *store, int idx,
				const wchar_t *track_fname);

/*
 * win_playlists_move_track - 调整歌单内曲目的上下排列顺序并保存
 */
bool win_playlists_move_track(struct win_playlist_store *store, int pl_idx,
			      int from_idx, int to_idx);

/*
 * win_playlists_on_track_rename - 曲目重命名或优化替换扩展名时同步更新所有歌单
 */
void win_playlists_on_track_rename(struct win_playlist_store *store,
				   const wchar_t *old_fname,
				   const wchar_t *new_fname);

/*
 * win_playlists_on_track_delete - 曲目从曲库删除时从所有歌单同步移除
 */
void win_playlists_on_track_delete(struct win_playlist_store *store,
				   const wchar_t *track_fname);

/* ---------- 收藏曲目集合（跨升级持久化） ---------- */

struct win_favorites_store {
	wchar_t	(*tracks)[WIN_PATH_CAP];
	int	count;
	int	cap;
};

void win_favorites_load(struct win_favorites_store *fav);
void win_favorites_free(struct win_favorites_store *fav);
bool win_favorites_save(const struct win_favorites_store *fav);
bool win_favorites_contains(const struct win_favorites_store *fav,
			    const wchar_t *track_fname);
bool win_favorites_toggle(struct win_favorites_store *fav,
			  const wchar_t *track_fname);
bool win_favorites_move(struct win_favorites_store *fav,
			int from_idx, int to_idx);
void win_favorites_on_track_rename(struct win_favorites_store *fav,
				   const wchar_t *old_fname,
				   const wchar_t *new_fname);
void win_favorites_on_track_delete(struct win_favorites_store *fav,
				   const wchar_t *track_fname);

/* ---------- 首页三大入口卡片自定义封面（歌单 / 收藏 / 曲库） ---------- */

enum win_home_card {
	HOME_CARD_PLAYLISTS = 0,
	HOME_CARD_FAVORITES = 1,
	HOME_CARD_LIBRARY = 2,
	HOME_CARD_COUNT = 3,
};

bool win_home_cover_get(enum win_home_card card, wchar_t *out, size_t cap);
bool win_home_cover_is_none(enum win_home_card card);
bool win_home_cover_set(enum win_home_card card, const wchar_t *src_image);
bool win_home_cover_set_cropped(enum win_home_card card,
				const wchar_t *src_image,
				float cx, float cy, float cw, float ch);
bool win_home_cover_set_none(enum win_home_card card);
bool win_home_cover_clear(enum win_home_card card);

/*
 * win_playlists_orphan_bytes - 统计 playlists 目录中未被引用的残留封面字节数
 */
uint64_t win_playlists_orphan_bytes(void);

/*
 * win_playlists_gc_orphans - 清理 playlists 目录中未被引用的残留封面文件
 *
 * 返回值: 实际释放的字节数。
 */
uint64_t win_playlists_gc_orphans(void);

#endif /* LUMIGTK_WIN_PLAYLISTS_H */
