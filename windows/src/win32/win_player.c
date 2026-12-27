/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * 纯 Win32 音频播放后端：基于系统内置 Media Foundation (MFPlay)。
 * 零第三方依赖；精确解析 FLAC STREAMINFO 时长，支持多格式与倍速播放，
 * 通过 PostMessageW 投递 EOS。
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <initguid.h>
#include <audiopolicy.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfplay.h>
#include <mftransform.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "win_messages.h"
#include "win_player.h"

/* Media Foundation 时间单位为 100 纳秒 */
#define HNS_TO_NS	100LL
#define NS_PER_SEC	1000000000ULL
/* FLAC 魔数(4) + 块头(4) + STREAMINFO(34) 共 42 字节 */
#define FLAC_HDR_LEN	42

/*
 * struct mf_cb - IMFPMediaPlayerCallback 的 C COM 实现
 * @iface: COM 虚表头（须为首字段）
 * @ref:   原子引用计数
 * @hwnd:  投递 WM_APP_PLAYER_EOS 的目标窗口句柄
 * @gen:   创建该回调时绑定的播放代次
 */
struct mf_cb {
	IMFPMediaPlayerCallback	iface;
	LONG			ref;
	HWND			hwnd;
	uintptr_t		gen;
};

static IMFPMediaPlayer *mp;
static struct mf_cb *mp_cb;
static HWND target_hwnd;
static uintptr_t play_gen;
static int64_t duration_ns = -1;
static bool initialized;
static bool mf_started;
static bool want_play;
static bool ducking_opted_out;
static bool muted;
static bool drag_muted;
static float player_volume = 1.0f;
static float gain_linear = 1.0f;
static float fade_factor = 1.0f;
static float playback_speed = 1.0f;
static int64_t pending_seek_ns = -1;
static bool pending_pause_after_seek;

/* ---------- 原生 5 段 Biquad IIR 均衡器 IMFTransform（零外部依赖） ---------- */

#define EQ_BANDS	5
#define EQ_MAX_CH	8

struct eq_biquad {
	double	b0, b1, b2, a1, a2;
	double	z1[EQ_MAX_CH];
	double	z2[EQ_MAX_CH];
};

struct eq_mft {
	IMFTransform		iface;
	LONG			ref;
	CRITICAL_SECTION	cs;
	IMFMediaType		*mtype;
	IMFSample		*pending;
	UINT32			sample_rate;
	UINT32			channels;
	bool			enabled;
	int			bands_db[EQ_BANDS];
	struct eq_biquad	flt[EQ_BANDS];
};

static bool g_eq_enabled;
static int g_eq_bands[EQ_BANDS];
static struct eq_mft *g_active_eq_mft;

static void eq_recompute_locked(struct eq_mft *m)
{
	static const double freqs[EQ_BANDS] = {
		60.0, 230.0, 910.0, 3600.0, 14000.0,
	};
	double fs = m->sample_rate >= 8000 ? (double)m->sample_rate : 44100.0;
	int i;

	for (i = 0; i < EQ_BANDS; ++i) {
		double db = (double)m->bands_db[i];
		double f0 = freqs[i];
		double q = 1.25;
		double a;
		double w0;
		double cs;
		double sn;
		double alpha;
		double a0;

		if (f0 >= fs * 0.45)
			f0 = fs * 0.45;
		if (fabs(db) < 0.05) {
			m->flt[i].b0 = 1.0;
			m->flt[i].b1 = 0.0;
			m->flt[i].b2 = 0.0;
			m->flt[i].a1 = 0.0;
			m->flt[i].a2 = 0.0;
			continue;
		}
		a = pow(10.0, db / 40.0);
		w0 = 2.0 * 3.14159265358979323846 * f0 / fs;
		cs = cos(w0);
		sn = sin(w0);
		alpha = sn / (2.0 * q);
		a0 = 1.0 + alpha / a;
		m->flt[i].b0 = (1.0 + alpha * a) / a0;
		m->flt[i].b1 = (-2.0 * cs) / a0;
		m->flt[i].b2 = (1.0 - alpha * a) / a0;
		m->flt[i].a1 = (-2.0 * cs) / a0;
		m->flt[i].a2 = (1.0 - alpha / a) / a0;
	}
}

static void eq_reset_states_locked(struct eq_mft *m)
{
	int i;

	for (i = 0; i < EQ_BANDS; ++i) {
		memset(m->flt[i].z1, 0, sizeof(m->flt[i].z1));
		memset(m->flt[i].z2, 0, sizeof(m->flt[i].z2));
	}
}

