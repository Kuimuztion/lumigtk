/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Windows 10/11 原生系统媒体传输控制（SMTC）集成：
 * - 通过 combase.dll 动态获取 RoGetActivationFactory 与 HSTRING 接口
 * - 绑定主窗口的 ISystemMediaTransportControlsInterop
 * - 将物理多媒体键、蓝牙耳机按键及系统快捷中心按钮转发为 WM_APP_SMTC_CMD
 * - 实时同步曲目标题、播放状态与本地封面缩略图
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <initguid.h>
#include <roapi.h>
#include <winstring.h>
#include <systemmediatransportcontrolsinterop.h>
#include <windows.media.h>
#include <windows.foundation.h>
#include <windows.storage.streams.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_common.h"
#include "win_messages.h"
#include "win_smtc.h"

typedef HRESULT (WINAPI *fn_ro_get_factory)(HSTRING, REFIID, void **);
typedef HRESULT (WINAPI *fn_win_create_str)(LPCWSTR, UINT32, HSTRING *);
typedef HRESULT (WINAPI *fn_win_delete_str)(HSTRING);

typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgs
	smtc_btn_handler_t;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgsVtbl
	smtc_btn_handler_vtbl_t;

struct smtc_btn_cb {
	smtc_btn_handler_t	iface;
	LONG			ref;
	HWND			hwnd;
};

static HMODULE g_combase;
static fn_ro_get_factory g_ro_get_factory;
static fn_win_create_str g_win_create_str;
static fn_win_delete_str g_win_delete_str;

static __x_ABI_CWindows_CMedia_CISystemMediaTransportControls *g_smtc;
static struct smtc_btn_cb *g_btn_cb;
static EventRegistrationToken g_btn_tok;
static bool g_btn_registered;

static HSTRING make_hstring(const wchar_t *s)
{
	HSTRING hs = NULL;

	if (!g_win_create_str || !s)
		return NULL;
	if (FAILED(g_win_create_str(s, (UINT32)wcslen(s), &hs)))
		return NULL;
	return hs;
}

static void free_hstring(HSTRING hs)
{
	if (hs && g_win_delete_str)
		g_win_delete_str(hs);
}

