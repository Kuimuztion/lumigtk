/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 歌曲封面管理与 WIC 图像处理模块：
 * - 统一管理 %LOCALAPPDATA%\lumigtk\covers\ 与 covers.tsv 持久化索引
 * - 支持自动封面（视频缩略图 / 内嵌专辑图）与用户自定义封面（独立保存，优先级最高）
 * - 曲目重命名、删除及音频优化替换（.flac -> .m4a）时自动同步封面映射
 * - 后台异步解码正方形封面、生成柔和氛围模糊底图并提取封面 Monet 三色
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_covers.h"
#include "win_messages.h"

#define COVERS_HEADER_LINE	"# lumigtk-covers v1"
#define COVER_SAVE_DIM		1280
#define COVER_DISPLAY_DIM	400
#define BLUR_GRID_DIM		320
#define BLUR_RADIUS		4

struct cover_rec {
	wchar_t	track_fname[WIN_PATH_CAP];
	wchar_t	auto_file[256];
	wchar_t	custom_file[256];
};

struct cover_table {
	struct cover_rec	*items;
	int			count;
	int			cap;
};

struct cover_async_req {
	HWND		hwnd;
	uintptr_t	req_id;
	wchar_t		audio_path[WIN_PATH_CAP];
	wchar_t		track_fname[WIN_PATH_CAP];
};

static CRITICAL_SECTION g_cov_cs;
static INIT_ONCE g_cov_once = INIT_ONCE_STATIC_INIT;
static struct cover_table g_cov_cache;
static bool g_cov_cache_loaded;

static BOOL CALLBACK init_cov_cs(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	(void)once;
	(void)param;
	(void)ctx;
	InitializeCriticalSection(&g_cov_cs);
	return TRUE;
}

static void lock_cov(void)
{
	InitOnceExecuteOnce(&g_cov_once, init_cov_cs, NULL, NULL);
	EnterCriticalSection(&g_cov_cs);
}

static void unlock_cov(void)
{
	LeaveCriticalSection(&g_cov_cs);
}

bool win_covers_dir(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	n = _snwprintf(out, cap, L"%ls\\covers", base);
	if (n <= 0 || (size_t)n >= cap)
		return false;
	return win_ensure_dir(out);
}

static bool index_file_path(wchar_t *out, size_t cap)
{
	wchar_t base[WIN_PATH_CAP];
	int n;

	if (!win_config_dir(base, WIN_PATH_CAP))
		return false;
	n = _snwprintf(out, cap, L"%ls\\covers.tsv", base);
	return n > 0 && (size_t)n < cap;
}

static uint64_t fnv1a_wide_ci(const wchar_t *s)
{
	uint64_t h = 1469598103934665603ULL;

	while (s && *s) {
		wchar_t c = *s++;

		if (c >= L'A' && c <= L'Z')
			c = (wchar_t)(c - L'A' + L'a');
		h ^= (uint64_t)(unsigned short)c;
		h *= 1099511628211ULL;
	}
	return h;
}

static int table_find(const struct cover_table *t, const wchar_t *fname)
{
	int i;

	for (i = 0; i < t->count; ++i) {
		if (_wcsicmp(t->items[i].track_fname, fname) == 0)
			return i;
	}
	return -1;
}

static struct cover_rec *table_upsert(struct cover_table *t,
				      const wchar_t *fname)
{
	int idx = table_find(t, fname);
	struct cover_rec *r;

	if (idx >= 0)
		return &t->items[idx];
	if (t->count >= t->cap) {
		int ncap = t->cap ? t->cap * 2 : 64;
		struct cover_rec *ni = realloc(t->items,
					       (size_t)ncap * sizeof(*ni));

		if (!ni)
			return NULL;
		t->items = ni;
		t->cap = ncap;
	}
	r = &t->items[t->count++];
	memset(r, 0, sizeof(*r));
	_snwprintf(r->track_fname, WIN_PATH_CAP, L"%ls", fname);
	r->track_fname[WIN_PATH_CAP - 1] = L'\0';
	return r;
}

static void table_remove_idx(struct cover_table *t, int idx)
{
	int i;

	if (idx < 0 || idx >= t->count)
		return;
	for (i = idx; i + 1 < t->count; ++i)
		t->items[i] = t->items[i + 1];
	--t->count;
}

static bool file_referenced_elsewhere(const struct cover_table *t,
				      const wchar_t *cfile, int skip_idx)
{
	int i;

	if (!cfile || !*cfile)
		return false;
	for (i = 0; i < t->count; ++i) {
		if (i == skip_idx)
			continue;
		if ((t->items[i].auto_file[0] &&
		     _wcsicmp(t->items[i].auto_file, cfile) == 0) ||
		    (t->items[i].custom_file[0] &&
		     _wcsicmp(t->items[i].custom_file, cfile) == 0))
			return true;
	}
	return false;
}

