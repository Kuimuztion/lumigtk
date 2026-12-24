/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 歌曲封面持久化、内存缓存、内嵌封面提取、孤立清理与多通盒式模糊底图生成。
 */
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "covers.h"

#define COVER_MAX_DIM	640
#define BLUR_MAX_DIM	160
#define BLUR_RADIUS	14
#define BLUR_PASSES	3

struct cover_rec {
	char *custom_file;
	char *auto_file;
};

static GMutex cover_lock;
static GHashTable *cover_cache;

static void cover_rec_free(gpointer p)
{
	struct cover_rec *r = p;

	if (!r)
		return;
	g_free(r->custom_file);
	g_free(r->auto_file);
	g_free(r);
}

static char *index_path(void)
{
	char *dir = config_dir();
	char *p = g_build_filename(dir, "covers.tsv", NULL);

	g_free(dir);
	return p;
}

static void ensure_loaded_locked(void)
{
	char *p;
	char *content = NULL;

	if (cover_cache)
		return;
	cover_cache = g_hash_table_new_full(g_str_hash, g_str_equal,
					    g_free, cover_rec_free);
	p = index_path();
	if (g_file_get_contents(p, &content, NULL, NULL) && content) {
		gchar **lines = g_strsplit(content, "\n", -1);
		guint i;

		for (i = 0; lines[i]; ++i) {
			gchar **cols;
			struct cover_rec *r;

			if (!lines[i][0] || lines[i][0] == '#')
				continue;
			cols = g_strsplit(lines[i], "\t", 3);
			if (g_strv_length(cols) >= 3 && cols[0][0]) {
				r = g_new0(struct cover_rec, 1);
				if (is_safe_basename(cols[1]))
					r->custom_file = g_strdup(cols[1]);
				if (is_safe_basename(cols[2]))
					r->auto_file = g_strdup(cols[2]);
				g_hash_table_replace(cover_cache,
						     g_strdup(cols[0]), r);
			}
			g_strfreev(cols);
		}
		g_strfreev(lines);
		g_free(content);
	}
	g_free(p);
}

static void save_index_locked(void)
{
	GString *buf = g_string_new("# lumigtk-covers v1\n");
	GHashTableIter it;
	gpointer k, v;
	char *p = index_path();

	g_hash_table_iter_init(&it, cover_cache);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		const char *fname = k;
		const struct cover_rec *r = v;

		if ((!r->custom_file || !*r->custom_file) &&
		    (!r->auto_file || !*r->auto_file))
			continue;
		g_string_append_printf(buf, "%s\t%s\t%s\n", fname,
				       r->custom_file ? r->custom_file : "",
				       r->auto_file ? r->auto_file : "");
	}
	atomic_write_file(p, buf->str, buf->len);
	g_string_free(buf, TRUE);
	g_free(p);
}

static bool is_file_referenced_locked(const char *file_name)
{
	GHashTableIter it;
	gpointer k, v;

	if (!file_name || !*file_name)
		return false;
	g_hash_table_iter_init(&it, cover_cache);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		const struct cover_rec *r = v;

		if ((r->custom_file && strcmp(r->custom_file, file_name) == 0) ||
		    (r->auto_file && strcmp(r->auto_file, file_name) == 0))
			return true;
	}
	return false;
}

static void delete_cover_if_unused_locked(const char *file_name)
{
	char *dir;
	char *full;

	if (!is_safe_basename(file_name) ||
	    is_file_referenced_locked(file_name))
		return;
	dir = covers_dir();
	full = g_build_filename(dir, file_name, NULL);
	g_unlink(full);
	g_free(full);
	g_free(dir);
}