static HRESULT STDMETHODCALLTYPE btn_qi(smtc_btn_handler_t *self,
					REFIID riid, void **ppv)
{
	if (!ppv)
		return E_POINTER;
	if (IsEqualIID(riid, &IID_IUnknown) ||
	    IsEqualIID(riid, &IID_IAgileObject) ||
	    IsEqualIID(riid,
		       &IID___FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgs)) {
		*ppv = self;
		self->lpVtbl->AddRef(self);
		return S_OK;
	}
	*ppv = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE btn_addref(smtc_btn_handler_t *self)
{
	struct smtc_btn_cb *cb = (struct smtc_btn_cb *)self;

	return (ULONG)InterlockedIncrement(&cb->ref);
}

static ULONG STDMETHODCALLTYPE btn_release(smtc_btn_handler_t *self)
{
	struct smtc_btn_cb *cb = (struct smtc_btn_cb *)self;
	ULONG count = (ULONG)InterlockedDecrement(&cb->ref);

	if (count == 0)
		free(cb);
	return count;
}

static HRESULT STDMETHODCALLTYPE btn_invoke(
	smtc_btn_handler_t *self,
	__x_ABI_CWindows_CMedia_CISystemMediaTransportControls *sender,
	__x_ABI_CWindows_CMedia_CISystemMediaTransportControlsButtonPressedEventArgs
		*args)
{
	struct smtc_btn_cb *cb = (struct smtc_btn_cb *)self;
	__x_ABI_CWindows_CMedia_CSystemMediaTransportControlsButton btn;
	enum win_smtc_cmd cmd = 0;

	(void)sender;
	if (!args || !cb->hwnd)
		return S_OK;
	if (FAILED(args->lpVtbl->get_Button(args, &btn)))
		return S_OK;
	switch (btn) {
	case SystemMediaTransportControlsButton_Play:
		cmd = WIN_SMTC_PLAY;
		break;
	case SystemMediaTransportControlsButton_Pause:
		cmd = WIN_SMTC_PAUSE;
		break;
	case SystemMediaTransportControlsButton_Next:
		cmd = WIN_SMTC_NEXT;
		break;
	case SystemMediaTransportControlsButton_Previous:
		cmd = WIN_SMTC_PREV;
		break;
	case SystemMediaTransportControlsButton_Stop:
		cmd = WIN_SMTC_STOP;
		break;
	default:
		break;
	}
	if (cmd != 0)
		PostMessageW(cb->hwnd, WM_APP_SMTC_CMD, (WPARAM)cmd, 0);
	return S_OK;
}

static smtc_btn_handler_vtbl_t g_btn_vtbl = {
	btn_qi,
	btn_addref,
	btn_release,
	btn_invoke,
};

static bool load_combase_procs(void)
{
	FARPROC p1;
	FARPROC p2;
	FARPROC p3;

	if (g_ro_get_factory)
		return true;
	/* 强制仅从 System32 加载系统 combase.dll，封堵当前目录 DLL 劫持 */
	g_combase = LoadLibraryExW(L"combase.dll", NULL,
				   LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!g_combase)
		return false;
	p1 = GetProcAddress(g_combase, "RoGetActivationFactory");
	p2 = GetProcAddress(g_combase, "WindowsCreateString");
	p3 = GetProcAddress(g_combase, "WindowsDeleteString");
	if (!p1 || !p2 || !p3)
		return false;
	memcpy(&g_ro_get_factory, &p1, sizeof(p1));
	memcpy(&g_win_create_str, &p2, sizeof(p2));
	memcpy(&g_win_delete_str, &p3, sizeof(p3));
	return true;
}

bool win_smtc_init(HWND hwnd)
{
	ISystemMediaTransportControlsInterop *interop = NULL;
	HSTRING cls_name = NULL;
	HRESULT hr;

	if (!hwnd || !load_combase_procs())
		return false;
	cls_name = make_hstring(
		L"Windows.Media.SystemMediaTransportControls");
	if (!cls_name)
		return false;

	hr = g_ro_get_factory(cls_name, &IID_ISystemMediaTransportControlsInterop,
			      (void **)&interop);
	free_hstring(cls_name);
	if (FAILED(hr) || !interop)
		return false;

	hr = ISystemMediaTransportControlsInterop_GetForWindow(
		interop, hwnd,
		&IID___x_ABI_CWindows_CMedia_CISystemMediaTransportControls,
		(void **)&g_smtc);
	ISystemMediaTransportControlsInterop_Release(interop);
	if (FAILED(hr) || !g_smtc)
		return false;

	g_smtc->lpVtbl->put_IsEnabled(g_smtc, TRUE);
	g_smtc->lpVtbl->put_IsPlayEnabled(g_smtc, TRUE);
	g_smtc->lpVtbl->put_IsPauseEnabled(g_smtc, TRUE);
	g_smtc->lpVtbl->put_IsNextEnabled(g_smtc, TRUE);
	g_smtc->lpVtbl->put_IsPreviousEnabled(g_smtc, TRUE);
	g_smtc->lpVtbl->put_IsStopEnabled(g_smtc, TRUE);
	g_smtc->lpVtbl->put_PlaybackStatus(g_smtc, MediaPlaybackStatus_Closed);

	g_btn_cb = calloc(1, sizeof(*g_btn_cb));
	if (g_btn_cb) {
		g_btn_cb->iface.lpVtbl = &g_btn_vtbl;
		g_btn_cb->ref = 1;
		g_btn_cb->hwnd = hwnd;
		hr = g_smtc->lpVtbl->add_ButtonPressed(
			g_smtc, &g_btn_cb->iface, &g_btn_tok);
		if (SUCCEEDED(hr))
			g_btn_registered = true;
	}
	return true;
}

void win_smtc_shutdown(void)
{
	if (g_smtc) {
		if (g_btn_registered) {
			g_smtc->lpVtbl->remove_ButtonPressed(g_smtc, g_btn_tok);
			g_btn_registered = false;
		}
		g_smtc->lpVtbl->put_IsEnabled(g_smtc, FALSE);
		g_smtc->lpVtbl->Release(g_smtc);
		g_smtc = NULL;
	}
	if (g_btn_cb) {
		g_btn_cb->hwnd = NULL;
		g_btn_cb->iface.lpVtbl->Release(&g_btn_cb->iface);
		g_btn_cb = NULL;
	}
	if (g_combase) {
		FreeLibrary(g_combase);
		g_combase = NULL;
		g_ro_get_factory = NULL;
		g_win_create_str = NULL;
		g_win_delete_str = NULL;
	}
}

void win_smtc_update_state(bool playing, bool stopped)
{
	__x_ABI_CWindows_CMedia_CMediaPlaybackStatus st;

	if (!g_smtc)
		return;
	if (stopped)
		st = MediaPlaybackStatus_Stopped;
	else
		st = playing ? MediaPlaybackStatus_Playing
			     : MediaPlaybackStatus_Paused;
	g_smtc->lpVtbl->put_PlaybackStatus(g_smtc, st);
}

static __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference *
create_thumb_ref(const wchar_t *cover_path)
{
	wchar_t uri_buf[1400];
	size_t o = 0;
	const wchar_t *p;
	HSTRING hs_uri_cls = NULL;
	HSTRING hs_uri_val = NULL;
	HSTRING hs_ras_cls = NULL;
	__x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory *uri_fac = NULL;
	__x_ABI_CWindows_CFoundation_CIUriRuntimeClass *uri_obj = NULL;
	__x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReferenceStatics
		*ras_fac = NULL;
	__x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference
		*ref = NULL;
	HRESULT hr;

	if (!cover_path || !*cover_path)
		return NULL;
	win_swprintf(uri_buf, sizeof(uri_buf) / sizeof(uri_buf[0]),
		     L"file:///");
	o = wcslen(uri_buf);
	for (p = cover_path; *p && o + 4 < 1400; ++p) {
		if (*p == L'\\') {
			uri_buf[o++] = L'/';
		} else if (*p == L' ') {
			uri_buf[o++] = L'%';
			uri_buf[o++] = L'2';
			uri_buf[o++] = L'0';
		} else if (*p == L'#') {
			uri_buf[o++] = L'%';
			uri_buf[o++] = L'2';
			uri_buf[o++] = L'3';
		} else if (*p == L'%') {
			uri_buf[o++] = L'%';
			uri_buf[o++] = L'2';
			uri_buf[o++] = L'5';
		} else if (*p == L'?') {
			uri_buf[o++] = L'%';
			uri_buf[o++] = L'3';
			uri_buf[o++] = L'F';
		} else {
			uri_buf[o++] = *p;
		}
	}
	uri_buf[o] = L'\0';

	hs_uri_cls = make_hstring(L"Windows.Foundation.Uri");
	hs_uri_val = make_hstring(uri_buf);
	hs_ras_cls = make_hstring(
		L"Windows.Storage.Streams.RandomAccessStreamReference");
	if (!hs_uri_cls || !hs_uri_val || !hs_ras_cls)
		goto out;

	hr = g_ro_get_factory(
		hs_uri_cls,
		&IID___x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory,
		(void **)&uri_fac);
	if (FAILED(hr) || !uri_fac)
		goto out;

	hr = uri_fac->lpVtbl->CreateUri(uri_fac, hs_uri_val, &uri_obj);
	if (FAILED(hr) || !uri_obj)
		goto out;

	hr = g_ro_get_factory(
		hs_ras_cls,
		&IID___x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReferenceStatics,
		(void **)&ras_fac);
	if (FAILED(hr) || !ras_fac)
		goto out;

	ras_fac->lpVtbl->CreateFromUri(ras_fac, uri_obj, &ref);

out:
	if (ras_fac)
		ras_fac->lpVtbl->Release(ras_fac);
	if (uri_obj)
		uri_obj->lpVtbl->Release(uri_obj);
	if (uri_fac)
		uri_fac->lpVtbl->Release(uri_fac);
	free_hstring(hs_ras_cls);
	free_hstring(hs_uri_val);
	free_hstring(hs_uri_cls);
	return ref;
}

void win_smtc_update_metadata(const wchar_t *title, const wchar_t *cover_path)
{
	__x_ABI_CWindows_CMedia_CISystemMediaTransportControlsDisplayUpdater
		*upd = NULL;
	__x_ABI_CWindows_CMedia_CIMusicDisplayProperties *music = NULL;
	__x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference
		*thumb = NULL;
	HSTRING hs_title = NULL;
	HSTRING hs_artist = NULL;

	if (!g_smtc)
		return;
	if (FAILED(g_smtc->lpVtbl->get_DisplayUpdater(g_smtc, &upd)) || !upd)
		return;

	upd->lpVtbl->ClearAll(upd);
	upd->lpVtbl->put_Type(upd, MediaPlaybackType_Music);

	if (SUCCEEDED(upd->lpVtbl->get_MusicProperties(upd, &music)) && music) {
		hs_title = make_hstring(title && *title ? title : L"LumiGTK");
		hs_artist = make_hstring(L"LumiGTK");
		if (hs_title)
			music->lpVtbl->put_Title(music, hs_title);
		if (hs_artist)
			music->lpVtbl->put_Artist(music, hs_artist);
		free_hstring(hs_title);
		free_hstring(hs_artist);
		music->lpVtbl->Release(music);
	}

	if (cover_path && *cover_path) {
		thumb = create_thumb_ref(cover_path);
		if (thumb) {
			upd->lpVtbl->put_Thumbnail(upd, thumb);
			thumb->lpVtbl->Release(thumb);
		}
	}
	upd->lpVtbl->Update(upd);
	upd->lpVtbl->Release(upd);
}