static void delete_cover_file_if_unused(const struct cover_table *t,
					const wchar_t *cfile, int skip_idx)
{
	wchar_t cdir[WIN_PATH_CAP];
	wchar_t full[WIN_PATH_CAP];

	if (!win_is_safe_basename(cfile))
		return;
	if (file_referenced_elsewhere(t, cfile, skip_idx))
		return;
	if (!win_covers_dir(cdir, WIN_PATH_CAP))
		return;
	_snwprintf(full, WIN_PATH_CAP, L"%ls\\%ls", cdir, cfile);
	full[WIN_PATH_CAP - 1] = L'\0';
	DeleteFileW(full);
}

static void table_load_locked(struct cover_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	char line[WIN_PATH_CAP * 4 + 512];
	FILE *fp;

	memset(t, 0, sizeof(*t));
	if (!index_file_path(path, WIN_PATH_CAP))
		return;
	fp = _wfopen(path, L"rb");
	if (!fp)
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *t1;
		char *t2;
		size_t len = strlen(line);
		wchar_t *wtrack = NULL;
		wchar_t *wauto = NULL;
		wchar_t *wcustom = NULL;
		struct cover_rec *r;

		while (len > 0 && (line[len - 1] == '\n' ||
				   line[len - 1] == '\r'))
			line[--len] = '\0';
		if (!line[0] || line[0] == '#')
			continue;
		t1 = strchr(line, '\t');
		if (!t1)
			continue;
		*t1++ = '\0';
		t2 = strchr(t1, '\t');
		if (!t2)
			continue;
		*t2++ = '\0';

		wtrack = win_utf8_to_wide(line);
		wauto = *t1 ? win_utf8_to_wide(t1) : NULL;
		wcustom = *t2 ? win_utf8_to_wide(t2) : NULL;
		if (wtrack && *wtrack) {
			r = table_upsert(t, wtrack);
			if (r) {
				if (win_is_safe_basename(wauto))
					_snwprintf(r->auto_file, 256,
						   L"%ls", wauto);
				if (win_is_safe_basename(wcustom))
					_snwprintf(r->custom_file, 256,
						   L"%ls", wcustom);
			}
		}
		free(wtrack);
		free(wauto);
		free(wcustom);
	}
	fclose(fp);
}

static void table_save_locked(const struct cover_table *t)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t tmp[WIN_PATH_CAP];
	FILE *fp;
	int i;

	if (!index_file_path(path, WIN_PATH_CAP))
		return;
	_snwprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
	tmp[WIN_PATH_CAP - 1] = L'\0';
	fp = _wfopen(tmp, L"wb");
	if (!fp)
		return;
	fprintf(fp, "%s\n", COVERS_HEADER_LINE);
	for (i = 0; i < t->count; ++i) {
		char *u_tr = win_wide_to_utf8(t->items[i].track_fname);
		char *u_au = win_wide_to_utf8(t->items[i].auto_file);
		char *u_cu = win_wide_to_utf8(t->items[i].custom_file);

		if (u_tr) {
			fprintf(fp, "%s\t%s\t%s\n", u_tr,
				u_au ? u_au : "", u_cu ? u_cu : "");
		}
		free(u_tr);
		free(u_au);
		free(u_cu);
	}
	fclose(fp);
	MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
}