bool covers_save_scaled_jpeg(const char *src_path, const char *dst_path,
			     int max_dim, bool square_crop)
{
	GdkPixbuf *raw;
	GdkPixbuf *work = NULL;
	GdkPixbuf *scaled = NULL;
	int iw = 0, ih = 0;
	int w, h;
	bool ok;

	if (!src_path || !dst_path || max_dim < 16)
		return false;
	/* 解码前先探查图片头尺寸，防御超高分辨率图片解压炸弹 OOM */
	if (!gdk_pixbuf_get_file_info(src_path, &iw, &ih) ||
	    iw <= 0 || ih <= 0 || iw > 16384 || ih > 16384)
		return false;
	if (iw > max_dim * 4 || ih > max_dim * 4)
		raw = gdk_pixbuf_new_from_file_at_scale(
			src_path, max_dim * 2, max_dim * 2, TRUE, NULL);
	else
		raw = gdk_pixbuf_new_from_file(src_path, NULL);
	if (!raw)
		return false;
	w = gdk_pixbuf_get_width(raw);
	h = gdk_pixbuf_get_height(raw);
	if (w <= 0 || h <= 0) {
		g_object_unref(raw);
		return false;
	}

	if (square_crop) {
		int side = w < h ? w : h;
		int sx = (w - side) / 2;
		int sy = (h - side) / 2;
		int out_dim = side < max_dim ? side : max_dim;

		work = gdk_pixbuf_new_subpixbuf(raw, sx, sy, side, side);
		if (out_dim < side)
			scaled = gdk_pixbuf_scale_simple(
				work, out_dim, out_dim, GDK_INTERP_BILINEAR);
		else
			scaled = g_object_ref(work);
	} else {
		int longest = w > h ? w : h;

		if (longest > max_dim) {
			double ratio = (double)max_dim / (double)longest;
			int nw = (int)(w * ratio + 0.5);
			int nh = (int)(h * ratio + 0.5);

			if (nw < 1)
				nw = 1;
			if (nh < 1)
				nh = 1;
			scaled = gdk_pixbuf_scale_simple(
				raw, nw, nh, GDK_INTERP_BILINEAR);
		} else {
			scaled = g_object_ref(raw);
		}
	}

	ok = scaled && gdk_pixbuf_save(scaled, dst_path, "jpeg", NULL,
				       "quality", "88", NULL);
	if (scaled)
		g_object_unref(scaled);
	if (work)
		g_object_unref(work);
	g_object_unref(raw);
	return ok;
}

char *covers_get_path(const char *track_fname, bool *out_is_custom)
{
	char *dir;
	char *res = NULL;
	struct cover_rec *r;

	if (out_is_custom)
		*out_is_custom = false;
	if (!track_fname || !*track_fname)
		return NULL;

	dir = covers_dir();
	g_mutex_lock(&cover_lock);
	ensure_loaded_locked();
	r = g_hash_table_lookup(cover_cache, track_fname);
	if (r) {
		if (is_safe_basename(r->custom_file)) {
			char *cand = g_build_filename(dir, r->custom_file, NULL);

			if (g_file_test(cand, G_FILE_TEST_IS_REGULAR)) {
				res = cand;
				if (out_is_custom)
					*out_is_custom = true;
			} else {
				g_free(cand);
			}
		}
		if (!res && is_safe_basename(r->auto_file)) {
			char *cand = g_build_filename(dir, r->auto_file, NULL);

			if (g_file_test(cand, G_FILE_TEST_IS_REGULAR))
				res = cand;
			else
				g_free(cand);
		}
	}
	g_mutex_unlock(&cover_lock);
	g_free(dir);
	return res;
}

