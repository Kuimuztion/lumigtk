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
#include <mfplay.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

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