/* 通过 WIC 将任意图片居中裁切为正方形并编码为高质量 JPEG 保存到目标路径 */
/* 保留完整长宽比将源图保存为受控尺寸的 JPEG，背景可完整展示且圆形封面自动居中裁切 */
bool win_covers_save_image(const wchar_t *src_path, const wchar_t *dst_path,
			   uint32_t max_dim)
{
	IWICImagingFactory *wic = NULL;
	IWICBitmapDecoder *dec = NULL;
	IWICBitmapFrameDecode *frame = NULL;
	IWICBitmapScaler *scaler = NULL;
	IWICFormatConverter *conv = NULL;
	IWICStream *stream = NULL;
	IWICBitmapEncoder *enc = NULL;
	IWICBitmapFrameEncode *out_frame = NULL;
	IWICBitmapSource *src = NULL;
	UINT w = 0;
	UINT h = 0;
	UINT ow;
	UINT oh;
	HRESULT hr;
	bool ok = false;

	if (!src_path || !*src_path || !dst_path || !*dst_path)
		return false;
	hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL,
			      CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
			      (void **)&wic);
	if (FAILED(hr) || !wic)
		return false;

	hr = IWICImagingFactory_CreateDecoderFromFilename(
		wic, src_path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
		&dec);
	if (FAILED(hr) || !dec)
		goto out_wic;

	hr = IWICBitmapDecoder_GetFrame(dec, 0, &frame);
	if (FAILED(hr) || !frame)
		goto out_dec;

	hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
	if (FAILED(hr) || w == 0 || h == 0 || w > 16384 || h > 16384)
		goto out_frame;

	src = (IWICBitmapSource *)frame;
	ow = w;
	oh = h;
	if (max_dim > 0 && (w > max_dim || h > max_dim)) {
		if (w >= h) {
			ow = max_dim;
			oh = (UINT)((uint64_t)h * max_dim / w);
		} else {
			oh = max_dim;
			ow = (UINT)((uint64_t)w * max_dim / h);
		}
		if (ow == 0)
			ow = 1;
		if (oh == 0)
			oh = 1;
		hr = IWICImagingFactory_CreateBitmapScaler(wic, &scaler);
		if (FAILED(hr) || !scaler)
			goto out_frame;
		hr = IWICBitmapScaler_Initialize(
			scaler, src, ow, oh,
			WICBitmapInterpolationModeFant);
		if (FAILED(hr))
			goto out_scaler;
		src = (IWICBitmapSource *)scaler;
	}

	hr = IWICImagingFactory_CreateFormatConverter(wic, &conv);
	if (FAILED(hr) || !conv)
		goto out_scaler;
	hr = IWICFormatConverter_Initialize(
		conv, src, &GUID_WICPixelFormat24bppBGR,
		WICBitmapDitherTypeNone, NULL, 0.0,
		WICBitmapPaletteTypeCustom);
	if (FAILED(hr))
		goto out_conv;

	hr = IWICImagingFactory_CreateStream(wic, &stream);
	if (FAILED(hr) || !stream)
		goto out_conv;
	hr = IWICStream_InitializeFromFilename(stream, dst_path, GENERIC_WRITE);
	if (FAILED(hr))
		goto out_stream;

	hr = IWICImagingFactory_CreateEncoder(wic, &GUID_ContainerFormatJpeg,
					      NULL, &enc);
	if (FAILED(hr) || !enc)
		goto out_stream;
	hr = IWICBitmapEncoder_Initialize(enc, (IStream *)stream,
					  WICBitmapEncoderNoCache);
	if (FAILED(hr))
		goto out_enc;

	hr = IWICBitmapEncoder_CreateNewFrame(enc, &out_frame, NULL);
	if (FAILED(hr) || !out_frame)
		goto out_enc;
	hr = IWICBitmapFrameEncode_Initialize(out_frame, NULL);
	if (FAILED(hr))
		goto out_of;
	hr = IWICBitmapFrameEncode_SetSize(out_frame, ow, oh);
	if (FAILED(hr))
		goto out_of;
	{
		WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;

		IWICBitmapFrameEncode_SetPixelFormat(out_frame, &pf);
	}
	hr = IWICBitmapFrameEncode_WriteSource(out_frame,
					       (IWICBitmapSource *)conv, NULL);
	if (FAILED(hr))
		goto out_of;
	hr = IWICBitmapFrameEncode_Commit(out_frame);
	if (FAILED(hr))
		goto out_of;
	hr = IWICBitmapEncoder_Commit(enc);
	if (SUCCEEDED(hr))
		ok = true;

out_of:
	if (out_frame)
		IWICBitmapFrameEncode_Release(out_frame);
out_enc:
	if (enc)
		IWICBitmapEncoder_Release(enc);
out_stream:
	if (stream)
		IWICStream_Release(stream);
out_conv:
	if (conv)
		IWICFormatConverter_Release(conv);
out_scaler:
	if (scaler)
		IWICBitmapScaler_Release(scaler);
out_frame:
	IWICBitmapFrameDecode_Release(frame);
out_dec:
	IWICBitmapDecoder_Release(dec);
out_wic:
	IWICImagingFactory_Release(wic);
	if (!ok)
		DeleteFileW(dst_path);
	return ok;
}

static void ensure_cache_locked(void)
{
	if (!g_cov_cache_loaded) {
		table_load_locked(&g_cov_cache);
		g_cov_cache_loaded = true;
	}
}

