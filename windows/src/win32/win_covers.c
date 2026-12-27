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
#define COVER_SAVE_DIM		1024
#define COVER_DISPLAY_DIM	384
#define BLUR_GRID_DIM		192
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
	n = win_swprintf(out, cap, L"%ls\\covers", base);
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
	n = win_swprintf(out, cap, L"%ls\\covers.tsv", base);
	return n > 0 && (size_t)n < cap;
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
	win_swprintf(r->track_fname, WIN_PATH_CAP, L"%ls", fname);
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
	win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", cdir, cfile);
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
					win_swprintf(r->auto_file, 256,
						     L"%ls", wauto);
				if (win_is_safe_basename(wcustom))
					win_swprintf(r->custom_file, 256,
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
	win_swprintf(tmp, WIN_PATH_CAP, L"%ls.tmp", path);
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
	win_atomic_fclose_replace(fp, tmp, path);
}

/* 按归一化区域裁切（可选）并缩放到受控尺寸后编码为高质量 JPEG 保存到目标路径 */
bool win_covers_save_cropped_image(const wchar_t *src_path,
				   const wchar_t *dst_path,
				   float cx, float cy, float cw, float ch,
				   uint32_t max_dim)
{
	IWICImagingFactory *wic = NULL;
	IWICBitmapDecoder *dec = NULL;
	IWICBitmapFrameDecode *frame = NULL;
	IWICBitmapClipper *clipper = NULL;
	IWICBitmapScaler *scaler = NULL;
	IWICFormatConverter *conv = NULL;
	IWICStream *stream = NULL;
	IWICBitmapEncoder *enc = NULL;
	IWICBitmapFrameEncode *out_frame = NULL;
	IWICBitmapSource *src = NULL;
	UINT w = 0;
	UINT h = 0;
	UINT sw;
	UINT sh;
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
	sw = w;
	sh = h;
	if (cw > 0.0f && ch > 0.0f &&
	    (cx > 0.001f || cy > 0.001f || cw < 0.999f || ch < 0.999f)) {
		WICRect clip;
		INT rx, ry, rw, rh;

		if (cx < 0.0f)
			cx = 0.0f;
		if (cy < 0.0f)
			cy = 0.0f;
		if (cx > 0.99f)
			cx = 0.99f;
		if (cy > 0.99f)
			cy = 0.99f;
		if (cw > 1.0f - cx)
			cw = 1.0f - cx;
		if (ch > 1.0f - cy)
			ch = 1.0f - cy;
		rx = (INT)(cx * (float)w + 0.5f);
		ry = (INT)(cy * (float)h + 0.5f);
		rw = (INT)(cw * (float)w + 0.5f);
		rh = (INT)(ch * (float)h + 0.5f);
		if (rx < 0)
			rx = 0;
		if (ry < 0)
			ry = 0;
		if (rw < 1)
			rw = 1;
		if (rh < 1)
			rh = 1;
		if ((UINT)(rx + rw) > w)
			rw = (INT)w - rx;
		if ((UINT)(ry + rh) > h)
			rh = (INT)h - ry;
		if (rw < 1 || rh < 1)
			goto out_frame;
		clip.X = rx;
		clip.Y = ry;
		clip.Width = rw;
		clip.Height = rh;
		hr = IWICImagingFactory_CreateBitmapClipper(wic, &clipper);
		if (FAILED(hr) || !clipper)
			goto out_frame;
		hr = IWICBitmapClipper_Initialize(clipper, src, &clip);
		if (FAILED(hr))
			goto out_clipper;
		src = (IWICBitmapSource *)clipper;
		sw = (UINT)rw;
		sh = (UINT)rh;
	}

	ow = sw;
	oh = sh;
	if (max_dim > 0 && (sw > max_dim || sh > max_dim)) {
		if (sw >= sh) {
			ow = max_dim;
			oh = (UINT)((uint64_t)sh * max_dim / sw);
		} else {
			oh = max_dim;
			ow = (UINT)((uint64_t)sw * max_dim / sh);
		}
		if (ow == 0)
			ow = 1;
		if (oh == 0)
			oh = 1;
		hr = IWICImagingFactory_CreateBitmapScaler(wic, &scaler);
		if (FAILED(hr) || !scaler)
			goto out_clipper;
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
out_clipper:
	if (clipper)
		IWICBitmapClipper_Release(clipper);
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

bool win_covers_save_image(const wchar_t *src_path, const wchar_t *dst_path,
			   uint32_t max_dim)
{
	return win_covers_save_cropped_image(src_path, dst_path,
					     0.0f, 0.0f, 1.0f, 1.0f, max_dim);
}

static uint32_t sha_rotr(uint32_t x, unsigned int n)
{
	return (x >> n) | (x << (32U - n));
}

struct sha256_ctx {
	uint32_t	st[8];
	uint64_t	bits;
	uint8_t		buf[64];
	size_t		len;
};

static const uint32_t sha256_k[64] = {
	0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
	0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
	0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
	0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
	0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
	0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
	0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
	0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
	0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
	0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
	0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
	0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
	0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
	0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
	0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
	0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

static void sha256_init(struct sha256_ctx *c)
{
	c->st[0] = 0x6a09e667U;
	c->st[1] = 0xbb67ae85U;
	c->st[2] = 0x3c6ef372U;
	c->st[3] = 0xa54ff53aU;
	c->st[4] = 0x510e527fU;
	c->st[5] = 0x9b05688cU;
	c->st[6] = 0x1f83d9abU;
	c->st[7] = 0x5be0cd19U;
	c->bits = 0;
	c->len = 0;
}

static void sha256_block(struct sha256_ctx *c, const uint8_t b[64])
{
	uint32_t w[64];
	uint32_t a, bb, cc, d, e, f, g, h;
	int i;

	for (i = 0; i < 16; ++i) {
		w[i] = ((uint32_t)b[i * 4] << 24) |
		       ((uint32_t)b[i * 4 + 1] << 16) |
		       ((uint32_t)b[i * 4 + 2] << 8) |
		       (uint32_t)b[i * 4 + 3];
	}
	for (i = 16; i < 64; ++i) {
		uint32_t s0 = sha_rotr(w[i - 15], 7) ^
			      sha_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = sha_rotr(w[i - 2], 17) ^
			      sha_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = c->st[0];
	bb = c->st[1];
	cc = c->st[2];
	d = c->st[3];
	e = c->st[4];
	f = c->st[5];
	g = c->st[6];
	h = c->st[7];
	for (i = 0; i < 64; ++i) {
		uint32_t s1 = sha_rotr(e, 6) ^ sha_rotr(e, 11) ^ sha_rotr(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t t1 = h + s1 + ch + sha256_k[i] + w[i];
		uint32_t s0 = sha_rotr(a, 2) ^ sha_rotr(a, 13) ^ sha_rotr(a, 22);
		uint32_t maj = (a & bb) ^ (a & cc) ^ (bb & cc);
		uint32_t t2 = s0 + maj;

		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = cc;
		cc = bb;
		bb = a;
		a = t1 + t2;
	}
	c->st[0] += a;
	c->st[1] += bb;
	c->st[2] += cc;
	c->st[3] += d;
	c->st[4] += e;
	c->st[5] += f;
	c->st[6] += g;
	c->st[7] += h;
}

static void sha256_update(struct sha256_ctx *c, const uint8_t *p, size_t n)
{
	while (n > 0) {
		size_t take = 64 - c->len;

		if (take > n)
			take = n;
		memcpy(c->buf + c->len, p, take);
		c->len += take;
		c->bits += (uint64_t)take * 8ULL;
		p += take;
		n -= take;
		if (c->len == 64) {
			sha256_block(c, c->buf);
			c->len = 0;
		}
	}
}

static void sha256_final(struct sha256_ctx *c, uint8_t out[32])
{
	uint64_t bits = c->bits;
	int i;

	c->buf[c->len++] = 0x80;
	if (c->len > 56) {
		while (c->len < 64)
			c->buf[c->len++] = 0;
		sha256_block(c, c->buf);
		c->len = 0;
	}
	while (c->len < 56)
		c->buf[c->len++] = 0;
	for (i = 0; i < 8; ++i)
		c->buf[56 + i] = (uint8_t)(bits >> (56 - i * 8));
	sha256_block(c, c->buf);
	for (i = 0; i < 8; ++i) {
		out[i * 4] = (uint8_t)(c->st[i] >> 24);
		out[i * 4 + 1] = (uint8_t)(c->st[i] >> 16);
		out[i * 4 + 2] = (uint8_t)(c->st[i] >> 8);
		out[i * 4 + 3] = (uint8_t)c->st[i];
	}
}

bool win_covers_sha256_file_full_hex(const wchar_t *path, wchar_t out_hex[65])
{
	static const wchar_t hex[] = L"0123456789ABCDEF";
	FILE *fp;
	uint8_t buf[8192];
	uint8_t dig[32];
	struct sha256_ctx ctx;
	size_t n;
	uint64_t total = 0;
	int i;

	if (!path || !*path || !out_hex)
		return false;
	out_hex[0] = L'\0';
	fp = _wfopen(path, L"rb");
	if (!fp)
		return false;
	sha256_init(&ctx);
	while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
		total += (uint64_t)n;
		if (total > 256ULL * 1024ULL * 1024ULL) {
			fclose(fp);
			return false;
		}
		sha256_update(&ctx, buf, n);
	}
	if (ferror(fp)) {
		fclose(fp);
		return false;
	}
	fclose(fp);
	if (total == 0)
		return false;
	sha256_final(&ctx, dig);
	for (i = 0; i < 32; ++i) {
		out_hex[i * 2] = hex[dig[i] >> 4];
		out_hex[i * 2 + 1] = hex[dig[i] & 0x0FU];
	}
	out_hex[64] = L'\0';
	return true;
}

bool win_covers_sha256_file_hex(const wchar_t *path, wchar_t out_hex[33])
{
	wchar_t full[65];
	int i;

	if (!out_hex)
		return false;
	out_hex[0] = L'\0';
	if (!win_covers_sha256_file_full_hex(path, full))
		return false;
	for (i = 0; i < 32; ++i)
		out_hex[i] = (full[i] >= L'A' && full[i] <= L'F')
			     ? (wchar_t)(full[i] + (L'a' - L'A'))
			     : full[i];
	out_hex[32] = L'\0';
	return true;
}

static void dedup_and_prune_locked(bool prune_missing_audio)
{
	wchar_t cdir[WIN_PATH_CAP];
	wchar_t adir[WIN_PATH_CAP];
	bool has_adir;
	bool dirty = false;
	int i;

	if (!win_covers_dir(cdir, WIN_PATH_CAP))
		return;
	has_adir = prune_missing_audio && win_audio_dir(adir, WIN_PATH_CAP);

	for (i = g_cov_cache.count - 1; i >= 0; --i) {
		struct cover_rec *r = &g_cov_cache.items[i];
		wchar_t *slot;
		wchar_t old_name[256];
		wchar_t old_full[WIN_PATH_CAP];
		wchar_t hex[33];
		wchar_t canon[256];
		wchar_t canon_full[WIN_PATH_CAP];

		if (has_adir) {
			wchar_t afull[WIN_PATH_CAP];

			win_swprintf(afull, WIN_PATH_CAP, L"%ls\\%ls",
				   adir, r->track_fname);
			afull[WIN_PATH_CAP - 1] = L'\0';
			if (!win_is_regular_file(afull)) {
				wchar_t oa[256];
				wchar_t oc[256];

				win_swprintf(oa, 256, L"%ls", r->auto_file);
				win_swprintf(oc, 256, L"%ls", r->custom_file);
				table_remove_idx(&g_cov_cache, i);
				delete_cover_file_if_unused(&g_cov_cache,
							    oa, -1);
				delete_cover_file_if_unused(&g_cov_cache,
							    oc, -1);
				dirty = true;
				continue;
			}
		}

		if (r->custom_file[0] && r->auto_file[0]) {
			wchar_t oa[256];

			win_swprintf(oa, 256, L"%ls", r->auto_file);
			r->auto_file[0] = L'\0';
			delete_cover_file_if_unused(&g_cov_cache, oa, -1);
			dirty = true;
		}

		slot = r->custom_file[0] ? r->custom_file : r->auto_file;
		if (!slot[0] || !win_is_safe_basename(slot))
			continue;
		if (_wcsnicmp(slot, L"img_", 4) == 0 && wcslen(slot) == 40)
			continue;

		win_swprintf(old_full, WIN_PATH_CAP, L"%ls\\%ls", cdir, slot);
		old_full[WIN_PATH_CAP - 1] = L'\0';
		if (!win_covers_sha256_file_hex(old_full, hex))
			continue;
		win_swprintf(canon, 256, L"img_%ls.jpg", hex);
		canon[255] = L'\0';
		win_swprintf(canon_full, WIN_PATH_CAP, L"%ls\\%ls", cdir, canon);
		canon_full[WIN_PATH_CAP - 1] = L'\0';

		if (!win_is_regular_file(canon_full)) {
			if (!MoveFileExW(old_full, canon_full,
					 MOVEFILE_REPLACE_EXISTING)) {
				if (!CopyFileW(old_full, canon_full, FALSE))
					continue;
			}
		}
		win_swprintf(old_name, 256, L"%ls", slot);
		old_name[255] = L'\0';
		win_swprintf(slot, 256, L"%ls", canon);
		dirty = true;
		if (_wcsicmp(old_name, canon) != 0) {
			int j;

			for (j = 0; j < g_cov_cache.count; ++j) {
				if (_wcsicmp(g_cov_cache.items[j].custom_file,
					     old_name) == 0)
					win_swprintf(g_cov_cache.items[j]
							   .custom_file,
						   256, L"%ls", canon);
				if (_wcsicmp(g_cov_cache.items[j].auto_file,
					     old_name) == 0)
					win_swprintf(g_cov_cache.items[j]
							   .auto_file,
						   256, L"%ls", canon);
			}
			delete_cover_file_if_unused(&g_cov_cache, old_name, -1);
		}
	}
	if (dirty)
		table_save_locked(&g_cov_cache);
}

static void ensure_cache_locked(void)
{
	if (!g_cov_cache_loaded) {
		table_load_locked(&g_cov_cache);
		g_cov_cache_loaded = true;
		dedup_and_prune_locked(false);
	}
}

void win_covers_reload_cache(void)
{
	lock_cov();
	free(g_cov_cache.items);
	memset(&g_cov_cache, 0, sizeof(g_cov_cache));
	g_cov_cache_loaded = false;
	unlock_cov();
}

int win_covers_merge_tsv(const char *tsv_utf8)
{
	wchar_t cdir[WIN_PATH_CAP];
	const char *p = tsv_utf8;
	int added = 0;
	bool dirty = false;

	if (!p || !*p || !win_covers_dir(cdir, WIN_PATH_CAP))
		return 0;
	if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
	    (unsigned char)p[2] == 0xBF)
		p += 3;
	lock_cov();
	ensure_cache_locked();
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		char line[WIN_PATH_CAP * 4 + 512];

		if (len >= sizeof(line))
			len = sizeof(line) - 1;
		memcpy(line, p, len);
		line[len] = '\0';
		p = nl ? nl + 1 : p + len;
		while (len > 0 && (line[len - 1] == '\r' ||
				   line[len - 1] == '\n'))
			line[--len] = '\0';
		if (!line[0] || line[0] == '#')
			continue;
		{
			char *t1 = strchr(line, '\t');
			char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
			wchar_t *wtr;
			wchar_t *wauto;
			wchar_t *wcus;

			if (!t1 || !t2)
				continue;
			*t1++ = '\0';
			*t2++ = '\0';
			wtr = win_utf8_to_wide(line);
			wauto = *t1 ? win_utf8_to_wide(t1) : NULL;
			wcus = *t2 ? win_utf8_to_wide(t2) : NULL;
			if (wtr && win_is_safe_basename(wtr)) {
				struct cover_rec *r = table_upsert(&g_cov_cache,
								   wtr);
				bool row_changed = false;

				if (r && win_is_safe_basename(wauto) &&
				    !r->auto_file[0]) {
					wchar_t fp[WIN_PATH_CAP];

					if (win_swprintf(fp, WIN_PATH_CAP,
							 L"%ls\\%ls", cdir,
							 wauto) > 0 &&
					    win_is_regular_file(fp)) {
						win_swprintf(r->auto_file, 256,
							     L"%ls", wauto);
						row_changed = true;
					}
				}
				if (r && win_is_safe_basename(wcus) &&
				    !r->custom_file[0]) {
					wchar_t fp[WIN_PATH_CAP];

					if (win_swprintf(fp, WIN_PATH_CAP,
							 L"%ls\\%ls", cdir,
							 wcus) > 0 &&
					    win_is_regular_file(fp)) {
						win_swprintf(r->custom_file,
							     256, L"%ls", wcus);
						row_changed = true;
					}
				}
				if (row_changed) {
					dirty = true;
					++added;
				}
			}
			free(wtr);
			free(wauto);
			free(wcus);
		}
	}
	if (dirty)
		table_save_locked(&g_cov_cache);
	unlock_cov();
	return added;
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
			win_swprintf(cand, WIN_PATH_CAP, L"%ls\\%ls", cdir,
				   g_cov_cache.items[idx].custom_file);
			cand[WIN_PATH_CAP - 1] = L'\0';
			if (win_is_regular_file(cand)) {
				win_swprintf(out_path, cap, L"%ls", cand);
				out_path[cap - 1] = L'\0';
				if (out_is_custom)
					*out_is_custom = true;
				found = true;
			}
		}
		if (!found &&
		    win_is_safe_basename(g_cov_cache.items[idx].auto_file)) {
			win_swprintf(cand, WIN_PATH_CAP, L"%ls\\%ls", cdir,
				   g_cov_cache.items[idx].auto_file);
			cand[WIN_PATH_CAP - 1] = L'\0';
			if (win_is_regular_file(cand)) {
				win_swprintf(out_path, cap, L"%ls", cand);
				out_path[cap - 1] = L'\0';
				found = true;
			}
		}
	}
	unlock_cov();
	return found;
}