static bool store_cover(const char *track_fname, const char *src_image,
			bool is_custom)
{
	char *dir;
	char *new_name;
	char *dst_path;
	struct cover_rec *r;
	char *old_custom = NULL;
	char *old_auto = NULL;

	if (!track_fname || !*track_fname || !src_image || !*src_image)
		return false;

	dir = covers_dir();
	if (!is_custom) {
		g_mutex_lock(&cover_lock);
		ensure_loaded_locked();
		r = g_hash_table_lookup(cover_cache, track_fname);
		if (r && r->custom_file && *r->custom_file) {
			char *cf = g_build_filename(dir, r->custom_file, NULL);
			bool exists = g_file_test(cf, G_FILE_TEST_IS_REGULAR);

			g_free(cf);
			if (exists) {
				g_mutex_unlock(&cover_lock);
				g_free(dir);
				return true;
			}
		}
		g_mutex_unlock(&cover_lock);
	}

	new_name = g_strdup_printf("%s_%08x%04x.jpg",
				   is_custom ? "cus" : "auto",
				   g_random_int(), g_random_int() & 0xFFFF);
	dst_path = g_build_filename(dir, new_name, NULL);
	if (!covers_save_scaled_jpeg(src_image, dst_path, COVER_MAX_DIM, true)) {
		g_unlink(dst_path);
		g_free(dst_path);
		g_free(new_name);
		g_free(dir);
		return false;
	}

	g_mutex_lock(&cover_lock);
	ensure_loaded_locked();
	r = g_hash_table_lookup(cover_cache, track_fname);
	if (!r) {
		r = g_new0(struct cover_rec, 1);
		g_hash_table_replace(cover_cache, g_strdup(track_fname), r);
	}
	if (is_custom) {
		old_custom = r->custom_file;
		old_auto = r->auto_file;
		r->custom_file = new_name;
		r->auto_file = NULL;
	} else {
		old_auto = r->auto_file;
		r->auto_file = new_name;
	}
	save_index_locked();
	if (old_custom) {
		delete_cover_if_unused_locked(old_custom);
		g_free(old_custom);
	}
	if (old_auto) {
		delete_cover_if_unused_locked(old_auto);
		g_free(old_auto);
	}
	g_mutex_unlock(&cover_lock);
	g_free(dst_path);
	g_free(dir);
	return true;
}

bool covers_set_custom(const char *track_fname, const char *src_image)
{
	return store_cover(track_fname, src_image, true);
}

bool covers_set_auto(const char *track_fname, const char *src_image)
{
	return store_cover(track_fname, src_image, false);
}

bool covers_clear_custom(const char *track_fname)
{
	struct cover_rec *r;
	char *old_custom = NULL;

	if (!track_fname || !*track_fname)
		return false;
	g_mutex_lock(&cover_lock);
	ensure_loaded_locked();
	r = g_hash_table_lookup(cover_cache, track_fname);
	if (!r || !r->custom_file || !*r->custom_file) {
		g_mutex_unlock(&cover_lock);
		return false;
	}
	old_custom = r->custom_file;
	r->custom_file = NULL;
	if (!r->auto_file || !*r->auto_file)
		g_hash_table_remove(cover_cache, track_fname);
	save_index_locked();
	delete_cover_if_unused_locked(old_custom);
	g_mutex_unlock(&cover_lock);
	g_free(old_custom);
	return true;
}

bool covers_extract_embedded(const char *audio_path, const char *track_fname)
{
	char *existing;
	char *wdir;
	char *tmp;
	const char *argv[16];
	char *out = NULL;
	char *err = NULL;
	bool ok = false;

	if (!audio_path || !track_fname)
		return false;
	existing = covers_get_path(track_fname, NULL);
	if (existing) {
		g_free(existing);
		return false;
	}
	wdir = tmp_work_dir();
	tmp = g_strdup_printf("%s/emb_%08x.jpg", wdir, g_random_int());
	argv[0] = "ffmpeg";
	argv[1] = "-hide_banner";
	argv[2] = "-loglevel";
	argv[3] = "error";
	argv[4] = "-y";
	argv[5] = "-i";
	argv[6] = audio_path;
	argv[7] = "-an";
	argv[8] = "-vframes";
	argv[9] = "1";
	argv[10] = tmp;
	argv[11] = NULL;
	if (run_command(argv, &out, &err) &&
	    g_file_test(tmp, G_FILE_TEST_IS_REGULAR))
		ok = covers_set_auto(track_fname, tmp);
	g_unlink(tmp);
	g_free(tmp);
	g_free(wdir);
	g_free(out);
	g_free(err);
	return ok;
}

void covers_on_rename(const char *old_fname, const char *new_fname)
{
	struct cover_rec *old;

	if (!old_fname || !new_fname || strcmp(old_fname, new_fname) == 0)
		return;
	g_mutex_lock(&cover_lock);
	ensure_loaded_locked();
	old = g_hash_table_lookup(cover_cache, old_fname);
	if (old) {
		struct cover_rec *cp = g_new0(struct cover_rec, 1);

		cp->custom_file = g_strdup(old->custom_file);
		cp->auto_file = g_strdup(old->auto_file);
		g_hash_table_remove(cover_cache, old_fname);
		g_hash_table_replace(cover_cache, g_strdup(new_fname), cp);
		save_index_locked();
	}
	g_mutex_unlock(&cover_lock);
}