bool win_covers_get_path(const wchar_t *track_fname, wchar_t *out_path,
			 size_t cap, bool *out_is_custom)
{
	wchar_t cdir[WIN_PATH_CAP];
	wchar_t cand[WIN_PATH_CAP];
	int idx;
	bool found = false;

	if (out_is_custom)
		*out_is_custom = false;
	if (!track_fname || !*track_fname || !out_path || cap == 0)
		return false;
	out_path[0] = L'\0';
	if (!win_covers_dir(cdir, WIN_PATH_CAP))
		return false;

	lock_cov();
	ensure_cache_locked();
	idx = table_find(&g_cov_cache, track_fname);
	if (idx >= 0) {
		if (win_is_safe_basename(g_cov_cache.items[idx].custom_file)) {
			_snwprintf(cand, WIN_PATH_CAP, L"%ls\\%ls", cdir,
				   g_cov_cache.items[idx].custom_file);
			cand[WIN_PATH_CAP - 1] = L'\0';
			if (win_is_regular_file(cand)) {
				_snwprintf(out_path, cap, L"%ls", cand);
				out_path[cap - 1] = L'\0';
				if (out_is_custom)
					*out_is_custom = true;
				found = true;
			}
		}
		if (!found &&
		    win_is_safe_basename(g_cov_cache.items[idx].auto_file)) {
			_snwprintf(cand, WIN_PATH_CAP, L"%ls\\%ls", cdir,
				   g_cov_cache.items[idx].auto_file);
			cand[WIN_PATH_CAP - 1] = L'\0';
			if (win_is_regular_file(cand)) {
				_snwprintf(out_path, cap, L"%ls", cand);
				out_path[cap - 1] = L'\0';
				found = true;
			}
		}
	}
	unlock_cov();
	return found;
}

static bool store_cover(const wchar_t *track_fname, const wchar_t *src_image,
			bool is_custom)
{
	wchar_t cdir[WIN_PATH_CAP];
	wchar_t fname[256];
	wchar_t dst[WIN_PATH_CAP];
	wchar_t old_file[256] = { 0 };
	wchar_t old_auto[256] = { 0 };
	struct cover_rec *r;
	uint64_t h;

	if (!track_fname || !*track_fname || !src_image || !*src_image)
		return false;
	if (!win_covers_dir(cdir, WIN_PATH_CAP))
		return false;

	static volatile LONG cov_seq;
	h = fnv1a_wide_ci(track_fname);
	_snwprintf(fname, 256, L"%ls_%016llx_%08lx_%ld.jpg",
		   is_custom ? L"custom" : L"auto",
		   (unsigned long long)h,
		   (unsigned long)GetTickCount(),
		   (long)InterlockedIncrement(&cov_seq));
	fname[255] = L'\0';
	_snwprintf(dst, WIN_PATH_CAP, L"%ls\\%ls", cdir, fname);
	dst[WIN_PATH_CAP - 1] = L'\0';

	if (!win_covers_save_image(src_image, dst, COVER_SAVE_DIM))
		return false;

	lock_cov();
	ensure_cache_locked();
	r = table_upsert(&g_cov_cache, track_fname);
	if (r) {
		if (is_custom) {
			/* 更换自定义封面时同步淘汰旧自定义封面与被遮盖的旧自动封面 */
			_snwprintf(old_file, 256, L"%ls", r->custom_file);
			_snwprintf(old_auto, 256, L"%ls", r->auto_file);
			_snwprintf(r->custom_file, 256, L"%ls", fname);
			r->auto_file[0] = L'\0';
		} else {
			_snwprintf(old_file, 256, L"%ls", r->auto_file);
			_snwprintf(r->auto_file, 256, L"%ls", fname);
		}
		table_save_locked(&g_cov_cache);
		if (old_file[0] && _wcsicmp(old_file, fname) != 0)
			delete_cover_file_if_unused(&g_cov_cache, old_file, -1);
		if (old_auto[0] && _wcsicmp(old_auto, fname) != 0 &&
		    _wcsicmp(old_auto, old_file) != 0)
			delete_cover_file_if_unused(&g_cov_cache, old_auto, -1);
	}
	unlock_cov();
	return r != NULL;
}

bool win_covers_set_custom(const wchar_t *track_fname,
			   const wchar_t *src_image)
{
	return store_cover(track_fname, src_image, true);
}

bool win_covers_set_auto(const wchar_t *track_fname, const wchar_t *src_image)
{
	return store_cover(track_fname, src_image, false);
}

bool win_covers_clear_custom(const wchar_t *track_fname)
{
	wchar_t old_custom[256] = { 0 };
	int idx;
	bool changed = false;

	if (!track_fname || !*track_fname)
		return false;
	lock_cov();
	ensure_cache_locked();
	idx = table_find(&g_cov_cache, track_fname);
	if (idx >= 0 && g_cov_cache.items[idx].custom_file[0]) {
		_snwprintf(old_custom, 256, L"%ls",
			   g_cov_cache.items[idx].custom_file);
		g_cov_cache.items[idx].custom_file[0] = L'\0';
		if (!g_cov_cache.items[idx].auto_file[0])
			table_remove_idx(&g_cov_cache, idx);
		table_save_locked(&g_cov_cache);
		delete_cover_file_if_unused(&g_cov_cache, old_custom, -1);
		changed = true;
	}
	unlock_cov();
	return changed;
}

