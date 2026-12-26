/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_PLAYLISTS_H
#define LUMIGTK_PLAYLISTS_H

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

struct playlist_item {
	char		*id;
	char		*name;
	char		*cover_file;
	GPtrArray	*tracks;	/* char * 文件名（不含目录） */
};

struct playlist_store {
	GPtrArray	*items;		/* struct playlist_item * */
};

struct favorites_store {
	GPtrArray	*tracks;	/* char * 文件名（不含目录） */
};

enum home_card_kind {
	HOME_CARD_PLAYLISTS = 0,
	HOME_CARD_FAVORITES = 1,
	HOME_CARD_LIBRARY = 2,
	HOME_CARD_COUNT = 3,
};

void playlists_load(struct playlist_store *st);
void playlists_free(struct playlist_store *st);
bool playlists_save(const struct playlist_store *st);
int playlists_create(struct playlist_store *st, const char *name);
bool playlists_rename(struct playlist_store *st, int idx, const char *name);
bool playlists_delete(struct playlist_store *st, int idx);
#define COVER_NONE_SENTINEL	":none"

bool playlists_set_cover(struct playlist_store *st, int idx,
			 const char *src_image);
bool playlists_set_cover_cropped(struct playlist_store *st, int idx,
				 const char *src_image,
				 float cx, float cy, float cw, float ch);
bool playlists_set_cover_none(struct playlist_store *st, int idx);
bool playlists_clear_cover(struct playlist_store *st, int idx);
bool playlists_cover_is_none(const struct playlist_item *pl);
char *playlists_cover_path(const struct playlist_item *pl);
bool playlists_contains(const struct playlist_item *pl, const char *fname);
int playlists_add_track(struct playlist_store *st, int idx, const char *fname);
bool playlists_remove_track(struct playlist_store *st, int idx,
			    const char *fname);
bool playlists_move_track(struct playlist_store *st, int pl_idx,
			  int from_idx, int to_idx);
void playlists_on_track_rename(struct playlist_store *st,
			       const char *old_fname, const char *new_fname);
void playlists_on_track_delete(struct playlist_store *st, const char *fname);

void favorites_load(struct favorites_store *fav);
void favorites_free(struct favorites_store *fav);
bool favorites_save(const struct favorites_store *fav);
bool favorites_contains(const struct favorites_store *fav, const char *fname);
bool favorites_toggle(struct favorites_store *fav, const char *fname);
bool favorites_move_track(struct favorites_store *fav, const char *fname,
			  int delta);
void favorites_on_track_rename(struct favorites_store *fav,
			       const char *old_fname, const char *new_fname);
void favorites_on_track_delete(struct favorites_store *fav, const char *fname);

char *home_cover_get(enum home_card_kind card);
bool home_cover_is_none(enum home_card_kind card);
bool home_cover_set(enum home_card_kind card, const char *src_image);
bool home_cover_set_cropped(enum home_card_kind card, const char *src_image,
			    float cx, float cy, float cw, float ch);
bool home_cover_set_none(enum home_card_kind card);
bool home_cover_clear(enum home_card_kind card);

uint64_t playlists_orphan_bytes(const struct playlist_store *st);
uint64_t playlists_gc_orphans(const struct playlist_store *st);

#endif /* LUMIGTK_PLAYLISTS_H */