static HRESULT STDMETHODCALLTYPE eq_qi(IMFTransform *self, REFIID riid,
				       void **ppv)
{
	if (!ppv)
		return E_POINTER;
	if (IsEqualIID(riid, &IID_IUnknown) ||
	    IsEqualIID(riid, &IID_IMFTransform)) {
		*ppv = self;
		IMFTransform_AddRef(self);
		return S_OK;
	}
	*ppv = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE eq_addref(IMFTransform *self)
{
	struct eq_mft *m = (struct eq_mft *)self;

	return (ULONG)InterlockedIncrement(&m->ref);
}

static ULONG STDMETHODCALLTYPE eq_release(IMFTransform *self)
{
	struct eq_mft *m = (struct eq_mft *)self;
	ULONG c = (ULONG)InterlockedDecrement(&m->ref);

	if (c == 0) {
		if (m->pending)
			IMFSample_Release(m->pending);
		if (m->mtype)
			IMFMediaType_Release(m->mtype);
		DeleteCriticalSection(&m->cs);
		free(m);
	}
	return c;
}

static HRESULT STDMETHODCALLTYPE eq_get_limits(IMFTransform *self,
					       DWORD *in_min, DWORD *in_max,
					       DWORD *out_min, DWORD *out_max)
{
	(void)self;
	if (!in_min || !in_max || !out_min || !out_max)
		return E_POINTER;
	*in_min = 1;
	*in_max = 1;
	*out_min = 1;
	*out_max = 1;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_get_count(IMFTransform *self, DWORD *in_c,
					      DWORD *out_c)
{
	(void)self;
	if (!in_c || !out_c)
		return E_POINTER;
	*in_c = 1;
	*out_c = 1;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_get_ids(IMFTransform *self, DWORD in_sz,
					    DWORD *in_ids, DWORD out_sz,
					    DWORD *out_ids)
{
	(void)self;
	(void)in_sz;
	(void)in_ids;
	(void)out_sz;
	(void)out_ids;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE eq_get_in_info(IMFTransform *self, DWORD id,
						MFT_INPUT_STREAM_INFO *info)
{
	(void)self;
	if (id != 0)
		return MF_E_INVALIDSTREAMNUMBER;
	if (!info)
		return E_POINTER;
	memset(info, 0, sizeof(*info));
	info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES |
			MFT_INPUT_STREAM_PROCESSES_IN_PLACE;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_get_out_info(IMFTransform *self, DWORD id,
						 MFT_OUTPUT_STREAM_INFO *info)
{
	(void)self;
	if (id != 0)
		return MF_E_INVALIDSTREAMNUMBER;
	if (!info)
		return E_POINTER;
	memset(info, 0, sizeof(*info));
	info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES |
			MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_get_attrs(IMFTransform *self,
					      IMFAttributes **attrs)
{
	(void)self;
	if (attrs)
		*attrs = NULL;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE eq_get_in_attrs(IMFTransform *self, DWORD id,
						 IMFAttributes **attrs)
{
	(void)self;
	(void)id;
	if (attrs)
		*attrs = NULL;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE eq_get_out_attrs(IMFTransform *self, DWORD id,
						  IMFAttributes **attrs)
{
	(void)self;
	(void)id;
	if (attrs)
		*attrs = NULL;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE eq_del_in(IMFTransform *self, DWORD id)
{
	(void)self;
	(void)id;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE eq_add_in(IMFTransform *self, DWORD cnt,
					   DWORD *ids)
{
	(void)self;
	(void)cnt;
	(void)ids;
	return E_NOTIMPL;
}

static HRESULT make_float_partial_type(IMFMediaType **out_type)
{
	IMFMediaType *mt = NULL;
	HRESULT hr = MFCreateMediaType(&mt);

	if (FAILED(hr) || !mt)
		return hr;
	IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
	IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, &MFAudioFormat_Float);
	*out_type = mt;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_get_in_avail(IMFTransform *self, DWORD id,
						 DWORD idx, IMFMediaType **mt)
{
	struct eq_mft *m = (struct eq_mft *)self;

	if (id != 0)
		return MF_E_INVALIDSTREAMNUMBER;
	if (!mt)
		return E_POINTER;
	if (idx != 0)
		return MF_E_NO_MORE_TYPES;
	EnterCriticalSection(&m->cs);
	if (m->mtype) {
		*mt = m->mtype;
		IMFMediaType_AddRef(m->mtype);
		LeaveCriticalSection(&m->cs);
		return S_OK;
	}
	LeaveCriticalSection(&m->cs);
	return make_float_partial_type(mt);
}

static HRESULT STDMETHODCALLTYPE eq_get_out_avail(IMFTransform *self, DWORD id,
						  DWORD idx, IMFMediaType **mt)
{
	return eq_get_in_avail(self, id, idx, mt);
}

static bool validate_float_pcm_type(IMFMediaType *mt, UINT32 *out_rate,
				    UINT32 *out_ch)
{
	GUID major = { 0 };
	GUID sub = { 0 };
	UINT32 ch = 0;
	UINT32 sr = 0;
	UINT32 bps = 0;

	if (!mt)
		return false;
	if (FAILED(IMFMediaType_GetGUID(mt, &MF_MT_MAJOR_TYPE, &major)) ||
	    !IsEqualGUID(&major, &MFMediaType_Audio))
		return false;
	if (FAILED(IMFMediaType_GetGUID(mt, &MF_MT_SUBTYPE, &sub)) ||
	    !IsEqualGUID(&sub, &MFAudioFormat_Float))
		return false;
	if (FAILED(IMFMediaType_GetUINT32(mt, &MF_MT_AUDIO_NUM_CHANNELS, &ch)) ||
	    ch == 0 || ch > EQ_MAX_CH)
		return false;
	if (FAILED(IMFMediaType_GetUINT32(mt, &MF_MT_AUDIO_SAMPLES_PER_SECOND,
					  &sr)) || sr < 8000)
		return false;
	if (SUCCEEDED(IMFMediaType_GetUINT32(mt, &MF_MT_AUDIO_BITS_PER_SAMPLE,
					     &bps)) && bps != 32)
		return false;
	*out_rate = sr;
	*out_ch = ch;
	return true;
}

static HRESULT STDMETHODCALLTYPE eq_set_in_type(IMFTransform *self, DWORD id,
						IMFMediaType *mt, DWORD flags)
{
	struct eq_mft *m = (struct eq_mft *)self;
	UINT32 sr = 0;
	UINT32 ch = 0;

	if (id != 0)
		return MF_E_INVALIDSTREAMNUMBER;
	if (!mt) {
		if (!(flags & MFT_SET_TYPE_TEST_ONLY)) {
			EnterCriticalSection(&m->cs);
			if (m->mtype) {
				IMFMediaType_Release(m->mtype);
				m->mtype = NULL;
			}
			LeaveCriticalSection(&m->cs);
		}
		return S_OK;
	}
	if (!validate_float_pcm_type(mt, &sr, &ch))
		return MF_E_INVALIDMEDIATYPE;
	if (flags & MFT_SET_TYPE_TEST_ONLY)
		return S_OK;
	EnterCriticalSection(&m->cs);
	if (m->mtype)
		IMFMediaType_Release(m->mtype);
	m->mtype = mt;
	IMFMediaType_AddRef(mt);
	m->sample_rate = sr;
	m->channels = ch;
	eq_recompute_locked(m);
	eq_reset_states_locked(m);
	LeaveCriticalSection(&m->cs);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_set_out_type(IMFTransform *self, DWORD id,
						 IMFMediaType *mt, DWORD flags)
{
	return eq_set_in_type(self, id, mt, flags);
}

static HRESULT STDMETHODCALLTYPE eq_get_in_cur(IMFTransform *self, DWORD id,
					       IMFMediaType **mt)
{
	struct eq_mft *m = (struct eq_mft *)self;

	if (id != 0)
		return MF_E_INVALIDSTREAMNUMBER;
	if (!mt)
		return E_POINTER;
	EnterCriticalSection(&m->cs);
	if (!m->mtype) {
		LeaveCriticalSection(&m->cs);
		return MF_E_TRANSFORM_TYPE_NOT_SET;
	}
	*mt = m->mtype;
	IMFMediaType_AddRef(m->mtype);
	LeaveCriticalSection(&m->cs);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_get_out_cur(IMFTransform *self, DWORD id,
						IMFMediaType **mt)
{
	return eq_get_in_cur(self, id, mt);
}

static HRESULT STDMETHODCALLTYPE eq_get_in_stat(IMFTransform *self, DWORD id,
						DWORD *flags)
{
	struct eq_mft *m = (struct eq_mft *)self;

	if (id != 0)
		return MF_E_INVALIDSTREAMNUMBER;
	if (!flags)
		return E_POINTER;
	EnterCriticalSection(&m->cs);
	*flags = m->pending ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
	LeaveCriticalSection(&m->cs);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_get_out_stat(IMFTransform *self,
						 DWORD *flags)
{
	struct eq_mft *m = (struct eq_mft *)self;

	if (!flags)
		return E_POINTER;
	EnterCriticalSection(&m->cs);
	*flags = m->pending ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
	LeaveCriticalSection(&m->cs);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_set_bounds(IMFTransform *self,
					       LONGLONG lower, LONGLONG upper)
{
	(void)self;
	(void)lower;
	(void)upper;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE eq_proc_event(IMFTransform *self, DWORD id,
					       IMFMediaEvent *ev)
{
	(void)self;
	(void)id;
	(void)ev;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE eq_proc_msg(IMFTransform *self,
					     MFT_MESSAGE_TYPE msg,
					     ULONG_PTR param)
{
	struct eq_mft *m = (struct eq_mft *)self;

	(void)param;
	if (msg == MFT_MESSAGE_COMMAND_FLUSH) {
		EnterCriticalSection(&m->cs);
		if (m->pending) {
			IMFSample_Release(m->pending);
			m->pending = NULL;
		}
		eq_reset_states_locked(m);
		LeaveCriticalSection(&m->cs);
	}
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE eq_proc_input(IMFTransform *self, DWORD id,
					       IMFSample *sample, DWORD flags)
{
	struct eq_mft *m = (struct eq_mft *)self;

	(void)flags;
	if (id != 0)
		return MF_E_INVALIDSTREAMNUMBER;
	if (!sample)
		return E_POINTER;
	EnterCriticalSection(&m->cs);
	if (!m->mtype) {
		LeaveCriticalSection(&m->cs);
		return MF_E_TRANSFORM_TYPE_NOT_SET;
	}
	if (m->pending) {
		LeaveCriticalSection(&m->cs);
		return MF_E_NOTACCEPTING;
	}
	m->pending = sample;
	IMFSample_AddRef(sample);
	LeaveCriticalSection(&m->cs);
	return S_OK;
}

static void eq_apply_sample_locked(struct eq_mft *m, IMFSample *sample)
{
	IMFMediaBuffer *buf = NULL;
	BYTE *data = NULL;
	DWORD cur_len = 0;
	UINT32 ch = m->channels;

	if (!m->enabled || ch == 0 || ch > EQ_MAX_CH)
		return;
	if (FAILED(IMFSample_ConvertToContiguousBuffer(sample, &buf)) || !buf)
		return;
	if (SUCCEEDED(IMFMediaBuffer_Lock(buf, &data, NULL, &cur_len)) &&
	    data && cur_len >= ch * sizeof(float)) {
		float *pcm = (float *)data;
		DWORD frames = cur_len / (ch * (DWORD)sizeof(float));
		DWORD f;
		UINT32 c;
		int b;

		for (f = 0; f < frames; ++f) {
			for (c = 0; c < ch; ++c) {
				double x = (double)pcm[f * ch + c];

				for (b = 0; b < EQ_BANDS; ++b) {
					struct eq_biquad *q = &m->flt[b];
					double y = q->b0 * x + q->z1[c];

					q->z1[c] = q->b1 * x - q->a1 * y +
						   q->z2[c];
					q->z2[c] = q->b2 * x - q->a2 * y;
					x = y;
				}
				if (x > 1.0)
					x = 1.0;
				else if (x < -1.0)
					x = -1.0;
				pcm[f * ch + c] = (float)x;
			}
		}
		IMFMediaBuffer_Unlock(buf);
	}
	IMFMediaBuffer_Release(buf);
}

static HRESULT STDMETHODCALLTYPE eq_proc_output(IMFTransform *self, DWORD flags,
						DWORD count,
						MFT_OUTPUT_DATA_BUFFER *bufs,
						DWORD *status)
{
	struct eq_mft *m = (struct eq_mft *)self;

	(void)flags;
	if (count < 1 || !bufs || !status)
		return E_INVALIDARG;
	*status = 0;
	EnterCriticalSection(&m->cs);
	if (!m->pending) {
		LeaveCriticalSection(&m->cs);
		return MF_E_TRANSFORM_NEED_MORE_INPUT;
	}
	eq_apply_sample_locked(m, m->pending);
	bufs[0].pSample = m->pending;
	bufs[0].dwStatus = 0;
	bufs[0].pEvents = NULL;
	m->pending = NULL;
	LeaveCriticalSection(&m->cs);
	return S_OK;
}

static IMFTransformVtbl g_eq_mft_vtbl = {
	eq_qi,
	eq_addref,
	eq_release,
	eq_get_limits,
	eq_get_count,
	eq_get_ids,
	eq_get_in_info,
	eq_get_out_info,
	eq_get_attrs,
	eq_get_in_attrs,
	eq_get_out_attrs,
	eq_del_in,
	eq_add_in,
	eq_get_in_avail,
	eq_get_out_avail,
	eq_set_in_type,
	eq_set_out_type,
	eq_get_in_cur,
	eq_get_out_cur,
	eq_get_in_stat,
	eq_get_out_stat,
	eq_set_bounds,
	eq_proc_event,
	eq_proc_msg,
	eq_proc_input,
	eq_proc_output,
};

static struct eq_mft *eq_mft_create(void)
{
	struct eq_mft *m = calloc(1, sizeof(*m));

	if (!m)
		return NULL;
	m->iface.lpVtbl = &g_eq_mft_vtbl;
	m->ref = 1;
	InitializeCriticalSection(&m->cs);
	m->sample_rate = 44100;
	m->channels = 2;
	m->enabled = g_eq_enabled;
	memcpy(m->bands_db, g_eq_bands, sizeof(g_eq_bands));
	eq_recompute_locked(m);
	return m;
}

void win_player_set_eq(bool enabled, const int bands_db[5])
{
	int i;

	g_eq_enabled = enabled;
	if (bands_db) {
		for (i = 0; i < EQ_BANDS; ++i) {
			int v = bands_db[i];

			if (v < -12)
				v = -12;
			if (v > 12)
				v = 12;
			g_eq_bands[i] = v;
		}
	}
	if (g_active_eq_mft) {
		EnterCriticalSection(&g_active_eq_mft->cs);
		g_active_eq_mft->enabled = g_eq_enabled;
		memcpy(g_active_eq_mft->bands_db, g_eq_bands,
		       sizeof(g_eq_bands));
		eq_recompute_locked(g_active_eq_mft);
		LeaveCriticalSection(&g_active_eq_mft->cs);
	}
}

/*
 * 解析标准 FLAC STREAMINFO（RFC 9639）获取纳秒级精确时长，
 * 避免 Windows 内置 MFFlacSource 将时长截断为整秒。
 */
static int64_t flac_duration_ns(const wchar_t *path)
{
	unsigned char b[FLAC_HDR_LEN];
	FILE *fp = _wfopen(path, L"rb");
	uint32_t blen;
	uint32_t rate;
	uint64_t samples;
	uint64_t sec;
	uint64_t rem;

	if (!fp)
		return -1;
	if (fread(b, 1, sizeof(b), fp) != sizeof(b)) {
		fclose(fp);
		return -1;
	}
	fclose(fp);

	if (b[0] != 'f' || b[1] != 'L' || b[2] != 'a' || b[3] != 'C')
		return -1;
	if ((b[4] & 0x7F) != 0)
		return -1;
	blen = ((uint32_t)b[5] << 16) | ((uint32_t)b[6] << 8) | b[7];
	if (blen < 34)
		return -1;

	rate = ((uint32_t)b[18] << 12) | ((uint32_t)b[19] << 4) |
	       ((uint32_t)b[20] >> 4);
	samples = ((uint64_t)(b[21] & 0x0F) << 32) | ((uint64_t)b[22] << 24) |
		  ((uint64_t)b[23] << 16) | ((uint64_t)b[24] << 8) |
		  (uint64_t)b[25];
	if (rate == 0 || samples == 0)
		return -1;

	sec = samples / rate;
	rem = samples % rate;
	if (sec > (uint64_t)(INT64_MAX / (int64_t)NS_PER_SEC) - 1)
		return INT64_MAX;
	return (int64_t)(sec * NS_PER_SEC + (rem * NS_PER_SEC) / rate);
}

static int64_t prop_to_ns(const PROPVARIANT *pv)
{
	int64_t hns;

	if (pv->vt == VT_I8)
		hns = (int64_t)pv->hVal.QuadPart;
	else if (pv->vt == VT_UI8)
		hns = (int64_t)pv->uhVal.QuadPart;
	else
		return -1;

	if (hns < 0)
		return -1;
	if (hns > INT64_MAX / HNS_TO_NS)
		return INT64_MAX;
	return hns * HNS_TO_NS;
}

static HRESULT STDMETHODCALLTYPE cb_qi(IMFPMediaPlayerCallback *self,
				       REFIID riid, void **ppv)
{
	if (!ppv)
		return E_POINTER;
	if (IsEqualIID(riid, &IID_IUnknown) ||
	    IsEqualIID(riid, &IID_IMFPMediaPlayerCallback)) {
		*ppv = self;
		IMFPMediaPlayerCallback_AddRef(self);
		return S_OK;
	}
	*ppv = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE cb_addref(IMFPMediaPlayerCallback *self)
{
	struct mf_cb *cb = (struct mf_cb *)self;

	return (ULONG)InterlockedIncrement(&cb->ref);
}

static ULONG STDMETHODCALLTYPE cb_release(IMFPMediaPlayerCallback *self)
{
	struct mf_cb *cb = (struct mf_cb *)self;
	ULONG count = (ULONG)InterlockedDecrement(&cb->ref);

	if (count == 0)
		free(cb);
	return count;
}

static void STDMETHODCALLTYPE cb_on_event(IMFPMediaPlayerCallback *self,
					  MFP_EVENT_HEADER *hdr)
{
	struct mf_cb *cb = (struct mf_cb *)self;

	if (!hdr || !cb->hwnd)
		return;
	if (hdr->eEventType == MFP_EVENT_TYPE_ERROR || FAILED(hdr->hrEvent)) {
		PostMessageW(cb->hwnd, WM_APP_PLAYER_ERROR, (WPARAM)cb->gen,
			     (LPARAM)hdr->hrEvent);
		return;
	}
	if (hdr->eEventType == MFP_EVENT_TYPE_PLAYBACK_ENDED)
		PostMessageW(cb->hwnd, WM_APP_PLAYER_EOS, (WPARAM)cb->gen, 0);
	else if (hdr->eEventType == MFP_EVENT_TYPE_MEDIAITEM_SET ||
		 hdr->eEventType == MFP_EVENT_TYPE_PLAY)
		PostMessageW(cb->hwnd, WM_APP_PLAYER_READY, (WPARAM)cb->gen, 0);
}

static IMFPMediaPlayerCallbackVtbl mf_cb_vtbl = {
	cb_qi,
	cb_addref,
	cb_release,
	cb_on_event,
};

static void close_media(void)
{
	++play_gen;
	want_play = false;
	ducking_opted_out = false;
	duration_ns = -1;
	pending_seek_ns = -1;
	pending_pause_after_seek = false;
	if (mp) {
		IMFPMediaPlayer_Shutdown(mp);
		IMFPMediaPlayer_Release(mp);
		mp = NULL;
	}
	if (g_active_eq_mft) {
		IMFTransform_Release(&g_active_eq_mft->iface);
		g_active_eq_mft = NULL;
	}
	if (mp_cb) {
		IMFPMediaPlayerCallback_Release(&mp_cb->iface);
		mp_cb = NULL;
	}
}

bool win_player_init(HWND notify_hwnd)
{
	HRESULT hr;

	target_hwnd = notify_hwnd;
	hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
	if (FAILED(hr))
		return false;
	mf_started = true;
	initialized = true;
	return true;
}

void win_player_shutdown(void)
{
	close_media();
	initialized = false;
	target_hwnd = NULL;
	if (mf_started) {
		MFShutdown();
		mf_started = false;
	}
}

bool win_player_is_current_gen(uintptr_t gen)
{
	return initialized && gen == play_gen;
}

static float effective_volume(void)
{
	float eff = player_volume * gain_linear * fade_factor;

	if (eff < 0.0f)
		eff = 0.0f;
	if (eff > 1.0f)
		eff = 1.0f;
	return eff;
}

static void apply_audio_output_state(IMFPMediaPlayer *p)
{
	if (!p)
		return;
	IMFPMediaPlayer_SetVolume(p, effective_volume());
	IMFPMediaPlayer_SetMute(p, (muted || drag_muted) ? TRUE : FALSE);
}

/*
 * opt_out_device_ducking - 为指定渲染端点上属于当前进程的音频会话退出系统闪避
 */
static bool opt_out_device_ducking(IMMDevice *dev, DWORD my_pid)
{
	IAudioSessionManager2 *mgr = NULL;
	IAudioSessionEnumerator *sess_enum = NULL;
	int sess_count = 0;
	int si;
	bool found = false;
	HRESULT hr;

	hr = IMMDevice_Activate(dev, &IID_IAudioSessionManager2,
				CLSCTX_ALL, NULL, (void **)&mgr);
	if (FAILED(hr) || !mgr)
		return false;
	hr = IAudioSessionManager2_GetSessionEnumerator(mgr, &sess_enum);
	if (FAILED(hr) || !sess_enum) {
		IAudioSessionManager2_Release(mgr);
		return false;
	}
	if (FAILED(IAudioSessionEnumerator_GetCount(sess_enum, &sess_count)))
		sess_count = 0;

	for (si = 0; si < sess_count; ++si) {
		IAudioSessionControl *c1 = NULL;
		IAudioSessionControl2 *c2 = NULL;
		DWORD pid = 0;

		if (FAILED(IAudioSessionEnumerator_GetSession(
			    sess_enum, si, &c1)) || !c1)
			continue;
		if (SUCCEEDED(IAudioSessionControl_QueryInterface(
			    c1, &IID_IAudioSessionControl2, (void **)&c2)) &&
		    c2) {
			if (SUCCEEDED(IAudioSessionControl2_GetProcessId(
				    c2, &pid)) && pid == my_pid) {
				if (SUCCEEDED(
					    IAudioSessionControl2_SetDuckingPreference(
						    c2, TRUE)))
					found = true;
			}
			IAudioSessionControl2_Release(c2);
		}
		IAudioSessionControl_Release(c1);
	}
	IAudioSessionEnumerator_Release(sess_enum);
	IAudioSessionManager2_Release(mgr);
	return found;
}

/*
 * opt_out_system_ducking - 为本进程全部活动 WASAPI 音频会话关闭系统自动闪避
 *
 * 当其他应用（语音通话、游戏、视频、浏览器等）同时输出或采集音频时，
 * Windows 通信闪避机制默认会将其他媒体应用的音量自动压低 50%~80%。
 * 调用 IAudioSessionControl2::SetDuckingPreference(TRUE) 声明退出自动降音量。
 */
static void opt_out_system_ducking(void)
{
	IMMDeviceEnumerator *dev_enum = NULL;
	IMMDeviceCollection *devs = NULL;
	UINT dev_count = 0;
	UINT di;
	DWORD my_pid = GetCurrentProcessId();
	bool matched = false;
	HRESULT hr;

	hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
			      &IID_IMMDeviceEnumerator, (void **)&dev_enum);
	if (FAILED(hr) || !dev_enum)
		return;
	hr = IMMDeviceEnumerator_EnumAudioEndpoints(
		dev_enum, eRender, DEVICE_STATE_ACTIVE, &devs);
	if (FAILED(hr) || !devs) {
		IMMDeviceEnumerator_Release(dev_enum);
		return;
	}
	if (FAILED(IMMDeviceCollection_GetCount(devs, &dev_count)))
		dev_count = 0;

	for (di = 0; di < dev_count; ++di) {
		IMMDevice *dev = NULL;

		if (FAILED(IMMDeviceCollection_Item(devs, di, &dev)) || !dev)
			continue;
		if (opt_out_device_ducking(dev, my_pid))
			matched = true;
		IMMDevice_Release(dev);
	}
	if (matched)
		ducking_opted_out = true;
	IMMDeviceCollection_Release(devs);
	IMMDeviceEnumerator_Release(dev_enum);
}

bool win_player_open_at(const wchar_t *path, int64_t start_ns,
			bool start_paused)
{
	IMFPMediaPlayer *p = NULL;
	IMFPMediaItem *item = NULL;
	struct mf_cb *cb = NULL;
	PROPVARIANT dur;
	HRESULT hr;

	if (!initialized || !path || !*path)
		return false;

	close_media();
	cb = calloc(1, sizeof(*cb));
	if (!cb)
		return false;
	cb->iface.lpVtbl = &mf_cb_vtbl;
	cb->ref = 1;
	cb->hwnd = target_hwnd;
	cb->gen = play_gen;

	hr = MFPCreateMediaPlayer(NULL, FALSE, 0, &cb->iface, NULL, &p);
	if (FAILED(hr) || !p)
		goto out_release_cb;

	/* 挂载可选纯 C17 5 段 Biquad 参数均衡器 MFT（fOptional=TRUE 保障 100% 兼容） */
	{
		struct eq_mft *eq = eq_mft_create();

		if (eq) {
			if (SUCCEEDED(IMFPMediaPlayer_InsertEffect(
				    p, (IUnknown *)&eq->iface, TRUE))) {
				g_active_eq_mft = eq;
			} else {
				IMFTransform_Release(&eq->iface);
			}
		}
	}

	hr = IMFPMediaPlayer_CreateMediaItemFromURL(p, path, TRUE, 0, &item);
	if (FAILED(hr) || !item)
		goto out_shutdown_mp;

	duration_ns = flac_duration_ns(path);
	if (duration_ns < 0) {
		PropVariantInit(&dur);
		if (SUCCEEDED(IMFPMediaItem_GetDuration(item,
							&MFP_POSITIONTYPE_100NS,
							&dur)))
			duration_ns = prop_to_ns(&dur);
		PropVariantClear(&dur);
	}

	hr = IMFPMediaPlayer_SetMediaItem(p, item);
	if (FAILED(hr))
		goto out_release_item;

	IMFPMediaItem_Release(item);
	item = NULL;

	apply_audio_output_state(p);

	if (start_ns > 0)
		pending_seek_ns = start_ns;
	pending_pause_after_seek = start_paused;

	if (start_paused) {
		/*
		 * MFPlay 处于初始 STOPPED 态时不可直接 Pause（会触发 0xC00D36FC），
		 * 保持加载就绪态并保留 pending_seek_ns，待用户点播放时无缝续播。
		 */
		want_play = false;
	} else {
		hr = IMFPMediaPlayer_Play(p);
		if (FAILED(hr))
			goto out_shutdown_mp;
		want_play = true;
	}

	if (fabsf(playback_speed - 1.0f) > 0.01f)
		IMFPMediaPlayer_SetRate(p, playback_speed);

	mp = p;
	mp_cb = cb;
	return true;

out_release_item:
	IMFPMediaItem_Release(item);
out_shutdown_mp:
	IMFPMediaPlayer_Shutdown(p);
	IMFPMediaPlayer_Release(p);
	duration_ns = -1;
out_release_cb:
	IMFPMediaPlayerCallback_Release(&cb->iface);
	return false;
}

bool win_player_open(const wchar_t *path)
{
	return win_player_open_at(path, 0, false);
}

void win_player_toggle(void)
{
	HRESULT hr;

	if (!mp)
		return;
	hr = want_play ? IMFPMediaPlayer_Pause(mp) : IMFPMediaPlayer_Play(mp);
	if (SUCCEEDED(hr)) {
		want_play = !want_play;
		if (want_play)
			opt_out_system_ducking();
	}
}

void win_player_play(void)
{
	if (!mp || want_play)
		return;
	if (SUCCEEDED(IMFPMediaPlayer_Play(mp))) {
		want_play = true;
		opt_out_system_ducking();
	}
}

void win_player_pause(void)
{
	if (!mp || !want_play)
		return;
	if (SUCCEEDED(IMFPMediaPlayer_Pause(mp)))
		want_play = false;
}

void win_player_stop(void)
{
	close_media();
}

bool win_player_is_playing(void)
{
	return want_play;
}

int64_t win_player_position(void)
{
	PROPVARIANT pv;
	int64_t pos;
	HRESULT hr;

	if (!mp)
		return -1;
	if (want_play && !ducking_opted_out)
		opt_out_system_ducking();
	if (!want_play && pending_seek_ns > 0)
		return pending_seek_ns;
	PropVariantInit(&pv);
	hr = IMFPMediaPlayer_GetPosition(mp, &MFP_POSITIONTYPE_100NS, &pv);
	pos = SUCCEEDED(hr) ? prop_to_ns(&pv) : -1;
	PropVariantClear(&pv);
	if (pos >= 0 && duration_ns > 0 && pos > duration_ns)
		pos = duration_ns;
	return pos;
}

int64_t win_player_duration(void)
{
	PROPVARIANT pv;
	HRESULT hr;

	if (duration_ns >= 0)
		return duration_ns;
	if (!mp)
		return -1;
	PropVariantInit(&pv);
	hr = IMFPMediaPlayer_GetDuration(mp, &MFP_POSITIONTYPE_100NS, &pv);
	if (SUCCEEDED(hr))
		duration_ns = prop_to_ns(&pv);
	PropVariantClear(&pv);
	return duration_ns;
}

void win_player_seek(int64_t ns)
{
	PROPVARIANT pv;

	if (!mp)
		return;
	if (ns < 0)
		ns = 0;
	if (duration_ns > 0 && ns > duration_ns)
		ns = duration_ns;
	/* 若处于暂停恢复后的待定位态，同步更新 pending_seek_ns 防止下次 Play 覆写回旧位置 */
	if (pending_seek_ns >= 0)
		pending_seek_ns = ns;
	PropVariantInit(&pv);
	pv.vt = VT_I8;
	pv.hVal.QuadPart = ns / HNS_TO_NS;
	IMFPMediaPlayer_SetPosition(mp, &MFP_POSITIONTYPE_100NS, &pv);
}

void win_player_set_volume(float vol)
{
	if (vol < 0.0f)
		vol = 0.0f;
	if (vol > 1.0f)
		vol = 1.0f;
	player_volume = vol;
	if (mp)
		IMFPMediaPlayer_SetVolume(mp, effective_volume());
}

float win_player_get_volume(void)
{
	return player_volume;
}

void win_player_set_mute(bool mute)
{
	muted = mute;
	apply_audio_output_state(mp);
}

bool win_player_is_muted(void)
{
	return muted;
}

void win_player_set_drag_mute(bool drag_mute)
{
	drag_muted = drag_mute;
	apply_audio_output_state(mp);
}

bool win_player_set_speed(float speed)
{
	if (speed < 0.5f)
		speed = 0.5f;
	if (speed > 2.0f)
		speed = 2.0f;
	playback_speed = speed;
	if (!mp)
		return true;
	return SUCCEEDED(IMFPMediaPlayer_SetRate(mp, speed));
}

void win_player_on_ready(uintptr_t gen)
{
	if (!win_player_is_current_gen(gen) || !mp)
		return;
	apply_audio_output_state(mp);
	opt_out_system_ducking();
	if (pending_seek_ns > 0 && want_play) {
		int64_t target = pending_seek_ns;

		pending_seek_ns = -1;
		pending_pause_after_seek = false;
		win_player_seek(target);
	}
	if (want_play && fabsf(playback_speed - 1.0f) > 0.01f)
		IMFPMediaPlayer_SetRate(mp, playback_speed);
}

float win_player_get_speed(void)
{
	return playback_speed;
}

void win_player_set_gain_linear(float gain)
{
	if (gain < 0.15f)
		gain = 0.15f;
	if (gain > 2.0f)
		gain = 2.0f;
	gain_linear = gain;
	if (mp)
		IMFPMediaPlayer_SetVolume(mp, effective_volume());
}

void win_player_set_fade_factor(float factor)
{
	if (factor < 0.0f)
		factor = 0.0f;
	if (factor > 1.0f)
		factor = 1.0f;
	fade_factor = factor;
	if (mp)
		IMFPMediaPlayer_SetVolume(mp, effective_volume());
}