void win_covers_on_rename(const wchar_t *old_fname, const wchar_t *new_fname)
{
	int idx;

	if (!old_fname || !*old_fname || !new_fname || !*new_fname)
		return;
	if (_wcsicmp(old_fname, new_fname) == 0)
		return;
	lock_cov();
	ensure_cache_locked();
	idx = table_find(&g_cov_cache, old_fname);
	if (idx >= 0) {
		_snwprintf(g_cov_cache.items[idx].track_fname, WIN_PATH_CAP,
			   L"%ls", new_fname);
		g_cov_cache.items[idx].track_fname[WIN_PATH_CAP - 1] = L'\0';
		table_save_locked(&g_cov_cache);
	}
	unlock_cov();
}

void win_covers_on_delete(const wchar_t *track_fname)
{
	wchar_t old_auto[256] = { 0 };
	wchar_t old_custom[256] = { 0 };
	int idx;

	if (!track_fname || !*track_fname)
		return;
	lock_cov();
	ensure_cache_locked();
	idx = table_find(&g_cov_cache, track_fname);
	if (idx >= 0) {
		_snwprintf(old_auto, 256, L"%ls",
			   g_cov_cache.items[idx].auto_file);
		_snwprintf(old_custom, 256, L"%ls",
			   g_cov_cache.items[idx].custom_file);
		table_remove_idx(&g_cov_cache, idx);
		table_save_locked(&g_cov_cache);
		delete_cover_file_if_unused(&g_cov_cache, old_auto, -1);
		delete_cover_file_if_unused(&g_cov_cache, old_custom, -1);
	}
	unlock_cov();
}

static bool file_is_active_cover_locked(const struct cover_table *t,
					const wchar_t *fname)
{
	int i;

	if (!fname || !*fname)
		return false;
	for (i = 0; i < t->count; ++i) {
		/* 已存在自定义封面时，仅自定义封面为活跃项；无自定义时自动封面为活跃项 */
		const wchar_t *act = t->items[i].custom_file[0]
				     ? t->items[i].custom_file
				     : t->items[i].auto_file;

		if (act[0] && _wcsicmp(act, fname) == 0)
			return true;
	}
	return false;
}

static uint64_t scan_orphan_covers(bool remove_files)
{
	wchar_t cdir[WIN_PATH_CAP];
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;
	uint64_t bytes = 0;
	bool tsv_dirty = false;
	int i;

	if (!win_covers_dir(cdir, WIN_PATH_CAP))
		return 0;
	_snwprintf(pat, WIN_PATH_CAP, L"%ls\\*", cdir);
	pat[WIN_PATH_CAP - 1] = L'\0';

	lock_cov();
	ensure_cache_locked();
	if (remove_files) {
		for (i = 0; i < g_cov_cache.count; ++i) {
			if (g_cov_cache.items[i].custom_file[0] &&
			    g_cov_cache.items[i].auto_file[0]) {
				g_cov_cache.items[i].auto_file[0] = L'\0';
				tsv_dirty = true;
			}
		}
		if (tsv_dirty)
			table_save_locked(&g_cov_cache);
	}

	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			uint64_t fsz;
			wchar_t full[WIN_PATH_CAP];

			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				continue;
			if (file_is_active_cover_locked(&g_cov_cache,
							fd.cFileName))
				continue;
			fsz = ((uint64_t)fd.nFileSizeHigh << 32) |
			      (uint64_t)fd.nFileSizeLow;
			if (!remove_files) {
				bytes += fsz;
				continue;
			}
			_snwprintf(full, WIN_PATH_CAP, L"%ls\\%ls", cdir,
				   fd.cFileName);
			full[WIN_PATH_CAP - 1] = L'\0';
			if (DeleteFileW(full))
				bytes += fsz;
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	unlock_cov();
	return bytes;
}

uint64_t win_covers_orphan_bytes(void)
{
	return scan_orphan_covers(false);
}

uint64_t win_covers_gc_orphans(void)
{
	return scan_orphan_covers(true);
}

