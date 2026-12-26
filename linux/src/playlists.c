/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 自定义歌单、我的收藏与首页三大入口封面持久化模块（与 Windows win_playlists.c 1:1 一致）。
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "common.h"
#include "covers.h"
#include "playlists.h"

static const char *const home_keys[HOME_CARD_COUNT] = {
	"playlists", "favorites", "library",
};

static char *playlists_file_path(void)
{
	char *dir = config_dir();
	char *p = g_build_filename(dir, "playlists.tsv", NULL);

	g_free(dir);
	return p;
}

static char *favorites_file_path(void)
{
	char *dir = config_dir();
	char *p = g_build_filename(dir, "favorites.tsv", NULL);

	g_free(dir);
	return p;
}

static char *home_covers_file_path(void)
{
	char *dir = config_dir();
	char *p = g_build_filename(dir, "home_covers.tsv", NULL);

	g_free(dir);
	return p;
}

static void playlist_item_free(gpointer p)
{
	struct playlist_item *pl = p;

	if (!pl)
		return;
	g_free(pl->id);
	g_free(pl->name);
	g_free(pl->cover_file);
	if (pl->tracks)
		g_ptr_array_unref(pl->tracks);
	g_free(pl);
}

void playlists_load(struct playlist_store *st)
{
	char *p = playlists_file_path();
	char *content = NULL;

	st->items = g_ptr_array_new_with_free_func(playlist_item_free);
	if (g_file_get_contents(p, &content, NULL, NULL) && content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		struct playlist_item *cur = NULL;
		guint i;

		for (i = 0; lines[i]; ++i) {
			char *ln = lines[i];

			if (!ln[0] || ln[0] == '#')
				continue;
			if (ln[0] == 'P' && ln[1] == '\t') {
				gchar **cols = g_strsplit(ln + 2, "\t", 3);

				if (g_strv_length(cols) >= 2 && cols[0][0] &&
				    cols[1][0]) {
					cur = g_new0(struct playlist_item, 1);
					cur->id = g_strdup(cols[0]);
					cur->name = g_strdup(cols[1]);
					if (g_strv_length(cols) >= 3 &&
					    (strcmp(cols[2],
						    COVER_NONE_SENTINEL) == 0 ||
					     is_safe_basename(cols[2])))
						cur->cover_file = g_strdup(cols[2]);
					cur->tracks = g_ptr_array_new_with_free_func(
						g_free);
					g_ptr_array_add(st->items, cur);
				}
				g_strfreev(cols);
			} else if (ln[0] == 'T' && ln[1] == '\t') {
				const char *rest = ln + 2;
				const char *tab = strchr(rest, '\t');

				if (tab && tab[1]) {
					/* 兼容 Windows 三列格式 T\t<pl_id>\t<track> */
					char *pid = g_strndup(
						rest, (gsize)(tab - rest));
					char *t = g_strstrip(g_strdup(tab + 1));
					guint k;

					for (k = 0; k < st->items->len; ++k) {
						struct playlist_item *it =
							g_ptr_array_index(
								st->items, k);

						if (strcmp(it->id, pid) == 0 &&
						    *t) {
							g_ptr_array_add(
								it->tracks, t);
							t = NULL;
							break;
						}
					}
					g_free(t);
					g_free(pid);
				} else if (cur) {
					char *t = g_strstrip(g_strdup(rest));

					if (*t)
						g_ptr_array_add(cur->tracks, t);
					else
						g_free(t);
				}
			}
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
}

void playlists_free(struct playlist_store *st)
{
	g_clear_pointer(&st->items, g_ptr_array_unref);
}

bool playlists_save(const struct playlist_store *st)
{
	GString *buf = g_string_new("# lumigtk-playlists v1\n");
	char *p = playlists_file_path();
	guint i, j;
	bool ok;

	for (i = 0; st && st->items && i < st->items->len; ++i) {
		const struct playlist_item *pl = g_ptr_array_index(st->items, i);

		g_string_append_printf(buf, "P\t%s\t%s\t%s\n", pl->id, pl->name,
				       pl->cover_file ? pl->cover_file : "");
		for (j = 0; j < pl->tracks->len; ++j) {
			const char *t = g_ptr_array_index(pl->tracks, j);

			g_string_append_printf(buf, "T\t%s\t%s\n", pl->id, t);
		}
	}
	ok = atomic_write_file(p, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(p);
	return ok;
}

static char *clean_pl_name(const char *raw)
{
	char *s;
	char *p;

	if (!raw)
		return g_strdup("");
	s = g_strdup(raw);
	for (p = s; *p; ++p) {
		if (*p == '\t' || *p == '\r' || *p == '\n')
			*p = ' ';
	}
	g_strstrip(s);
	return s;
}

int playlists_create(struct playlist_store *st, const char *name)
{
	char *clean = clean_pl_name(name);
	struct playlist_item *pl;

	if (!*clean) {
		g_free(clean);
		return -1;
	}
	pl = g_new0(struct playlist_item, 1);
	pl->id = g_strdup_printf("%08x%04x", g_random_int(),
				 g_random_int() & 0xFFFF);
	pl->name = clean;
	pl->tracks = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(st->items, pl);
	playlists_save(st);
	return (int)st->items->len - 1;
}

bool playlists_rename(struct playlist_store *st, int idx, const char *name)
{
	struct playlist_item *pl;
	char *clean;

	if (!st || idx < 0 || idx >= (int)st->items->len)
		return false;
	clean = clean_pl_name(name);
	if (!*clean) {
		g_free(clean);
		return false;
	}
	pl = g_ptr_array_index(st->items, idx);
	g_free(pl->name);
	pl->name = clean;
	return playlists_save(st);
}

static bool pl_cover_used_elsewhere(const struct playlist_store *st,
				    const char *cover_file, int skip_idx)
{
	guint i;

	if (!st || !st->items || !cover_file || !*cover_file)
		return false;
	for (i = 0; i < st->items->len; ++i) {
		const struct playlist_item *pl;

		if ((int)i == skip_idx)
			continue;
		pl = g_ptr_array_index(st->items, i);
		if (pl->cover_file && strcmp(pl->cover_file, cover_file) == 0)
			return true;
	}
	return false;
}

bool playlists_delete(struct playlist_store *st, int idx)
{
	struct playlist_item *pl;
	char *old_cov;

	if (!st || idx < 0 || idx >= (int)st->items->len)
		return false;
	pl = g_ptr_array_index(st->items, idx);
	old_cov = g_strdup(pl->cover_file);
	g_ptr_array_remove_index(st->items, (guint)idx);
	if (is_safe_basename(old_cov) &&
	    !pl_cover_used_elsewhere(st, old_cov, -1)) {
		char *dir = playlists_dir();
		char *full = g_build_filename(dir, old_cov, NULL);

		g_unlink(full);
		g_free(full);
		g_free(dir);
	}
	g_free(old_cov);
	return playlists_save(st);
}

bool playlists_set_cover_cropped(struct playlist_store *st, int idx,
				 const char *src_image,
				 float cx, float cy, float cw, float ch)
{
	struct playlist_item *pl;
	char *dir;
	char *tmp_name;
	char *tmp_path;
	char *hex;
	char *new_file;
	char *dst;

	if (!st || idx < 0 || idx >= (int)st->items->len || !src_image)
		return false;
	pl = g_ptr_array_index(st->items, idx);
	dir = playlists_dir();
	tmp_name = g_strdup_printf(".pl_%08x.tmp", g_random_int());
	tmp_path = g_build_filename(dir, tmp_name, NULL);
	g_free(tmp_name);
	if (!covers_save_cropped_jpeg(src_image, tmp_path, cx, cy, cw, ch, 640)) {
		g_unlink(tmp_path);
		g_free(tmp_path);
		g_free(dir);
		return false;
	}
	hex = covers_sha256_file_hex(tmp_path);
	if (!hex) {
		g_unlink(tmp_path);
		g_free(tmp_path);
		g_free(dir);
		return false;
	}
	new_file = g_strdup_printf("pl_%s.jpg", hex);
	g_free(hex);
	dst = g_build_filename(dir, new_file, NULL);
	if (g_file_test(dst, G_FILE_TEST_IS_REGULAR)) {
		g_unlink(tmp_path);
	} else if (!move_or_copy_replace(tmp_path, dst)) {
		g_unlink(tmp_path);
		g_free(tmp_path);
		g_free(dst);
		g_free(new_file);
		g_free(dir);
		return false;
	}
	g_free(tmp_path);
	if (is_safe_basename(pl->cover_file) &&
	    strcmp(pl->cover_file, new_file) != 0 &&
	    !pl_cover_used_elsewhere(st, pl->cover_file, idx)) {
		char *old = g_build_filename(dir, pl->cover_file, NULL);

		g_unlink(old);
		g_free(old);
	}
	g_free(pl->cover_file);
	pl->cover_file = new_file;
	g_free(dst);
	g_free(dir);
	return playlists_save(st);
}

bool playlists_set_cover(struct playlist_store *st, int idx,
			 const char *src_image)
{
	return playlists_set_cover_cropped(st, idx, src_image,
					   0.0f, 0.0f, 1.0f, 1.0f);
}

bool playlists_set_cover_none(struct playlist_store *st, int idx)
{
	struct playlist_item *pl;

	if (!st || idx < 0 || idx >= (int)st->items->len)
		return false;
	pl = g_ptr_array_index(st->items, idx);
	if (is_safe_basename(pl->cover_file) &&
	    !pl_cover_used_elsewhere(st, pl->cover_file, idx)) {
		char *dir = playlists_dir();
		char *old = g_build_filename(dir, pl->cover_file, NULL);

		g_unlink(old);
		g_free(old);
		g_free(dir);
	}
	g_free(pl->cover_file);
	pl->cover_file = g_strdup(COVER_NONE_SENTINEL);
	return playlists_save(st);
}

bool playlists_clear_cover(struct playlist_store *st, int idx)
{
	struct playlist_item *pl;

	if (!st || idx < 0 || idx >= (int)st->items->len)
		return false;
	pl = g_ptr_array_index(st->items, idx);
	if (!pl->cover_file || !*pl->cover_file)
		return false;
	if (is_safe_basename(pl->cover_file) &&
	    !pl_cover_used_elsewhere(st, pl->cover_file, idx)) {
		char *dir = playlists_dir();
		char *old = g_build_filename(dir, pl->cover_file, NULL);

		g_unlink(old);
		g_free(old);
		g_free(dir);
	}
	g_clear_pointer(&pl->cover_file, g_free);
	return playlists_save(st);
}

bool playlists_cover_is_none(const struct playlist_item *pl)
{
	return pl && pl->cover_file &&
	       strcmp(pl->cover_file, COVER_NONE_SENTINEL) == 0;
}

char *playlists_cover_path(const struct playlist_item *pl)
{
	char *dir;
	char *full;

	if (!pl || playlists_cover_is_none(pl) ||
	    !is_safe_basename(pl->cover_file))
		return NULL;
	dir = playlists_dir();
	full = g_build_filename(dir, pl->cover_file, NULL);
	g_free(dir);
	if (g_file_test(full, G_FILE_TEST_IS_REGULAR))
		return full;
	g_free(full);
	return NULL;
}

bool playlists_contains(const struct playlist_item *pl, const char *fname)
{
	guint i;

	if (!pl || !fname)
		return false;
	for (i = 0; i < pl->tracks->len; ++i) {
		if (strcmp(g_ptr_array_index(pl->tracks, i), fname) == 0)
			return true;
	}
	return false;
}

int playlists_add_track(struct playlist_store *st, int idx, const char *fname)
{
	struct playlist_item *pl;

	if (!st || idx < 0 || idx >= (int)st->items->len || !fname || !*fname)
		return -1;
	pl = g_ptr_array_index(st->items, idx);
	if (playlists_contains(pl, fname))
		return 0;
	g_ptr_array_add(pl->tracks, g_strdup(fname));
	playlists_save(st);
	return 1;
}

bool playlists_remove_track(struct playlist_store *st, int idx,
			    const char *fname)
{
	struct playlist_item *pl;
	guint i;

	if (!st || idx < 0 || idx >= (int)st->items->len || !fname)
		return false;
	pl = g_ptr_array_index(st->items, idx);
	for (i = 0; i < pl->tracks->len; ++i) {
		if (strcmp(g_ptr_array_index(pl->tracks, i), fname) == 0) {
			g_ptr_array_remove_index(pl->tracks, i);
			playlists_save(st);
			return true;
		}
	}
	return false;
}

bool playlists_move_track(struct playlist_store *st, int pl_idx,
			  int from_idx, int to_idx)
{
	struct playlist_item *pl;
	char *moved;

	if (!st || pl_idx < 0 || pl_idx >= (int)st->items->len)
		return false;
	pl = g_ptr_array_index(st->items, pl_idx);
	if (from_idx < 0 || from_idx >= (int)pl->tracks->len ||
	    to_idx < 0 || to_idx >= (int)pl->tracks->len ||
	    from_idx == to_idx)
		return false;
	moved = g_strdup(g_ptr_array_index(pl->tracks, from_idx));
	g_ptr_array_remove_index(pl->tracks, (guint)from_idx);
	g_ptr_array_insert(pl->tracks, to_idx, moved);
	return playlists_save(st);
}

void playlists_on_track_rename(struct playlist_store *st,
			       const char *old_fname, const char *new_fname)
{
	guint i, j;
	bool changed = false;

	if (!st || !st->items || !old_fname || !new_fname ||
	    strcmp(old_fname, new_fname) == 0)
		return;
	for (i = 0; i < st->items->len; ++i) {
		struct playlist_item *pl = g_ptr_array_index(st->items, i);

		for (j = 0; j < pl->tracks->len; ++j) {
			if (strcmp(g_ptr_array_index(pl->tracks, j),
				   old_fname) == 0) {
				g_free(pl->tracks->pdata[j]);
				pl->tracks->pdata[j] = g_strdup(new_fname);
				changed = true;
			}
		}
	}
	if (changed)
		playlists_save(st);
}

void playlists_on_track_delete(struct playlist_store *st, const char *fname)
{
	guint i, j;
	bool changed = false;

	if (!st || !st->items || !fname)
		return;
	for (i = 0; i < st->items->len; ++i) {
		struct playlist_item *pl = g_ptr_array_index(st->items, i);

		for (j = pl->tracks->len; j > 0; --j) {
			if (strcmp(g_ptr_array_index(pl->tracks, j - 1),
				   fname) == 0) {
				g_ptr_array_remove_index(pl->tracks, j - 1);
				changed = true;
			}
		}
	}
	if (changed)
		playlists_save(st);
}

/* ---------- 我的收藏 ---------- */

void favorites_load(struct favorites_store *fav)
{
	char *p = favorites_file_path();
	char *content = NULL;

	fav->tracks = g_ptr_array_new_with_free_func(g_free);
	if (g_file_get_contents(p, &content, NULL, NULL) && content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		guint i;

		for (i = 0; lines[i]; ++i) {
			char *t = g_strstrip(lines[i]);

			if (*t && *t != '#')
				g_ptr_array_add(fav->tracks, g_strdup(t));
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
}

void favorites_free(struct favorites_store *fav)
{
	g_clear_pointer(&fav->tracks, g_ptr_array_unref);
}

bool favorites_save(const struct favorites_store *fav)
{
	GString *buf = g_string_new("# lumigtk-favorites v1\n");
	char *p = favorites_file_path();
	guint i;
	bool ok;

	for (i = 0; fav && fav->tracks && i < fav->tracks->len; ++i) {
		g_string_append(buf, g_ptr_array_index(fav->tracks, i));
		g_string_append_c(buf, '\n');
	}
	ok = atomic_write_file(p, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(p);
	return ok;
}

bool favorites_contains(const struct favorites_store *fav, const char *fname)
{
	guint i;

	if (!fav || !fav->tracks || !fname)
		return false;
	for (i = 0; i < fav->tracks->len; ++i) {
		if (strcmp(g_ptr_array_index(fav->tracks, i), fname) == 0)
			return true;
	}
	return false;
}

bool favorites_toggle(struct favorites_store *fav, const char *fname)
{
	guint i;

	if (!fav || !fav->tracks || !fname || !*fname)
		return false;
	for (i = 0; i < fav->tracks->len; ++i) {
		if (strcmp(g_ptr_array_index(fav->tracks, i), fname) == 0) {
			g_ptr_array_remove_index(fav->tracks, i);
			favorites_save(fav);
			return false;
		}
	}
	g_ptr_array_insert(fav->tracks, 0, g_strdup(fname));
	favorites_save(fav);
	return true;
}

bool favorites_move_track(struct favorites_store *fav, const char *fname,
			  int delta)
{
	guint i;
	int target;
	gpointer tmp;

	if (!fav || !fav->tracks || !fname || delta == 0)
		return false;
	for (i = 0; i < fav->tracks->len; ++i) {
		if (strcmp(g_ptr_array_index(fav->tracks, i), fname) != 0)
			continue;
		target = (int)i + delta;
		if (target < 0 || target >= (int)fav->tracks->len)
			return false;
		tmp = fav->tracks->pdata[i];
		fav->tracks->pdata[i] = fav->tracks->pdata[target];
		fav->tracks->pdata[target] = tmp;
		return favorites_save(fav);
	}
	return false;
}

void favorites_on_track_rename(struct favorites_store *fav,
			       const char *old_fname, const char *new_fname)
{
	guint i;
	bool changed = false;

	if (!fav || !fav->tracks || !old_fname || !new_fname)
		return;
	for (i = 0; i < fav->tracks->len; ++i) {
		if (strcmp(g_ptr_array_index(fav->tracks, i), old_fname) == 0) {
			g_free(fav->tracks->pdata[i]);
			fav->tracks->pdata[i] = g_strdup(new_fname);
			changed = true;
		}
	}
	if (changed)
		favorites_save(fav);
}

void favorites_on_track_delete(struct favorites_store *fav, const char *fname)
{
	guint i;
	bool changed = false;

	if (!fav || !fav->tracks || !fname)
		return;
	for (i = fav->tracks->len; i > 0; --i) {
		if (strcmp(g_ptr_array_index(fav->tracks, i - 1), fname) == 0) {
			g_ptr_array_remove_index(fav->tracks, i - 1);
			changed = true;
		}
	}
	if (changed)
		favorites_save(fav);
}

/* ---------- 首页三大入口卡片自定义封面 ---------- */

static void load_home_map(char *names[HOME_CARD_COUNT])
{
	char *p = home_covers_file_path();
	char *content = NULL;
	int i;

	for (i = 0; i < HOME_CARD_COUNT; ++i)
		names[i] = NULL;
	if (g_file_get_contents(p, &content, NULL, NULL) && content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		guint k;

		for (k = 0; lines[k]; ++k) {
			gchar **cols = g_strsplit(lines[k], "\t", 2);

			if (g_strv_length(cols) == 2 && cols[1][0]) {
				for (i = 0; i < HOME_CARD_COUNT; ++i) {
					if (strcmp(cols[0], home_keys[i]) == 0) {
						char *val = g_strstrip(cols[1]);

						if (strcmp(val,
							   COVER_NONE_SENTINEL) == 0 ||
						    is_safe_basename(val)) {
							g_free(names[i]);
							names[i] = g_strdup(val);
						}
					}
				}
			}
			g_strfreev(cols);
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
}

static bool save_home_map(char *const names[HOME_CARD_COUNT])
{
	GString *buf = g_string_new("# lumigtk-home-covers v1\n");
	char *p = home_covers_file_path();
	int i;
	bool ok;

	for (i = 0; i < HOME_CARD_COUNT; ++i) {
		if (names[i] && *names[i])
			g_string_append_printf(buf, "%s\t%s\n",
					       home_keys[i], names[i]);
	}
	ok = atomic_write_file(p, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(p);
	return ok;
}

bool home_cover_is_none(enum home_card_kind card)
{
	char *names[HOME_CARD_COUNT];
	bool is_none = false;
	int i;

	if (card < 0 || card >= HOME_CARD_COUNT)
		return false;
	load_home_map(names);
	if (names[card] && strcmp(names[card], COVER_NONE_SENTINEL) == 0)
		is_none = true;
	for (i = 0; i < HOME_CARD_COUNT; ++i)
		g_free(names[i]);
	return is_none;
}

char *home_cover_get(enum home_card_kind card)
{
	char *names[HOME_CARD_COUNT];
	char *res = NULL;
	int i;

	if (card < 0 || card >= HOME_CARD_COUNT)
		return NULL;
	load_home_map(names);
	if (names[card] && *names[card] &&
	    strcmp(names[card], COVER_NONE_SENTINEL) != 0) {
		char *dir = playlists_dir();
		char *full = g_build_filename(dir, names[card], NULL);

		if (g_file_test(full, G_FILE_TEST_IS_REGULAR))
			res = full;
		else
			g_free(full);
		g_free(dir);
	}
	for (i = 0; i < HOME_CARD_COUNT; ++i)
		g_free(names[i]);
	return res;
}

bool home_cover_set_cropped(enum home_card_kind card, const char *src_image,
			    float cx, float cy, float cw, float ch)
{
	char *names[HOME_CARD_COUNT];
	char *dir;
	char *new_file;
	char *dst;
	bool ok = false;
	int i;

	if (card < 0 || card >= HOME_CARD_COUNT || !src_image)
		return false;
	dir = playlists_dir();
	new_file = g_strdup_printf("home_%s_%08x.jpg",
				   home_keys[card], g_random_int());
	dst = g_build_filename(dir, new_file, NULL);
	if (!covers_save_cropped_jpeg(src_image, dst, cx, cy, cw, ch, 960)) {
		g_unlink(dst);
		g_free(dst);
		g_free(new_file);
		g_free(dir);
		return false;
	}
	load_home_map(names);
	if (is_safe_basename(names[card])) {
		char *old = g_build_filename(dir, names[card], NULL);

		g_unlink(old);
		g_free(old);
	}
	g_free(names[card]);
	names[card] = new_file;
	ok = save_home_map(names);
	for (i = 0; i < HOME_CARD_COUNT; ++i)
		g_free(names[i]);
	g_free(dst);
	g_free(dir);
	return ok;
}

bool home_cover_set(enum home_card_kind card, const char *src_image)
{
	return home_cover_set_cropped(card, src_image, 0.0f, 0.0f, 1.0f, 1.0f);
}

bool home_cover_set_none(enum home_card_kind card)
{
	char *names[HOME_CARD_COUNT];
	bool ok;
	int i;

	if (card < 0 || card >= HOME_CARD_COUNT)
		return false;
	load_home_map(names);
	if (is_safe_basename(names[card])) {
		char *dir = playlists_dir();
		char *old = g_build_filename(dir, names[card], NULL);

		g_unlink(old);
		g_free(old);
		g_free(dir);
	}
	g_free(names[card]);
	names[card] = g_strdup(COVER_NONE_SENTINEL);
	ok = save_home_map(names);
	for (i = 0; i < HOME_CARD_COUNT; ++i)
		g_free(names[i]);
	return ok;
}

bool home_cover_clear(enum home_card_kind card)
{
	char *names[HOME_CARD_COUNT];
	bool changed = false;
	int i;

	if (card < 0 || card >= HOME_CARD_COUNT)
		return false;
	load_home_map(names);
	if (names[card] && *names[card]) {
		if (is_safe_basename(names[card])) {
			char *dir = playlists_dir();
			char *old = g_build_filename(dir, names[card], NULL);

			g_unlink(old);
			g_free(old);
			g_free(dir);
		}
		g_clear_pointer(&names[card], g_free);
		save_home_map(names);
		changed = true;
	}
	for (i = 0; i < HOME_CARD_COUNT; ++i)
		g_free(names[i]);
	return changed;
}

static uint64_t scan_pl_orphans(const struct playlist_store *st, bool do_del)
{
	GHashTable *live = g_hash_table_new_full(g_str_hash, g_str_equal,
						 g_free, NULL);
	char *names[HOME_CARD_COUNT];
	char *dir = playlists_dir();
	GDir *d;
	const char *name;
	uint64_t total = 0;
	guint i;

	for (i = 0; st && st->items && i < st->items->len; ++i) {
		const struct playlist_item *pl = g_ptr_array_index(st->items, i);

		if (pl->cover_file && *pl->cover_file)
			g_hash_table_add(live, g_strdup(pl->cover_file));
	}
	load_home_map(names);
	for (i = 0; i < HOME_CARD_COUNT; ++i) {
		if (names[i] && *names[i])
			g_hash_table_add(live, names[i]);
		else
			g_free(names[i]);
	}

	d = g_dir_open(dir, 0, NULL);
	if (d) {
		while ((name = g_dir_read_name(d))) {
			char *full;
			GStatBuf stbuf;

			if (g_hash_table_contains(live, name) ||
			    strstr(name, ".tmp.") != NULL ||
			    g_str_has_suffix(name, ".tmp"))
				continue;
			full = g_build_filename(dir, name, NULL);
			if (g_lstat(full, &stbuf) == 0 && S_ISREG(stbuf.st_mode)) {
				if (!do_del || g_unlink(full) == 0)
					total += (uint64_t)stbuf.st_size;
			}
			g_free(full);
		}
		g_dir_close(d);
	}
	g_free(dir);
	g_hash_table_unref(live);
	return total;
}

uint64_t playlists_orphan_bytes(const struct playlist_store *st)
{
	return scan_pl_orphans(st, false);
}

uint64_t playlists_gc_orphans(const struct playlist_store *st)
{
	return scan_pl_orphans(st, true);
}