static bool store_cover_cropped(const wchar_t *track_fname,
				const wchar_t *src_image, bool is_custom,
				float cx, float cy, float cw, float ch)
{
	wchar_t cdir[WIN_PATH_CAP];
	wchar_t tmp_path[WIN_PATH_CAP];
	wchar_t hex[33];
	wchar_t fname[256];
	wchar_t dst[WIN_PATH_CAP];
	wchar_t old_file[256] = { 0 };
	wchar_t old_auto[256] = { 0 };
	struct cover_rec *r;
	static volatile LONG cov_seq;

	if (!track_fname || !*track_fname || !src_image || !*src_image)
		return false;
	if (!win_covers_dir(cdir, WIN_PATH_CAP))
		return false;

	if (!is_custom) {
		wchar_t existing[WIN_PATH_CAP];
		bool cur_custom = false;

		if (win_covers_get_path(track_fname, existing, WIN_PATH_CAP,
					&cur_custom) && cur_custom)
			return true;
	}

	win_swprintf(tmp_path, WIN_PATH_CAP, L"%ls\\.cov_%08lx_%ld.tmp",
		   cdir, (unsigned long)GetCurrentProcessId(),
		   (long)InterlockedIncrement(&cov_seq));
	tmp_path[WIN_PATH_CAP - 1] = L'\0';

	if (!win_covers_save_cropped_image(src_image, tmp_path, cx, cy, cw, ch,
					   COVER_SAVE_DIM))
		return false;
	if (!win_covers_sha256_file_hex(tmp_path, hex)) {
		DeleteFileW(tmp_path);
		return false;
	}

	/* 基于内容 SHA-256 去重：在临界区内落盘并原子登记，防止并发 GC 误删 */
	win_swprintf(fname, 256, L"img_%ls.jpg", hex);
	win_swprintf(dst, WIN_PATH_CAP, L"%ls\\%ls", cdir, fname);

	lock_cov();
	ensure_cache_locked();
	if (win_is_regular_file(dst)) {
		DeleteFileW(tmp_path);
	} else if (!MoveFileExW(tmp_path, dst, MOVEFILE_REPLACE_EXISTING)) {
		unlock_cov();
		DeleteFileW(tmp_path);
		return false;
	}
	r = table_upsert(&g_cov_cache, track_fname);
	if (r) {
		if (is_custom) {
			/* 更换自定义封面时同步淘汰旧自定义封面与被遮盖的旧自动封面 */
			win_swprintf(old_file, 256, L"%ls", r->custom_file);
			win_swprintf(old_auto, 256, L"%ls", r->auto_file);
			win_swprintf(r->custom_file, 256, L"%ls", fname);
			r->auto_file[0] = L'\0';
		} else {
			win_swprintf(old_file, 256, L"%ls", r->auto_file);
			win_swprintf(r->auto_file, 256, L"%ls", fname);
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
	return store_cover_cropped(track_fname, src_image, true,
				   0.0f, 0.0f, 1.0f, 1.0f);
}

bool win_covers_set_custom_cropped(const wchar_t *track_fname,
				   const wchar_t *src_image,
				   float cx, float cy, float cw, float ch)
{
	return store_cover_cropped(track_fname, src_image, true,
				   cx, cy, cw, ch);
}

bool win_covers_set_auto(const wchar_t *track_fname, const wchar_t *src_image)
{
	return store_cover_cropped(track_fname, src_image, false,
				   0.0f, 0.0f, 1.0f, 1.0f);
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
		win_swprintf(old_custom, 256, L"%ls",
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
		win_swprintf(g_cov_cache.items[idx].track_fname, WIN_PATH_CAP,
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
		win_swprintf(old_auto, 256, L"%ls",
			   g_cov_cache.items[idx].auto_file);
		win_swprintf(old_custom, 256, L"%ls",
			   g_cov_cache.items[idx].custom_file);
		table_remove_idx(&g_cov_cache, idx);
		table_save_locked(&g_cov_cache);
		delete_cover_file_if_unused(&g_cov_cache, old_auto, -1);
		delete_cover_file_if_unused(&g_cov_cache, old_custom, -1);
	}
	unlock_cov();
}

static bool file_is_active_cover_locked(const struct cover_table *t,
					const wchar_t *fname,
					const wchar_t *adir)
{
	int i;

	if (!fname || !*fname)
		return false;
	for (i = 0; i < t->count; ++i) {
		/* 已存在自定义封面时，仅自定义封面为活跃项；无自定义时自动封面为活跃项 */
		const wchar_t *act = t->items[i].custom_file[0]
				     ? t->items[i].custom_file
				     : t->items[i].auto_file;

		if (!act[0] || _wcsicmp(act, fname) != 0)
			continue;
		if (adir && *adir) {
			wchar_t afull[WIN_PATH_CAP];

			win_swprintf(afull, WIN_PATH_CAP, L"%ls\\%ls",
				   adir, t->items[i].track_fname);
			afull[WIN_PATH_CAP - 1] = L'\0';
			if (!win_is_regular_file(afull))
				continue;
		}
		return true;
	}
	return false;
}

static uint64_t scan_orphan_covers(bool remove_files)
{
	wchar_t cdir[WIN_PATH_CAP];
	wchar_t adir[WIN_PATH_CAP] = { 0 };
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;
	uint64_t bytes = 0;

	if (!win_covers_dir(cdir, WIN_PATH_CAP))
		return 0;
	win_audio_dir(adir, WIN_PATH_CAP);
	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", cdir);
	pat[WIN_PATH_CAP - 1] = L'\0';

	lock_cov();
	ensure_cache_locked();
	if (remove_files)
		dedup_and_prune_locked(true);

	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			uint64_t fsz;
			wchar_t full[WIN_PATH_CAP];

			size_t fnlen = wcslen(fd.cFileName);

			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				continue;
			/* 跳过正在写入的临时文件，防并发清缓存误删 */
			if ((fnlen >= 4 &&
			     _wcsicmp(fd.cFileName + fnlen - 4, L".tmp") == 0) ||
			    wcsstr(fd.cFileName, L".tmp.") != NULL)
				continue;
			if (file_is_active_cover_locked(&g_cov_cache,
							fd.cFileName, adir))
				continue;
			fsz = ((uint64_t)fd.nFileSizeHigh << 32) |
			      (uint64_t)fd.nFileSizeLow;
			if (!remove_files) {
				bytes += fsz;
				continue;
			}
			win_swprintf(full, WIN_PATH_CAP, L"%ls\\%ls", cdir,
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
	const wchar_t *argv[20];
	char *out = NULL;
	bool ok = false;

	if (!audio_path || !*audio_path || !track_fname || !*track_fname)
		return false;
	if (win_covers_get_path(track_fname, existing, WIN_PATH_CAP, NULL))
		return false;
	if (!win_tmp_work_dir(wdir, WIN_PATH_CAP))
		return false;

	win_swprintf(tmp_jpg, WIN_PATH_CAP, L"%ls\\emb_%08lx_%08lx.jpg", wdir,
		   (unsigned long)GetCurrentProcessId(),
		   (unsigned long)GetTickCount());
	tmp_jpg[WIN_PATH_CAP - 1] = L'\0';
	DeleteFileW(tmp_jpg);

	argv[0] = L"ffmpeg";
	argv[1] = L"-nostdin";
	argv[2] = L"-hide_banner";
	argv[3] = L"-loglevel";
	argv[4] = L"error";
	argv[5] = L"-protocol_whitelist";
	argv[6] = L"file";
	argv[7] = L"-y";
	argv[8] = L"-i";
	argv[9] = audio_path;
	argv[10] = L"-an";
	argv[11] = L"-sn";
	argv[12] = L"-map";
	argv[13] = L"0:v:0";
	argv[14] = L"-frames:v";
	argv[15] = L"1";
	argv[16] = tmp_jpg;
	argv[17] = NULL;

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

		win_swprintf(res->cover_path, WIN_PATH_CAP, L"%ls", cpath);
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
		win_swprintf(req->audio_path, WIN_PATH_CAP, L"%ls", audio_path);
		req->audio_path[WIN_PATH_CAP - 1] = L'\0';
	}
	win_swprintf(req->track_fname, WIN_PATH_CAP, L"%ls", track_fname);
	req->track_fname[WIN_PATH_CAP - 1] = L'\0';

	th = CreateThread(NULL, 0, cover_worker, req, 0, NULL);
	if (th)
		CloseHandle(th);
	else
		free(req);
}