bool win_covers_extract_embedded(const wchar_t *audio_path,
				 const wchar_t *track_fname)
{
	wchar_t existing[WIN_PATH_CAP];
	wchar_t wdir[WIN_PATH_CAP];
	wchar_t tmp_jpg[WIN_PATH_CAP];
	const wchar_t *argv[16];
	char *out = NULL;
	bool ok = false;

	if (!audio_path || !*audio_path || !track_fname || !*track_fname)
		return false;
	if (win_covers_get_path(track_fname, existing, WIN_PATH_CAP, NULL))
		return false;
	if (!win_tmp_work_dir(wdir, WIN_PATH_CAP))
		return false;

	_snwprintf(tmp_jpg, WIN_PATH_CAP, L"%ls\\emb_%08lx_%08lx.jpg", wdir,
		   (unsigned long)GetCurrentProcessId(),
		   (unsigned long)GetTickCount());
	tmp_jpg[WIN_PATH_CAP - 1] = L'\0';
	DeleteFileW(tmp_jpg);

	argv[0] = L"ffmpeg";
	argv[1] = L"-hide_banner";
	argv[2] = L"-loglevel";
	argv[3] = L"error";
	argv[4] = L"-y";
	argv[5] = L"-i";
	argv[6] = audio_path;
	argv[7] = L"-an";
	argv[8] = L"-map";
	argv[9] = L"0:v:0";
	argv[10] = L"-frames:v";
	argv[11] = L"1";
	argv[12] = tmp_jpg;
	argv[13] = NULL;

	if (win_run_command(argv, &out) && win_is_regular_file(tmp_jpg))
		ok = win_covers_set_auto(track_fname, tmp_jpg);
	DeleteFileW(tmp_jpg);
	free(out);
	return ok;
}

bool win_decode_square_cover(const wchar_t *path, uint32_t max_dim,
			     struct win_image_buf *out)
{
	IWICImagingFactory *wic = NULL;
	IWICBitmapDecoder *dec = NULL;
	IWICBitmapFrameDecode *frame = NULL;
	IWICBitmapClipper *clip = NULL;
	IWICBitmapScaler *scaler = NULL;
	IWICFormatConverter *conv = NULL;
	IWICBitmapSource *src = NULL;
	UINT w = 0;
	UINT h = 0;
	UINT side;
	uint8_t *buf = NULL;
	size_t bytes;
	HRESULT hr;
	bool ok = false;

	if (!path || !*path || !out)
		return false;
	memset(out, 0, sizeof(*out));

	hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL,
			      CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
			      (void **)&wic);
	if (FAILED(hr) || !wic)
		return false;

	hr = IWICImagingFactory_CreateDecoderFromFilename(
		wic, path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
		&dec);
	if (FAILED(hr) || !dec)
		goto out_wic;

	hr = IWICBitmapDecoder_GetFrame(dec, 0, &frame);
	if (FAILED(hr) || !frame)
		goto out_dec;

	hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
	if (FAILED(hr) || w == 0 || h == 0 || w > 16384 || h > 16384)
		goto out_frame;

	src = (IWICBitmapSource *)frame;
	side = w < h ? w : h;
	if (w != h) {
		WICRect rc = {
			(INT)((w - side) / 2), (INT)((h - side) / 2),
			(INT)side, (INT)side,
		};

		hr = IWICImagingFactory_CreateBitmapClipper(wic, &clip);
		if (FAILED(hr) || !clip)
			goto out_frame;
		hr = IWICBitmapClipper_Initialize(clip, src, &rc);
		if (FAILED(hr))
			goto out_clip;
		src = (IWICBitmapSource *)clip;
	}

	if (max_dim > 0 && side > max_dim) {
		hr = IWICImagingFactory_CreateBitmapScaler(wic, &scaler);
		if (FAILED(hr) || !scaler)
			goto out_clip;
		hr = IWICBitmapScaler_Initialize(
			scaler, src, max_dim, max_dim,
			WICBitmapInterpolationModeFant);
		if (FAILED(hr))
			goto out_scaler;
		src = (IWICBitmapSource *)scaler;
		side = max_dim;
	}

	hr = IWICImagingFactory_CreateFormatConverter(wic, &conv);
	if (FAILED(hr) || !conv)
		goto out_scaler;
	hr = IWICFormatConverter_Initialize(
		conv, src, &GUID_WICPixelFormat32bppPBGRA,
		WICBitmapDitherTypeNone, NULL, 0.0,
		WICBitmapPaletteTypeCustom);
	if (FAILED(hr))
		goto out_conv;

	if (side == 0 || side > 8192 ||
	    (uint64_t)side * (uint64_t)side * 4ULL > 256ULL * 1024ULL * 1024ULL)
		goto out_conv;
	bytes = (size_t)side * (size_t)side * 4;
	buf = malloc(bytes);
	if (!buf)
		goto out_conv;

	hr = IWICFormatConverter_CopyPixels(conv, NULL, side * 4, (UINT)bytes,
					    buf);
	if (FAILED(hr)) {
		free(buf);
		goto out_conv;
	}

	out->pixels = buf;
	out->width = side;
	out->height = side;
	out->stride = side * 4;
	ok = true;

out_conv:
	if (conv)
		IWICFormatConverter_Release(conv);
out_scaler:
	if (scaler)
		IWICBitmapScaler_Release(scaler);