void covers_on_delete(const char *track_fname)
{
	struct cover_rec *old;
	char *oc = NULL;
	char *oa = NULL;

	if (!track_fname || !*track_fname)
		return;
	g_mutex_lock(&cover_lock);
	ensure_loaded_locked();
	old = g_hash_table_lookup(cover_cache, track_fname);
	if (old) {
		oc = g_strdup(old->custom_file);
		oa = g_strdup(old->auto_file);
		g_hash_table_remove(cover_cache, track_fname);
		save_index_locked();
		delete_cover_if_unused_locked(oc);
		delete_cover_if_unused_locked(oa);
	}
	g_mutex_unlock(&cover_lock);
	g_free(oc);
	g_free(oa);
}

static bool is_file_active_locked(const char *file_name)
{
	GHashTableIter it;
	gpointer k, v;

	if (!file_name || !*file_name)
		return false;
	g_hash_table_iter_init(&it, cover_cache);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		const struct cover_rec *r = v;
		const char *act = (r->custom_file && *r->custom_file)
				  ? r->custom_file : r->auto_file;

		if (act && strcmp(act, file_name) == 0)
			return true;
	}
	return false;
}

static uint64_t scan_orphans(bool do_delete)
{
	char *dir = covers_dir();
	GDir *d = g_dir_open(dir, 0, NULL);
	const char *name;
	uint64_t total = 0;

	if (!d) {
		g_free(dir);
		return 0;
	}
	g_mutex_lock(&cover_lock);
	ensure_loaded_locked();
	if (do_delete) {
		GHashTableIter it;
		gpointer k, v;
		bool dirty = false;

		g_hash_table_iter_init(&it, cover_cache);
		while (g_hash_table_iter_next(&it, &k, &v)) {
			struct cover_rec *r = v;

			if (r->custom_file && *r->custom_file &&
			    r->auto_file && *r->auto_file) {
				g_clear_pointer(&r->auto_file, g_free);
				dirty = true;
			}
		}
		if (dirty)
			save_index_locked();
	}
	while ((name = g_dir_read_name(d))) {
		char *full;
		GStatBuf st;

		/* 跳过活跃封面及正在写入的临时文件，防止误判误删 */
		if (is_file_active_locked(name) ||
		    strstr(name, ".tmp.") != NULL)
			continue;
		full = g_build_filename(dir, name, NULL);
		if (g_lstat(full, &st) == 0 && S_ISREG(st.st_mode)) {
			if (!do_delete || g_unlink(full) == 0)
				total += (uint64_t)st.st_size;
		}
		g_free(full);
	}
	g_mutex_unlock(&cover_lock);
	g_dir_close(d);
	g_free(dir);
	return total;
}

uint64_t covers_orphan_bytes(void)
{
	return scan_orphans(false);
}

uint64_t covers_gc_orphans(void)
{
	return scan_orphans(true);
}

/* ---------- 柔和多通盒式模糊氛围底图 ---------- */

static void blur_h(const uint32_t *src, uint32_t *dst, int w, int h, int r)
{
	int div = r * 2 + 1;
	int y, x, i;

	for (y = 0; y < h; ++y) {
		const uint32_t *row = src + y * w;
		uint32_t *out = dst + y * w;
		int sr = 0, sg = 0, sb = 0;

		for (i = -r; i <= r; ++i) {
			int ix = i < 0 ? 0 : (i >= w ? w - 1 : i);
			uint32_t px = row[ix];

			sr += (px >> 16) & 0xFF;
			sg += (px >> 8) & 0xFF;
			sb += px & 0xFF;
		}
		for (x = 0; x < w; ++x) {
			int ox = x - r;
			int ix = x + r + 1;
			uint32_t opx, ipx;

			out[x] = 0xFF000000U |
				 ((uint32_t)(sr / div) << 16) |
				 ((uint32_t)(sg / div) << 8) |
				 (uint32_t)(sb / div);
			ox = ox < 0 ? 0 : (ox >= w ? w - 1 : ox);
			ix = ix < 0 ? 0 : (ix >= w ? w - 1 : ix);
			opx = row[ox];
			ipx = row[ix];
			sr += (int)((ipx >> 16) & 0xFF) - (int)((opx >> 16) & 0xFF);
			sg += (int)((ipx >> 8) & 0xFF) - (int)((opx >> 8) & 0xFF);
			sb += (int)(ipx & 0xFF) - (int)(opx & 0xFF);
		}
	}
}