out_clip:
	if (clip)
		IWICBitmapClipper_Release(clip);
out_frame:
	IWICBitmapFrameDecode_Release(frame);
out_dec:
	IWICBitmapDecoder_Release(dec);
out_wic:
	IWICImagingFactory_Release(wic);
	return ok;
}

static void box_blur_h(const uint8_t *src, uint8_t *dst, uint32_t w,
		       uint32_t h, int r)
{
	uint32_t y;
	int div = r * 2 + 1;

	for (y = 0; y < h; ++y) {
		const uint8_t *sr = src + (size_t)y * w * 4;
		uint8_t *dr = dst + (size_t)y * w * 4;
		int sum[4] = { 0, 0, 0, 0 };
		int k;
		uint32_t x;

		for (k = -r; k <= r; ++k) {
			int ix = k < 0 ? 0 : (k >= (int)w ? (int)w - 1 : k);
			const uint8_t *p = sr + ix * 4;

			sum[0] += p[0];
			sum[1] += p[1];
			sum[2] += p[2];
			sum[3] += p[3];
		}
		for (x = 0; x < w; ++x) {
			int lo = (int)x - r;
			int hi = (int)x + r + 1;
			uint8_t *dp = dr + x * 4;

			dp[0] = (uint8_t)(sum[0] / div);
			dp[1] = (uint8_t)(sum[1] / div);
			dp[2] = (uint8_t)(sum[2] / div);
			dp[3] = (uint8_t)(sum[3] / div);
			if (lo < 0)
				lo = 0;
			if (hi >= (int)w)
				hi = (int)w - 1;
			sum[0] += sr[hi * 4 + 0] - sr[lo * 4 + 0];
			sum[1] += sr[hi * 4 + 1] - sr[lo * 4 + 1];
			sum[2] += sr[hi * 4 + 2] - sr[lo * 4 + 2];
			sum[3] += sr[hi * 4 + 3] - sr[lo * 4 + 3];
		}
	}
}

static void box_blur_v(const uint8_t *src, uint8_t *dst, uint32_t w,
		       uint32_t h, int r)
{
	uint32_t x;
	int div = r * 2 + 1;
	size_t stride = (size_t)w * 4;

	for (x = 0; x < w; ++x) {
		int sum[4] = { 0, 0, 0, 0 };
		int k;
		uint32_t y;

		for (k = -r; k <= r; ++k) {
			int iy = k < 0 ? 0 : (k >= (int)h ? (int)h - 1 : k);
			const uint8_t *p = src + (size_t)iy * stride + x * 4;

			sum[0] += p[0];
			sum[1] += p[1];
			sum[2] += p[2];
			sum[3] += p[3];
		}
		for (y = 0; y < h; ++y) {
			int lo = (int)y - r;
			int hi = (int)y + r + 1;
			uint8_t *dp = dst + (size_t)y * stride + x * 4;

			dp[0] = (uint8_t)(sum[0] / div);
			dp[1] = (uint8_t)(sum[1] / div);
			dp[2] = (uint8_t)(sum[2] / div);
			dp[3] = (uint8_t)(sum[3] / div);
			if (lo < 0)
				lo = 0;
			if (hi >= (int)h)
				hi = (int)h - 1;
			sum[0] += src[(size_t)hi * stride + x * 4 + 0] -
				  src[(size_t)lo * stride + x * 4 + 0];
			sum[1] += src[(size_t)hi * stride + x * 4 + 1] -
				  src[(size_t)lo * stride + x * 4 + 1];
			sum[2] += src[(size_t)hi * stride + x * 4 + 2] -
				  src[(size_t)lo * stride + x * 4 + 2];
			sum[3] += src[(size_t)hi * stride + x * 4 + 3] -
				  src[(size_t)lo * stride + x * 4 + 3];
		}
	}
}

bool win_make_blurred_bg(const struct win_image_buf *src,
			 struct win_image_buf *out)
{
	uint32_t gw;
	uint32_t gh;
	size_t bytes;
	uint8_t *buf_a;
	uint8_t *buf_b;
	uint32_t x;
	uint32_t y;
	int rad;
	int pass;

	if (!src || !src->pixels || src->width == 0 || src->height == 0 || !out)
		return false;
	memset(out, 0, sizeof(*out));
	/* 保留原图长宽比，仅在超过 BLUR_GRID_DIM 时等比缩放，避免压扁或过度糊化 */
	gw = src->width;
	gh = src->height;
	if (gw > BLUR_GRID_DIM || gh > BLUR_GRID_DIM) {
		if (gw >= gh) {
			gh = (uint32_t)((uint64_t)gh * BLUR_GRID_DIM / gw);
			gw = BLUR_GRID_DIM;
		} else {
			gw = (uint32_t)((uint64_t)gw * BLUR_GRID_DIM / gh);
			gh = BLUR_GRID_DIM;
		}
		if (gw < 16)
			gw = 16;
		if (gh < 16)
			gh = 16;
	}
	bytes = (size_t)gw * (size_t)gh * 4;
	buf_a = malloc(bytes);
	buf_b = malloc(bytes);
	if (!buf_a || !buf_b) {
		free(buf_a);
		free(buf_b);
		return false;
	}