static void blur_v(const uint32_t *src, uint32_t *dst, int w, int h, int r)
{
	int div = r * 2 + 1;
	int y, x, i;

	for (x = 0; x < w; ++x) {
		int sr = 0, sg = 0, sb = 0;

		for (i = -r; i <= r; ++i) {
			int iy = i < 0 ? 0 : (i >= h ? h - 1 : i);
			uint32_t px = src[iy * w + x];

			sr += (px >> 16) & 0xFF;
			sg += (px >> 8) & 0xFF;
			sb += px & 0xFF;
		}
		for (y = 0; y < h; ++y) {
			int oy = y - r;
			int iy = y + r + 1;
			uint32_t opx, ipx;

			dst[y * w + x] = 0xFF000000U |
					 ((uint32_t)(sr / div) << 16) |
					 ((uint32_t)(sg / div) << 8) |
					 (uint32_t)(sb / div);
			oy = oy < 0 ? 0 : (oy >= h ? h - 1 : oy);
			iy = iy < 0 ? 0 : (iy >= h ? h - 1 : iy);
			opx = src[oy * w + x];
			ipx = src[iy * w + x];
			sr += (int)((ipx >> 16) & 0xFF) - (int)((opx >> 16) & 0xFF);
			sg += (int)((ipx >> 8) & 0xFF) - (int)((opx >> 8) & 0xFF);
			sb += (int)(ipx & 0xFF) - (int)(opx & 0xFF);
		}
	}
}

cairo_surface_t *covers_make_blurred_surface(const char *image_path)
{
	GdkPixbuf *pb;
	int w, h, stride, nch, x, y, r, p;
	const guchar *px;
	uint32_t *cur;
	uint32_t *tmp;
	cairo_surface_t *surf;
	unsigned char *dst;
	int dstride;

	if (!image_path || !*image_path)
		return NULL;
	pb = gdk_pixbuf_new_from_file_at_scale(image_path, BLUR_MAX_DIM,
					       BLUR_MAX_DIM, TRUE, NULL);
	if (!pb)
		return NULL;
	w = gdk_pixbuf_get_width(pb);
	h = gdk_pixbuf_get_height(pb);
	stride = gdk_pixbuf_get_rowstride(pb);
	nch = gdk_pixbuf_get_n_channels(pb);
	px = gdk_pixbuf_get_pixels(pb);
	if (w < 4 || h < 4 || nch < 3 ||
	    gdk_pixbuf_get_bits_per_sample(pb) != 8) {
		g_object_unref(pb);
		return NULL;
	}

	cur = g_new(uint32_t, (size_t)w * (size_t)h);
	tmp = g_new(uint32_t, (size_t)w * (size_t)h);
	for (y = 0; y < h; ++y) {
		for (x = 0; x < w; ++x) {
			const guchar *q = px + y * stride + x * nch;

			cur[y * w + x] = 0xFF000000U |
					 ((uint32_t)q[0] << 16) |
					 ((uint32_t)q[1] << 8) |
					 (uint32_t)q[2];
		}
	}
	g_object_unref(pb);

	r = BLUR_RADIUS;
	if (r > (w < h ? w : h) / 3)
		r = (w < h ? w : h) / 3;
	if (r < 1)
		r = 1;
	for (p = 0; p < BLUR_PASSES; ++p) {
		blur_h(cur, tmp, w, h, r);
		blur_v(tmp, cur, w, h, r);
	}
	g_free(tmp);

	surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	dst = cairo_image_surface_get_data(surf);
	dstride = cairo_image_surface_get_stride(surf);
	for (y = 0; y < h; ++y)
		memcpy(dst + y * dstride, cur + y * w,
		       (size_t)w * sizeof(uint32_t));
	cairo_surface_mark_dirty(surf);
	g_free(cur);
	return surf;
}