	for (y = 0; y < gh; ++y) {
		uint32_t sy = (uint32_t)((uint64_t)y * src->height / gh);
		const uint8_t *srow = src->pixels + (size_t)sy * src->stride;
		uint8_t *drow = buf_a + (size_t)y * gw * 4;

		for (x = 0; x < gw; ++x) {
			uint32_t sx = (uint32_t)((uint64_t)x * src->width / gw);
			const uint8_t *sp = srow + sx * 4;
			uint8_t *dp = drow + x * 4;

			dp[0] = sp[0];
			dp[1] = sp[1];
			dp[2] = sp[2];
			dp[3] = 255;
		}
	}

	/* 按实际尺寸比例选取精致柔焦半径：保留封面完整轮廓与质感而非糊成纯色 */
	rad = (int)((gw > gh ? gw : gh) * BLUR_RADIUS / BLUR_GRID_DIM);
	if (rad < 2)
		rad = 2;
	if (rad > BLUR_RADIUS)
		rad = BLUR_RADIUS;
	for (pass = 0; pass < 3; ++pass) {
		box_blur_h(buf_a, buf_b, gw, gh, rad);
		box_blur_v(buf_b, buf_a, gw, gh, rad);
	}
	free(buf_b);

	out->pixels = buf_a;
	out->width = gw;
	out->height = gh;
	out->stride = gw * 4;
	return true;
}

static DWORD WINAPI cover_worker(LPVOID arg)
{
	struct cover_async_req *req = arg;
	struct win_cover_load_res *res = calloc(1, sizeof(*res));
	wchar_t cpath[WIN_PATH_CAP] = { 0 };
	HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

	if (!res)
		goto out;
	if (!win_covers_get_path(req->track_fname, cpath, WIN_PATH_CAP, NULL)) {
		if (req->audio_path[0])
			win_covers_extract_embedded(req->audio_path,
						    req->track_fname);
		win_covers_get_path(req->track_fname, cpath, WIN_PATH_CAP,
				    NULL);
	}
	if (cpath[0]) {
		struct win_image_buf bg_src = { 0 };

		_snwprintf(res->cover_path, WIN_PATH_CAP, L"%ls", cpath);
		res->cover_path[WIN_PATH_CAP - 1] = L'\0';
		if (win_decode_square_cover(cpath, COVER_DISPLAY_DIM,
					    &res->cover_img)) {
			/* 背景优先使用完整比例原图做高质量柔焦模糊，保留构图完整性 */
			if (win_decode_wallpaper(cpath, BLUR_GRID_DIM,
						 &bg_src)) {
				win_make_blurred_bg(&bg_src, &res->blur_img);
				win_image_free(&bg_src);
			} else {
				win_make_blurred_bg(&res->cover_img,
						    &res->blur_img);
			}
			res->has_palette = win_palette_from_image(
				cpath, res->palette_rgb);
		}
	}
	if (!PostMessageW(req->hwnd, WM_APP_COVER_READY, (WPARAM)req->req_id,
			  (LPARAM)res)) {
		win_image_free(&res->cover_img);
		win_image_free(&res->blur_img);
		free(res);
	}
out:
	if (SUCCEEDED(hr))
		CoUninitialize();
	free(req);
	return 0;
}

void win_cover_request_async(HWND hwnd, uintptr_t req_id,
			     const wchar_t *audio_path,
			     const wchar_t *track_fname)
{
	struct cover_async_req *req;
	HANDLE th;

	if (!hwnd || !track_fname || !*track_fname)
		return;
	req = calloc(1, sizeof(*req));
	if (!req)
		return;
	req->hwnd = hwnd;
	req->req_id = req_id;
	if (audio_path) {
		_snwprintf(req->audio_path, WIN_PATH_CAP, L"%ls", audio_path);
		req->audio_path[WIN_PATH_CAP - 1] = L'\0';
	}
	_snwprintf(req->track_fname, WIN_PATH_CAP, L"%ls", track_fname);
	req->track_fname[WIN_PATH_CAP - 1] = L'\0';

	th = CreateThread(NULL, 0, cover_worker, req, 0, NULL);
	if (th)
		CloseHandle(th);
	else
		free(req);
}
