/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * LUMIGTK Windows 原生入口：Win32 + Direct2D + DirectWrite + WIC + MFPlay。
 * Material Design 3 Expressive（Chrome Classic 全自绘风格）：
 * OKLCH Monet 5 级色调表面、正圆主按钮、全跑道胶囊控件、波浪进度条、
 * 径向波纹反馈、自绘 M3 播放模式浮层菜单，并保持标题栏聚焦失焦一致通透。
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_common.h"
#include "win_dialogs.h"
#include "win_draw.h"
#include "win_importer.h"
#include "win_messages.h"
#include "win_player.h"
#include "win_settings.h"

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE	33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND			2
#endif

#define MAIN_WND_CLASS		L"LumigtkMainWindow"
#define TIMER_TICK_ID		1
#define TIMER_TICK_MS		200
#define TIMER_ANIM_ID		2
#define TIMER_ANIM_MS		16
#define TITLEBAR_H		52.0f
#define ROW_H			42.0f
#define ROW_GAP			4.0f
#define MENU_ITEM_H		40.0f
#define MENU_PAD		8.0f
#define WP_MAX_DIM		2560
#define MAX_RIPPLES		4
#define RIPPLE_MS		320.0f

enum play_mode {
	MODE_SEQUENTIAL = 0,
	MODE_LOOP = 1,
	MODE_REPEAT_ONE = 2,
	MODE_SHUFFLE = 3,
};

enum ui_hit {
	HIT_NONE = 0,
	HIT_MENU_ITEM,
	HIT_MENU_BG,
	HIT_IMPORT,
	HIT_MIN,
	HIT_MAX,
	HIT_CLOSE,
	HIT_PREV,
	HIT_PLAY,
	HIT_NEXT,
	HIT_MODE,
	HIT_SETTINGS,
	HIT_SEEK,
	HIT_ROW,
};

struct track_entry {
	wchar_t	path[WIN_PATH_CAP];
	wchar_t	title[WIN_PATH_CAP];
};

struct wp_load_req {
	HWND		hwnd;
	uintptr_t	id;
	wchar_t		path[WIN_PATH_CAP];
};

struct ripple_wave {
	bool		active;
	D2D1_RECT_F	rc;
	float		radius;
	float		ox;
	float		oy;
	DWORD		start_ms;
	bool		on_primary;
};

struct app_state {
	HWND			hwnd;
	struct win_gfx		gfx;
	struct win_settings	cfg;
	struct win_palette	pal;
	ID2D1HwndRenderTarget	*rt;
	ID2D1SolidColorBrush	*br;
	ID2D1Bitmap		*wp_bmp;
	struct win_image_buf	wp_img;
	uintptr_t		wp_req_id;

	struct track_entry	*tracks;
	int			track_count;
	int			track_cap;
	wchar_t			playing[WIN_PATH_CAP];
	wchar_t			status[512];
	bool			importing;
	double			import_frac;
	wchar_t			import_text[128];

	float			scroll_y;
	float			max_scroll;
	bool			seek_dragging;
	double			seek_drag_frac;
	int64_t			last_pos;
	int64_t			last_dur;

	enum ui_hit		hover_kind;
	int			hover_idx;
	enum ui_hit		press_kind;
	int			press_idx;
	bool			tracking_leave;

	/* M3 自绘播放模式浮层菜单与动画状态 */
	bool			mode_menu_open;
	float			mode_menu_anim;
	float			wave_phase;
	float			wave_amp;
	bool			anim_timer_on;
	DWORD			last_anim_ms;
	struct ripple_wave	ripples[MAX_RIPPLES];

	/* 逻辑布局矩形（DIP） */
	float			win_w;
	float			win_h;
	D2D1_RECT_F		rc_titlebar;
	D2D1_RECT_F		rc_brand_icon;
	D2D1_RECT_F		rc_brand_text;
	D2D1_RECT_F		rc_import;
	D2D1_RECT_F		rc_min;
	D2D1_RECT_F		rc_max;
	D2D1_RECT_F		rc_close;
	D2D1_RECT_F		rc_list_panel;
	D2D1_RECT_F		rc_list_inner;
	D2D1_RECT_F		rc_bottom;
	D2D1_RECT_F		rc_title;
	D2D1_RECT_F		rc_time;
	D2D1_RECT_F		rc_seek;
	D2D1_RECT_F		rc_prev;
	D2D1_RECT_F		rc_play;
	D2D1_RECT_F		rc_next;
	D2D1_RECT_F		rc_mode;
	D2D1_RECT_F		rc_settings;
	D2D1_RECT_F		rc_prog;
	D2D1_RECT_F		rc_status;
	D2D1_RECT_F		rc_mode_menu;
};

static struct app_state g_app;

static const wchar_t *const mode_names[4] = {
	L"顺序播放", L"列表循环", L"单曲循环", L"随机播放",
};

static float dpi_scale(HWND hwnd)
{
	UINT dpi = GetDpiForWindow(hwnd);

	return dpi > 0 ? (float)dpi / 96.0f : 1.0f;
}

static bool has_active_ripples(void)
{
	int i;

	for (i = 0; i < MAX_RIPPLES; ++i) {
		if (g_app.ripples[i].active)
			return true;
	}
	return false;
}

static void sync_anim_timer(void)
{
	bool playing = win_player_is_playing();
	float target_menu = g_app.mode_menu_open ? 1.0f : 0.0f;
	bool need = playing || g_app.wave_amp > 0.05f ||
		    fabsf(g_app.mode_menu_anim - target_menu) > 0.01f ||
		    has_active_ripples();

	if (!g_app.hwnd)
		return;
	if (need && !g_app.anim_timer_on) {
		g_app.last_anim_ms = GetTickCount();
		SetTimer(g_app.hwnd, TIMER_ANIM_ID, TIMER_ANIM_MS, NULL);
		g_app.anim_timer_on = true;
	} else if (!need && g_app.anim_timer_on) {
		KillTimer(g_app.hwnd, TIMER_ANIM_ID);
		g_app.anim_timer_on = false;
	}
}

static void spawn_ripple(D2D1_RECT_F rc, float radius, float ox, float oy,
			 bool on_primary)
{
	int slot = 0;
	int i;

	for (i = 0; i < MAX_RIPPLES; ++i) {
		if (!g_app.ripples[i].active) {
			slot = i;
			break;
		}
		if (g_app.ripples[i].start_ms < g_app.ripples[slot].start_ms)
			slot = i;
	}
	g_app.ripples[slot].active = true;
	g_app.ripples[slot].rc = rc;
	g_app.ripples[slot].radius = radius;
	g_app.ripples[slot].ox = ox;
	g_app.ripples[slot].oy = oy;
	g_app.ripples[slot].start_ms = GetTickCount();
	g_app.ripples[slot].on_primary = on_primary;
	sync_anim_timer();
}

static void set_status(const wchar_t *msg)
{
	_snwprintf(g_app.status, 512, L"%ls", msg ? msg : L"");
	if (g_app.hwnd)
		InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void format_mmss(wchar_t *buf, size_t cap, int64_t ns)
{
	int64_t s = ns > 0 ? ns / 1000000000LL : 0;

	_snwprintf(buf, cap, L"%02d:%02d", (int)(s / 60), (int)(s % 60));
}

/* ---------- 曲库管理 ---------- */

static int cmp_tracks(const void *a, const void *b)
{
	const struct track_entry *ta = a;
	const struct track_entry *tb = b;

	return _wcsicmp(ta->path, tb->path);
}

static void add_track(const wchar_t *dir, const wchar_t *fname)
{
	struct track_entry *e;
	wchar_t *dot;

	if (g_app.track_count >= g_app.track_cap) {
		int ncap = g_app.track_cap ? g_app.track_cap * 2 : 64;
		struct track_entry *nt = realloc(g_app.tracks,
						 (size_t)ncap * sizeof(*nt));

		if (!nt)
			return;
		g_app.tracks = nt;
		g_app.track_cap = ncap;
	}
	e = &g_app.tracks[g_app.track_count++];
	_snwprintf(e->path, WIN_PATH_CAP, L"%ls\\%ls", dir, fname);
	_snwprintf(e->title, WIN_PATH_CAP, L"%ls", fname);
	dot = wcsrchr(e->title, L'.');
	if (dot)
		*dot = L'\0';
}

static void scan_library(void)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;

	g_app.track_count = 0;
	if (!win_audio_dir(dir, WIN_PATH_CAP))
		return;
	_snwprintf(pat, WIN_PATH_CAP, L"%ls\\*.flac", dir);
	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if ((fd.dwFileAttributes &
			     FILE_ATTRIBUTE_DIRECTORY) == 0)
				add_track(dir, fd.cFileName);
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	if (g_app.track_count > 1)
		qsort(g_app.tracks, (size_t)g_app.track_count,
		      sizeof(*g_app.tracks), cmp_tracks);
}

static int find_track(const wchar_t *path)
{
	int i;

	if (!path || !*path)
		return -1;
	for (i = 0; i < g_app.track_count; ++i) {
		if (_wcsicmp(g_app.tracks[i].path, path) == 0)
			return i;
	}
	return -1;
}

/* ---------- 异步壁纸解码与 GPU 位图上传 ---------- */

static void upload_wallpaper_bitmap(void)
{
	D2D1_SIZE_U sz;
	D2D1_BITMAP_PROPERTIES bp = { 0 };

	if (g_app.wp_bmp) {
		ID2D1Bitmap_Release(g_app.wp_bmp);
		g_app.wp_bmp = NULL;
	}
	if (!g_app.rt || !g_app.wp_img.pixels)
		return;
	sz.width = g_app.wp_img.width;
	sz.height = g_app.wp_img.height;
	bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	bp.dpiX = 96.0f;
	bp.dpiY = 96.0f;
	ID2D1HwndRenderTarget_CreateBitmap(g_app.rt, sz, g_app.wp_img.pixels,
					   g_app.wp_img.stride, &bp,
					   &g_app.wp_bmp);
}

static DWORD WINAPI wallpaper_worker(LPVOID arg)
{
	struct wp_load_req *req = arg;
	struct win_image_buf *img = calloc(1, sizeof(*img));
	HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

	if (img && win_decode_wallpaper(req->path, WP_MAX_DIM, img)) {
		if (!PostMessageW(req->hwnd, WM_APP_WALLPAPER_READY,
				  (WPARAM)req->id, (LPARAM)img)) {
			win_image_free(img);
			free(img);
		}
	} else {
		free(img);
	}
	if (SUCCEEDED(hr))
		CoUninitialize();
	free(req);
	return 0;
}

static void request_wallpaper_async(void)
{
	struct wp_load_req *req;
	HANDLE th;

	++g_app.wp_req_id;
	if (!g_app.cfg.wallpaper[0]) {
		win_image_free(&g_app.wp_img);
		if (g_app.wp_bmp) {
			ID2D1Bitmap_Release(g_app.wp_bmp);
			g_app.wp_bmp = NULL;
		}
		return;
	}
	req = calloc(1, sizeof(*req));
	if (!req)
		return;
	req->hwnd = g_app.hwnd;
	req->id = g_app.wp_req_id;
	_snwprintf(req->path, WIN_PATH_CAP, L"%ls", g_app.cfg.wallpaper);
	th = CreateThread(NULL, 0, wallpaper_worker, req, 0, NULL);
	if (th)
		CloseHandle(th);
	else
		free(req);
}

/* ---------- 播放控制 ---------- */

static int random_other(int from)
{
	int n = g_app.track_count;
	int r;

	if (n <= 1)
		return 0;
	do {
		r = rand() % n;
	} while (r == from);
	return r;
}

static int prev_track(int from)
{
	int n = g_app.track_count;

	if (n == 0)
		return -1;
	if (from < 0)
		from = 0;
	switch (g_app.cfg.play_mode) {
	case MODE_LOOP:
		return (from + n - 1) % n;
	case MODE_SHUFFLE:
		return random_other(from);
	default:
		return from > 0 ? from - 1 : 0;
	}
}

static int next_track(int from)
{
	int n = g_app.track_count;

	if (n == 0)
		return -1;
	switch (g_app.cfg.play_mode) {
	case MODE_LOOP:
		return (from + 1) % n;
	case MODE_SHUFFLE:
		return random_other(from);
	default:
		return from + 1 < n ? from + 1 : -1;
	}
}

static void play_track(int idx)
{
	if (idx < 0 || idx >= g_app.track_count)
		return;
	if (!win_player_open(g_app.tracks[idx].path)) {
		set_status(L"无法播放该文件");
		return;
	}
	_snwprintf(g_app.playing, WIN_PATH_CAP, L"%ls",
		   g_app.tracks[idx].path);
	g_app.last_pos = 0;
	g_app.last_dur = win_player_duration();
	set_status(L"正在播放");
	sync_anim_timer();
}

static void handle_eos(uintptr_t gen)
{
	int cur;
	int idx;

	if (!win_player_is_current_gen(gen))
		return;
	cur = find_track(g_app.playing);
	idx = g_app.cfg.play_mode == MODE_REPEAT_ONE ? cur : next_track(cur);
	if (idx < 0) {
		win_player_stop();
		set_status(L"播放结束");
		sync_anim_timer();
		return;
	}
	play_track(idx);
}

static void do_rename_track(int idx)
{
	wchar_t input[WIN_PATH_CAP] = { 0 };
	wchar_t clean[WIN_PATH_CAP] = { 0 };
	wchar_t dir[WIN_PATH_CAP] = { 0 };
	wchar_t new_path[WIN_PATH_CAP] = { 0 };
	const wchar_t *old_path;
	bool same_entry;
	bool was_playing;
	size_t len;

	if (idx < 0 || idx >= g_app.track_count)
		return;
	if (!win_open_rename_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				    g_app.tracks[idx].title,
				    input, WIN_PATH_CAP))
		return;

	len = wcslen(input);
	if (len > 5 && _wcsicmp(input + len - 5, L".flac") == 0)
		input[len - 5] = L'\0';
	win_sanitize_filename(input, clean, WIN_PATH_CAP);
	if (!clean[0]) {
		set_status(L"名称不能为空");
		return;
	}
	if (!win_audio_dir(dir, WIN_PATH_CAP))
		return;
	_snwprintf(new_path, WIN_PATH_CAP, L"%ls\\%ls.flac", dir, clean);
	old_path = g_app.tracks[idx].path;
	if (wcscmp(new_path, old_path) == 0)
		return;

	same_entry = _wcsicmp(new_path, old_path) == 0;
	if (!same_entry && win_file_exists(new_path)) {
		set_status(L"已存在同名歌曲");
		return;
	}
	was_playing = g_app.playing[0] &&
		      _wcsicmp(g_app.playing, old_path) == 0;
	if (was_playing) {
		/* 先停止播放释放文件句柄，避免 Windows 重命名冲突 */
		win_player_stop();
		g_app.playing[0] = L'\0';
		g_app.last_pos = 0;
		g_app.last_dur = -1;
		sync_anim_timer();
	}
	if (!MoveFileW(old_path, new_path)) {
		set_status(L"重命名失败");
		return;
	}
	scan_library();
	set_status(L"已重命名");
}

static void start_import_from_clipboard(void)
{
	HANDLE hdata;
	const wchar_t *clip;
	wchar_t *url = NULL;

	if (g_app.importing) {
		set_status(L"已有导入任务在进行中");
		return;
	}
	if (!OpenClipboard(g_app.hwnd)) {
		set_status(L"无法读取剪贴板");
		return;
	}
	hdata = GetClipboardData(CF_UNICODETEXT);
	if (hdata) {
		clip = GlobalLock(hdata);
		if (clip) {
			url = win_importer_extract_url(clip);
			GlobalUnlock(hdata);
		}
	}
	CloseClipboard();

	if (!url) {
		set_status(L"剪贴板中没有受支持的链接（B 站 / 抖音 / 快手）");
		return;
	}
	g_app.importing = true;
	g_app.import_frac = 0.0;
	_snwprintf(g_app.import_text, 128, L"正在解析链接");
	if (!win_importer_start(g_app.hwnd, url)) {
		g_app.importing = false;
		set_status(L"无法启动后台导入线程");
	} else {
		set_status(L"开始导入");
	}
	free(url);
}

/* ---------- 布局计算 ---------- */

static void compute_layout(float w, float h)
{
	float pad = 16.0f;
	float gap = 12.0f;
	float bottom_h = g_app.importing ? 186.0f : 158.0f;
	float cap_sz = 30.0f;
	float cap_gap = 6.0f;
	float cap_y = (TITLEBAR_H - cap_sz) * 0.5f;
	float imp_w = 88.0f;
	float imp_h = 34.0f;
	float y;
	float view_h;
	float content_h;
	float menu_w = 172.0f;
	float menu_h = MENU_ITEM_H * 4.0f + MENU_PAD * 2.0f;
	float menu_x;

	g_app.win_w = w;
	g_app.win_h = h;

	g_app.rc_titlebar = win_d2d_rect(0.0f, 0.0f, w, TITLEBAR_H);
	g_app.rc_brand_icon = win_d2d_rect(16.0f, (TITLEBAR_H - 28.0f) * 0.5f,
					   28.0f, 28.0f);
	g_app.rc_brand_text = win_d2d_rect(52.0f, 0.0f, 160.0f, TITLEBAR_H);

	/* 右上角 GM3 正圆窗口控制按钮 + 全跑道导入主按钮 */
	g_app.rc_close = win_d2d_rect(w - 14.0f - cap_sz, cap_y,
				      cap_sz, cap_sz);
	g_app.rc_max = win_d2d_rect(g_app.rc_close.left - cap_gap - cap_sz,
				    cap_y, cap_sz, cap_sz);
	g_app.rc_min = win_d2d_rect(g_app.rc_max.left - cap_gap - cap_sz,
				    cap_y, cap_sz, cap_sz);
	g_app.rc_import = win_d2d_rect(g_app.rc_min.left - 14.0f - imp_w,
				       (TITLEBAR_H - imp_h) * 0.5f,
				       imp_w, imp_h);

	/* 底部 M3 Expressive 播放卡片与上方曲库卡片 */
	g_app.rc_bottom = win_d2d_rect(pad, h - pad - bottom_h,
				       w - pad * 2.0f, bottom_h);
	g_app.rc_list_panel = win_d2d_rect(
		pad, TITLEBAR_H + pad * 0.75f, w - pad * 2.0f,
		g_app.rc_bottom.top - gap - (TITLEBAR_H + pad * 0.75f));
	g_app.rc_list_inner = win_d2d_rect(
		g_app.rc_list_panel.left + 10.0f,
		g_app.rc_list_panel.top + 10.0f,
		(g_app.rc_list_panel.right - g_app.rc_list_panel.left) - 20.0f,
		(g_app.rc_list_panel.bottom - g_app.rc_list_panel.top) - 20.0f);

	view_h = g_app.rc_list_inner.bottom - g_app.rc_list_inner.top;
	content_h = (float)g_app.track_count * (ROW_H + ROW_GAP);
	g_app.max_scroll = content_h > view_h ? content_h - view_h : 0.0f;
	if (g_app.scroll_y > g_app.max_scroll)
		g_app.scroll_y = g_app.max_scroll;
	if (g_app.scroll_y < 0.0f)
		g_app.scroll_y = 0.0f;

	/* 底部卡片内部排布 */
	y = g_app.rc_bottom.top + 14.0f;
	g_app.rc_time = win_d2d_rect(g_app.rc_bottom.right - 18.0f - 108.0f, y,
				     108.0f, 24.0f);
	g_app.rc_title = win_d2d_rect(
		g_app.rc_bottom.left + 18.0f, y,
		g_app.rc_time.left - (g_app.rc_bottom.left + 18.0f) - 10.0f,
		24.0f);
	y += 30.0f;
	g_app.rc_seek = win_d2d_rect(g_app.rc_bottom.left + 16.0f, y,
				     w - pad * 2.0f - 32.0f, 26.0f);
	y += 32.0f;

	/* 播放控制行：38x38 正圆上一首 / 44x44 正圆主播放 / 38x38 正圆下一首 */
	g_app.rc_prev = win_d2d_rect(g_app.rc_bottom.left + 18.0f, y + 3.0f,
				     38.0f, 38.0f);
	g_app.rc_play = win_d2d_rect(g_app.rc_prev.right + 10.0f, y,
				     44.0f, 44.0f);
	g_app.rc_next = win_d2d_rect(g_app.rc_play.right + 10.0f, y + 3.0f,
				     38.0f, 38.0f);
	g_app.rc_mode = win_d2d_rect(g_app.rc_next.right + 16.0f, y + 3.0f,
				     136.0f, 38.0f);
	g_app.rc_settings = win_d2d_rect(g_app.rc_bottom.right - 18.0f - 96.0f,
					 y + 3.0f, 96.0f, 38.0f);
	y += 52.0f;
	if (g_app.importing) {
		g_app.rc_prog = win_d2d_rect(g_app.rc_bottom.left + 18.0f, y,
					     w - pad * 2.0f - 36.0f, 22.0f);
		y += 28.0f;
	}
	g_app.rc_status = win_d2d_rect(g_app.rc_bottom.left + 18.0f, y,
				       w - pad * 2.0f - 36.0f, 20.0f);

	/* 播放模式浮层菜单向上展开在 rc_mode 正上方 */
	menu_x = g_app.rc_mode.left;
	if (menu_x + menu_w > w - pad)
		menu_x = w - pad - menu_w;
	if (menu_x < pad)
		menu_x = pad;
	g_app.rc_mode_menu = win_d2d_rect(menu_x,
					  g_app.rc_mode.top - 8.0f - menu_h,
					  menu_w, menu_h);
}

/* ---------- 渲染目标与 M3 绘制 ---------- */

static void discard_rt(void)
{
	if (g_app.wp_bmp) {
		ID2D1Bitmap_Release(g_app.wp_bmp);
		g_app.wp_bmp = NULL;
	}
	if (g_app.br) {
		ID2D1SolidColorBrush_Release(g_app.br);
		g_app.br = NULL;
	}
	if (g_app.rt) {
		ID2D1HwndRenderTarget_Release(g_app.rt);
		g_app.rt = NULL;
	}
}

static bool ensure_rt(void)
{
	RECT cr;
	D2D1_RENDER_TARGET_PROPERTIES rtp = { 0 };
	D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp = { 0 };
	D2D1_COLOR_F black = { 0.0f, 0.0f, 0.0f, 1.0f };
	UINT dpi;

	if (g_app.rt)
		return true;
	GetClientRect(g_app.hwnd, &cr);
	dpi = GetDpiForWindow(g_app.hwnd);
	rtp.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
	rtp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	rtp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	rtp.dpiX = (float)(dpi ? dpi : 96);
	rtp.dpiY = rtp.dpiX;
	hrtp.hwnd = g_app.hwnd;
	hrtp.pixelSize.width = (UINT32)(cr.right > 0 ? cr.right : 1);
	hrtp.pixelSize.height = (UINT32)(cr.bottom > 0 ? cr.bottom : 1);

	if (FAILED(ID2D1Factory_CreateHwndRenderTarget(g_app.gfx.d2d, &rtp,
						       &hrtp, &g_app.rt)))
		return false;
	if (FAILED(ID2D1HwndRenderTarget_CreateSolidColorBrush(
			g_app.rt, &black, NULL, &g_app.br))) {
		discard_rt();
		return false;
	}
	upload_wallpaper_bitmap();
	return true;
}

static void paint_ripples_for_rect(D2D1_RECT_F rc)
{
	DWORD now = GetTickCount();
	int i;

	for (i = 0; i < MAX_RIPPLES; ++i) {
		struct ripple_wave *rw = &g_app.ripples[i];
		float prog;

		if (!rw->active)
			continue;
		if (fabsf(rw->rc.left - rc.left) > 2.0f ||
		    fabsf(rw->rc.top - rc.top) > 2.0f)
			continue;
		prog = (float)(now - rw->start_ms) / RIPPLE_MS;
		if (prog >= 1.0f)
			continue;
		win_draw_clipped_ripple(
			g_app.rt, g_app.gfx.d2d, g_app.br, rc, rw->radius,
			rw->ox, rw->oy, prog,
			rw->on_primary ? g_app.pal.ripple_primary
				       : g_app.pal.ripple);
	}
}

static void paint_caption_circle(D2D1_RECT_F rc, enum ui_hit kind, int icon,
				 bool maxd)
{
	bool hov = g_app.hover_kind == kind;
	bool prs = g_app.press_kind == kind;
	D2D1_RECT_F dr = prs ? win_rect_scale(rc, 0.92f) : rc;
	D2D1_COLOR_F fg = g_app.pal.on_surface;

	if (kind == HIT_CLOSE && (hov || prs)) {
		win_draw_circle_fill(g_app.rt, g_app.br, dr, g_app.pal.error);
		fg = g_app.pal.on_error;
	} else if (prs) {
		win_draw_circle_fill(g_app.rt, g_app.br, dr,
				     g_app.pal.state_pressed);
	} else if (hov) {
		win_draw_circle_fill(g_app.rt, g_app.br, dr,
				     g_app.pal.state_hover);
	}
	win_draw_icon_win_btn(g_app.rt, &g_app.gfx, g_app.br, dr, icon, maxd,
			      fg);
}

static void paint_titlebar(void)
{
	bool maxd = IsZoomed(g_app.hwnd) != FALSE;
	bool imp_prs = g_app.press_kind == HIT_IMPORT;
	D2D1_RECT_F imp_rc = imp_prs ? win_rect_scale(g_app.rc_import, 0.97f)
				     : g_app.rc_import;
	D2D1_RECT_F imp_ic = win_d2d_rect(imp_rc.left + 12.0f, imp_rc.top,
					  18.0f, imp_rc.bottom - imp_rc.top);
	D2D1_RECT_F imp_tx = imp_rc;
	D2D1_COLOR_F line_col = g_app.pal.outline_variant;
	D2D1_POINT_2F l0 = { 0.0f, TITLEBAR_H - 0.5f };
	D2D1_POINT_2F l1 = { g_app.win_w, TITLEBAR_H - 0.5f };

	/* 聚焦与失焦始终使用同一半透明 Monet surface_container */
	ID2D1SolidColorBrush_SetColor(g_app.br, &g_app.pal.panel_titlebar);
	ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &g_app.rc_titlebar,
					    (ID2D1Brush *)g_app.br);
	line_col.a = 0.35f;
	ID2D1SolidColorBrush_SetColor(g_app.br, &line_col);
	ID2D1HwndRenderTarget_DrawLine(g_app.rt, l0, l1, (ID2D1Brush *)g_app.br,
				       1.0f, NULL);

	/* 左侧品牌圆标与句首大写标题 */
	win_draw_circle_fill(g_app.rt, g_app.br, g_app.rc_brand_icon,
			     g_app.pal.primary_container);
	win_draw_icon_note(g_app.rt, &g_app.gfx, g_app.br, g_app.rc_brand_icon,
			   g_app.pal.on_primary_container);
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_header, L"LumiGTK",
		      g_app.rc_brand_text, g_app.pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_LEADING);

	/* 右侧全跑道 M3 Filled 导入主按钮 */
	win_draw_pill_fill(g_app.rt, g_app.br, imp_rc, g_app.pal.primary);
	if (imp_prs)
		win_draw_pill_fill(g_app.rt, g_app.br, imp_rc,
				   g_app.pal.state_primary_press);
	else if (g_app.hover_kind == HIT_IMPORT)
		win_draw_pill_fill(g_app.rt, g_app.br, imp_rc,
				   g_app.pal.state_primary_hover);
	paint_ripples_for_rect(g_app.rc_import);
	win_draw_icon_import(g_app.rt, &g_app.gfx, g_app.br, imp_ic,
			     g_app.pal.on_primary);
	imp_tx.left += 24.0f;
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label, L"导入",
		      imp_tx, g_app.pal.on_primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	paint_caption_circle(g_app.rc_min, HIT_MIN, WIN_CAP_MIN, maxd);
	paint_caption_circle(g_app.rc_max, HIT_MAX, WIN_CAP_MAX, maxd);
	paint_caption_circle(g_app.rc_close, HIT_CLOSE, WIN_CAP_CLOSE, maxd);
}

static void paint_track_row(int i, int cur, float ry, float rw)
{
	D2D1_RECT_F rc = win_d2d_rect(g_app.rc_list_inner.left, ry, rw, ROW_H);
	D2D1_RECT_F trc = rc;
	D2D1_COLOR_F fg = g_app.pal.on_surface;
	IDWriteTextFormat *fmt = g_app.gfx.fmt_regular;

	if (i == cur) {
		D2D1_COLOR_F sel = g_app.pal.secondary_container;
		D2D1_RECT_F ic = win_d2d_rect(rc.left + 12.0f, rc.top,
					      20.0f, ROW_H);

		sel.a = 0.88f;
		win_draw_pill_fill(g_app.rt, g_app.br, rc, sel);
		fg = g_app.pal.on_secondary_container;
		fmt = g_app.gfx.fmt_label;
		win_draw_icon_note(g_app.rt, &g_app.gfx, g_app.br, ic, fg);
		trc.left += 38.0f;
	} else {
		if (g_app.press_kind == HIT_ROW && g_app.press_idx == i)
			win_draw_pill_fill(g_app.rt, g_app.br, rc,
					   g_app.pal.state_pressed);
		else if (g_app.hover_kind == HIT_ROW && g_app.hover_idx == i)
			win_draw_pill_fill(g_app.rt, g_app.br, rc,
					   g_app.pal.state_hover);
		trc.left += 16.0f;
	}
	paint_ripples_for_rect(rc);
	trc.right -= 16.0f;
	win_draw_text(g_app.rt, g_app.br, fmt, g_app.tracks[i].title, trc, fg,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
}

static void paint_track_list(void)
{
	int cur = find_track(g_app.playing);
	float y0 = g_app.rc_list_inner.top - g_app.scroll_y;
	float row_w = g_app.rc_list_inner.right - g_app.rc_list_inner.left;
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	int i;

	bdr.a = 0.42f;
	win_draw_round_fill(g_app.rt, g_app.br, g_app.rc_list_panel, 20.0f,
			    g_app.pal.panel_list);
	win_draw_round_stroke(g_app.rt, g_app.br, g_app.rc_list_panel, 20.0f,
			      1.0f, bdr);

	ID2D1HwndRenderTarget_PushAxisAlignedClip(
		g_app.rt, &g_app.rc_list_inner,
		D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

	if (g_app.track_count == 0) {
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_regular,
			      L"曲库为空：复制视频链接后点击右上角“导入”",
			      g_app.rc_list_inner,
			      g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}
	for (i = 0; i < g_app.track_count; ++i) {
		float ry = y0 + (float)i * (ROW_H + ROW_GAP);
		float rw = row_w - (g_app.max_scroll > 0.0f ? 10.0f : 0.0f);

		if (ry + ROW_H < g_app.rc_list_inner.top)
			continue;
		if (ry > g_app.rc_list_inner.bottom)
			break;
		paint_track_row(i, cur, ry, rw);
	}

	if (g_app.max_scroll > 0.0f) {
		float vh = g_app.rc_list_inner.bottom - g_app.rc_list_inner.top;
		float total = vh + g_app.max_scroll;
		float th = vh * (vh / total);
		float ty;
		D2D1_COLOR_F sb = g_app.pal.outline;

		if (th < 28.0f)
			th = 28.0f;
		ty = g_app.rc_list_inner.top +
		     (g_app.scroll_y / g_app.max_scroll) * (vh - th);
		sb.a = 0.45f;
		win_draw_round_fill(
			g_app.rt, g_app.br,
			win_d2d_rect(g_app.rc_list_inner.right - 4.0f, ty,
				     4.0f, th),
			2.0f, sb);
	}
	ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
}

static void paint_tonal_circle_btn(D2D1_RECT_F rc, enum ui_hit kind)
{
	bool hov = g_app.hover_kind == kind;
	bool prs = g_app.press_kind == kind;
	D2D1_RECT_F dr = prs ? win_rect_scale(rc, 0.93f) : rc;

	win_draw_circle_fill(g_app.rt, g_app.br, dr,
			     g_app.pal.secondary_container);
	if (prs)
		win_draw_circle_fill(g_app.rt, g_app.br, dr,
				     g_app.pal.state_pressed);
	else if (hov)
		win_draw_circle_fill(g_app.rt, g_app.br, dr,
				     g_app.pal.state_hover);
	paint_ripples_for_rect(rc);
}

static void paint_control_row(void)
{
	bool play_prs = g_app.press_kind == HIT_PLAY;
	bool mode_prs = g_app.press_kind == HIT_MODE;
	bool set_prs = g_app.press_kind == HIT_SETTINGS;
	D2D1_RECT_F play_rc = play_prs ? win_rect_scale(g_app.rc_play, 0.93f)
				       : g_app.rc_play;
	D2D1_RECT_F mode_rc = mode_prs ? win_rect_scale(g_app.rc_mode, 0.97f)
				       : g_app.rc_mode;
	D2D1_RECT_F set_rc = set_prs ? win_rect_scale(g_app.rc_settings, 0.97f)
				     : g_app.rc_settings;
	D2D1_COLOR_F mode_bg = g_app.mode_menu_open
			       ? g_app.pal.secondary_container
			       : g_app.pal.surface_highest;
	D2D1_COLOR_F mode_fg = g_app.mode_menu_open
			       ? g_app.pal.on_secondary_container
			       : g_app.pal.on_surface;
	D2D1_COLOR_F mode_bdr = g_app.mode_menu_open
				? g_app.pal.primary : g_app.pal.outline_variant;
	D2D1_RECT_F ic;
	D2D1_RECT_F tx;

	/* 上一首 / 主播放(正圆 Primary) / 下一首 */
	paint_tonal_circle_btn(g_app.rc_prev, HIT_PREV);
	win_draw_icon_prev(g_app.rt, g_app.gfx.d2d, g_app.br,
			   g_app.press_kind == HIT_PREV
			   ? win_rect_scale(g_app.rc_prev, 0.93f)
			   : g_app.rc_prev,
			   g_app.pal.on_secondary_container);

	win_draw_circle_fill(g_app.rt, g_app.br, play_rc, g_app.pal.primary);
	if (play_prs)
		win_draw_circle_fill(g_app.rt, g_app.br, play_rc,
				     g_app.pal.state_primary_press);
	else if (g_app.hover_kind == HIT_PLAY)
		win_draw_circle_fill(g_app.rt, g_app.br, play_rc,
				     g_app.pal.state_primary_hover);
	paint_ripples_for_rect(g_app.rc_play);
	if (win_player_is_playing())
		win_draw_icon_pause(g_app.rt, g_app.br, play_rc,
				    g_app.pal.on_primary);
	else
		win_draw_icon_play(g_app.rt, g_app.gfx.d2d, g_app.br, play_rc,
				   g_app.pal.on_primary);

	paint_tonal_circle_btn(g_app.rc_next, HIT_NEXT);
	win_draw_icon_next(g_app.rt, g_app.gfx.d2d, g_app.br,
			   g_app.press_kind == HIT_NEXT
			   ? win_rect_scale(g_app.rc_next, 0.93f)
			   : g_app.rc_next,
			   g_app.pal.on_secondary_container);

	/* 播放模式全跑道胶囊选择器（点击弹出自绘 M3 菜单） */
	mode_bg.a = g_app.mode_menu_open ? 0.95f : 0.78f;
	win_draw_pill_fill(g_app.rt, g_app.br, mode_rc, mode_bg);
	if (mode_prs)
		win_draw_pill_fill(g_app.rt, g_app.br, mode_rc,
				   g_app.pal.state_pressed);
	else if (g_app.hover_kind == HIT_MODE)
		win_draw_pill_fill(g_app.rt, g_app.br, mode_rc,
				   g_app.pal.state_hover);
	win_draw_pill_stroke(g_app.rt, g_app.br, mode_rc,
			     g_app.mode_menu_open ? 1.5f : 1.0f, mode_bdr);
	paint_ripples_for_rect(g_app.rc_mode);

	ic = win_d2d_rect(mode_rc.left + 12.0f, mode_rc.top, 18.0f, 38.0f);
	win_draw_icon_mode(g_app.rt, &g_app.gfx, g_app.br, ic,
			   g_app.cfg.play_mode & 3, mode_fg);
	tx = mode_rc;
	tx.left += 36.0f;
	tx.right -= 26.0f;
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label,
		      mode_names[g_app.cfg.play_mode & 3], tx, mode_fg,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
	ic = win_d2d_rect(mode_rc.right - 26.0f, mode_rc.top, 18.0f, 38.0f);
	win_draw_icon_chevron(g_app.rt, &g_app.gfx, g_app.br, ic, mode_fg,
			      g_app.mode_menu_open);

	/* 设置全跑道 Tonal 胶囊按钮 */
	win_draw_pill_fill(g_app.rt, g_app.br, set_rc,
			   g_app.pal.secondary_container);
	if (set_prs)
		win_draw_pill_fill(g_app.rt, g_app.br, set_rc,
				   g_app.pal.state_pressed);
	else if (g_app.hover_kind == HIT_SETTINGS)
		win_draw_pill_fill(g_app.rt, g_app.br, set_rc,
				   g_app.pal.state_hover);
	paint_ripples_for_rect(g_app.rc_settings);
	ic = win_d2d_rect(set_rc.left + 14.0f, set_rc.top, 18.0f, 38.0f);
	win_draw_icon_gear(g_app.rt, &g_app.gfx, g_app.br, ic,
			   g_app.pal.on_secondary_container);
	tx = set_rc;
	tx.left += 32.0f;
	tx.right -= 10.0f;
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label, L"设置", tx,
		      g_app.pal.on_secondary_container,
		      DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void paint_bottom_panel(void)
{
	int cur = find_track(g_app.playing);
	const wchar_t *now_title = cur >= 0 ? g_app.tracks[cur].title
					    : L"未播放";
	double frac = 0.0;
	int64_t show_pos = g_app.last_pos;
	wchar_t a[16], b[16], tbuf[40];
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	D2D1_RECT_F trc = g_app.rc_title;

	bdr.a = 0.45f;
	win_draw_round_fill(g_app.rt, g_app.br, g_app.rc_bottom, 24.0f,
			    g_app.pal.panel_bottom);
	win_draw_round_stroke(g_app.rt, g_app.br, g_app.rc_bottom, 24.0f,
			      1.0f, bdr);

	if (cur >= 0) {
		float cy = (trc.top + trc.bottom) * 0.5f;
		D2D1_RECT_F dot = win_d2d_rect(trc.left, cy - 4.0f,
					       8.0f, 8.0f);

		win_draw_circle_fill(g_app.rt, g_app.br, dot,
				     g_app.pal.primary);
		trc.left += 16.0f;
	}
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_title, now_title, trc,
		      g_app.pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);

	if (g_app.seek_dragging) {
		frac = g_app.seek_drag_frac;
		if (g_app.last_dur > 0)
			show_pos = (int64_t)(frac * (double)g_app.last_dur);
	} else if (g_app.last_dur > 0 && g_app.last_pos > 0) {
		frac = (double)g_app.last_pos / (double)g_app.last_dur;
	}
	format_mmss(a, 16, show_pos);
	format_mmss(b, 16, g_app.last_dur);
	_snwprintf(tbuf, 40, L"%ls / %ls", a, b);
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_mono, tbuf,
		      g_app.rc_time, g_app.pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_TRAILING);

	win_draw_wavy_scrubber(
		g_app.rt, &g_app.gfx, g_app.br, g_app.rc_seek, frac,
		g_app.wave_phase, g_app.wave_amp,
		g_app.hover_kind == HIT_SEEK || g_app.seek_dragging,
		&g_app.pal);

	paint_control_row();

	if (g_app.importing) {
		double pf = g_app.import_frac;
		D2D1_RECT_F pfill = g_app.rc_prog;

		if (pf < 0.0)
			pf = 0.0;
		if (pf > 1.0)
			pf = 1.0;
		pfill.right = pfill.left +
			      (float)pf * (pfill.right - pfill.left);
		win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_prog,
				   g_app.pal.surface_highest);
		if (pf > 0.02)
			win_draw_pill_fill(g_app.rt, g_app.br, pfill,
					   g_app.pal.primary_container);
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small,
			      g_app.import_text, g_app.rc_prog,
			      g_app.pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}

	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small, g_app.status,
		      g_app.rc_status, g_app.pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
}

static void paint_mode_menu(void)
{
	float t = g_app.mode_menu_anim;
	float ease;
	float full_h;
	float cur_h;
	D2D1_RECT_F mrc;
	D2D1_COLOR_F bg;
	D2D1_COLOR_F bdr;
	int i;

	if (t <= 0.01f)
		return;
	ease = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
	full_h = g_app.rc_mode_menu.bottom - g_app.rc_mode_menu.top;
	cur_h = full_h * (0.25f + 0.75f * ease);
	mrc = g_app.rc_mode_menu;
	mrc.top = mrc.bottom - cur_h;

	bg = g_app.pal.menu_bg;
	bg.a *= ease;
	bdr = g_app.pal.outline_variant;
	bdr.a *= ease;

	win_draw_soft_shadow(g_app.rt, g_app.br, mrc, 16.0f,
			     g_app.cfg.mode == WIN_THEME_DARK);
	win_draw_round_fill(g_app.rt, g_app.br, mrc, 16.0f, bg);
	win_draw_round_stroke(g_app.rt, g_app.br, mrc, 16.0f, 1.0f, bdr);

	ID2D1HwndRenderTarget_PushAxisAlignedClip(
		g_app.rt, &mrc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
	for (i = 0; i < 4; ++i) {
		float iy = g_app.rc_mode_menu.top + MENU_PAD +
			   (float)i * MENU_ITEM_H;
		D2D1_RECT_F irc = win_d2d_rect(
			mrc.left + MENU_PAD, iy + 2.0f,
			(mrc.right - mrc.left) - MENU_PAD * 2.0f,
			MENU_ITEM_H - 4.0f);
		bool sel = (g_app.cfg.play_mode & 3) == i;
		bool hov = g_app.hover_kind == HIT_MENU_ITEM &&
			   g_app.hover_idx == i;
		D2D1_COLOR_F fg = sel ? g_app.pal.on_secondary_container
				      : g_app.pal.on_surface;
		D2D1_COLOR_F ic_col = sel ? g_app.pal.on_secondary_container
					  : g_app.pal.on_surface_variant;
		D2D1_RECT_F ic = win_d2d_rect(irc.left + 10.0f, irc.top,
					      18.0f, irc.bottom - irc.top);
		D2D1_RECT_F tx = irc;

		if (sel) {
			D2D1_COLOR_F sbg = g_app.pal.secondary_container;

			sbg.a *= ease;
			win_draw_round_fill(g_app.rt, g_app.br, irc, 12.0f,
					    sbg);
		}
		if (hov) {
			D2D1_COLOR_F hbg = g_app.pal.state_hover;

			hbg.a *= ease;
			win_draw_round_fill(g_app.rt, g_app.br, irc, 12.0f,
					    hbg);
		}
		fg.a *= ease;
		ic_col.a *= ease;
		win_draw_icon_mode(g_app.rt, &g_app.gfx, g_app.br, ic, i,
				   ic_col);
		tx.left += 34.0f;
		tx.right -= 28.0f;
		win_draw_text(g_app.rt, g_app.br,
			      sel ? g_app.gfx.fmt_label : g_app.gfx.fmt_regular,
			      mode_names[i], tx, fg,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
		if (sel) {
			D2D1_RECT_F chk = win_d2d_rect(
				irc.right - 26.0f, irc.top, 18.0f,
				irc.bottom - irc.top);

			win_draw_icon_check(g_app.rt, &g_app.gfx, g_app.br,
					    chk, fg);
		}
	}
	ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
}

static void paint_main(void)
{
	RECT cr;
	float sc = dpi_scale(g_app.hwnd);
	HRESULT hr;

	if (!ensure_rt())
		return;
	GetClientRect(g_app.hwnd, &cr);
	compute_layout((float)cr.right / sc, (float)cr.bottom / sc);

	ID2D1HwndRenderTarget_BeginDraw(g_app.rt);
	ID2D1HwndRenderTarget_Clear(g_app.rt, &g_app.pal.surface);
	if (g_app.wp_bmp)
		win_draw_cover_bitmap(g_app.rt, g_app.wp_bmp,
				      g_app.wp_img.width, g_app.wp_img.height,
				      g_app.win_w, g_app.win_h);
	paint_titlebar();
	paint_track_list();
	paint_bottom_panel();
	paint_mode_menu();
	hr = ID2D1HwndRenderTarget_EndDraw(g_app.rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		discard_rt();
}

/* ---------- 命中测试与交互 ---------- */

static enum ui_hit hit_test(float x, float y, int *out_idx)
{
	if (out_idx)
		*out_idx = -1;
	/* 顶层浮层菜单优先命中，拦截底层控件交互 */
	if (g_app.mode_menu_open && win_pt_in_rect(x, y, g_app.rc_mode_menu)) {
		float ry = y - (g_app.rc_mode_menu.top + MENU_PAD);
		int idx = (int)floorf(ry / MENU_ITEM_H);

		if (idx >= 0 && idx < 4) {
			if (out_idx)
				*out_idx = idx;
			return HIT_MENU_ITEM;
		}
		return HIT_MENU_BG;
	}
	if (win_pt_in_circle(x, y, g_app.rc_close))
		return HIT_CLOSE;
	if (win_pt_in_circle(x, y, g_app.rc_max))
		return HIT_MAX;
	if (win_pt_in_circle(x, y, g_app.rc_min))
		return HIT_MIN;
	if (win_pt_in_rect(x, y, g_app.rc_import))
		return HIT_IMPORT;
	if (win_pt_in_circle(x, y, g_app.rc_play))
		return HIT_PLAY;
	if (win_pt_in_circle(x, y, g_app.rc_prev))
		return HIT_PREV;
	if (win_pt_in_circle(x, y, g_app.rc_next))
		return HIT_NEXT;
	if (win_pt_in_rect(x, y, g_app.rc_mode))
		return HIT_MODE;
	if (win_pt_in_rect(x, y, g_app.rc_settings))
		return HIT_SETTINGS;
	if (win_pt_in_rect(x, y, g_app.rc_seek))
		return HIT_SEEK;
	if (win_pt_in_rect(x, y, g_app.rc_list_inner)) {
		float ry = (y - g_app.rc_list_inner.top) + g_app.scroll_y;
		int idx = (int)(ry / (ROW_H + ROW_GAP));

		if (idx >= 0 && idx < g_app.track_count) {
			if (out_idx)
				*out_idx = idx;
			return HIT_ROW;
		}
	}
	return HIT_NONE;
}

static void on_settings_changed(bool wp_changed, void *ctx)
{
	(void)ctx;
	win_palette_compute(&g_app.cfg, &g_app.pal);
	win_settings_save(&g_app.cfg);
	if (wp_changed) {
		request_wallpaper_async();
		set_status(g_app.cfg.wallpaper[0]
			   ? L"已设置壁纸并提取 Monet 动态配色"
			   : L"已清除壁纸");
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static double seek_frac_from_x(float x)
{
	float x0 = g_app.rc_seek.left + 4.0f;
	float span = (g_app.rc_seek.right - 4.0f) - x0;
	double f = span > 0.0f ? (double)(x - x0) / span : 0.0;

	if (f < 0.0)
		f = 0.0;
	if (f > 1.0)
		f = 1.0;
	return f;
}

static void trigger_button_ripple(enum ui_hit h, int idx, float x, float y)
{
	switch (h) {
	case HIT_IMPORT:
		spawn_ripple(g_app.rc_import, 17.0f, x, y, true);
		break;
	case HIT_PLAY:
		spawn_ripple(g_app.rc_play, 22.0f, x, y, true);
		break;
	case HIT_PREV:
		spawn_ripple(g_app.rc_prev, 19.0f, x, y, false);
		break;
	case HIT_NEXT:
		spawn_ripple(g_app.rc_next, 19.0f, x, y, false);
		break;
	case HIT_MODE:
		spawn_ripple(g_app.rc_mode, 19.0f, x, y, false);
		break;
	case HIT_SETTINGS:
		spawn_ripple(g_app.rc_settings, 19.0f, x, y, false);
		break;
	case HIT_ROW:
		if (idx >= 0) {
			float ry = g_app.rc_list_inner.top - g_app.scroll_y +
				   (float)idx * (ROW_H + ROW_GAP);
			float rw = (g_app.rc_list_inner.right -
				    g_app.rc_list_inner.left) -
				   (g_app.max_scroll > 0.0f ? 10.0f : 0.0f);
			D2D1_RECT_F rrc = win_d2d_rect(
				g_app.rc_list_inner.left, ry, rw, ROW_H);

			spawn_ripple(rrc, ROW_H * 0.5f, x, y, false);
		}
		break;
	default:
		break;
	}
}

static void execute_hit_action(enum ui_hit h, int idx)
{
	switch (h) {
	case HIT_CLOSE:
		PostMessageW(g_app.hwnd, WM_CLOSE, 0, 0);
		return;
	case HIT_MAX:
		ShowWindow(g_app.hwnd,
			   IsZoomed(g_app.hwnd) ? SW_RESTORE : SW_MAXIMIZE);
		return;
	case HIT_MIN:
		ShowWindow(g_app.hwnd, SW_MINIMIZE);
		return;
	case HIT_IMPORT:
		start_import_from_clipboard();
		return;
	case HIT_PREV:
		play_track(prev_track(find_track(g_app.playing)));
		return;
	case HIT_PLAY:
		if (!g_app.playing[0]) {
			if (g_app.track_count > 0)
				play_track(0);
			else
				set_status(L"曲库为空，请先复制链接再导入");
		} else {
			win_player_toggle();
			sync_anim_timer();
			InvalidateRect(g_app.hwnd, NULL, FALSE);
		}
		return;
	case HIT_NEXT: {
		int nxt = next_track(find_track(g_app.playing));

		if (nxt < 0)
			set_status(L"已经是最后一首");
		else
			play_track(nxt);
		return;
	}
	case HIT_MODE:
		g_app.mode_menu_open = !g_app.mode_menu_open;
		sync_anim_timer();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_SETTINGS:
		win_settings_open(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  on_settings_changed, NULL);
		return;
	case HIT_ROW:
		play_track(idx);
		return;
	default:
		break;
	}
}

static void handle_lbutton_down(float x, float y)
{
	int idx = -1;
	enum ui_hit h = hit_test(x, y, &idx);

	if (g_app.mode_menu_open) {
		if (h == HIT_MENU_ITEM && idx >= 0 && idx < 4) {
			g_app.cfg.play_mode = idx;
			win_settings_save(&g_app.cfg);
			g_app.mode_menu_open = false;
			sync_anim_timer();
			InvalidateRect(g_app.hwnd, NULL, FALSE);
			return;
		}
		if (h == HIT_MENU_BG)
			return;
		g_app.mode_menu_open = false;
		sync_anim_timer();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		/* 点击外部仅收起浮层菜单，不误触底层控件 */
		if (h != HIT_MODE)
			return;
		return;
	}

	if (h == HIT_SEEK) {
		g_app.seek_dragging = true;
		g_app.seek_drag_frac = seek_frac_from_x(x);
		win_player_set_mute(true);
		SetCapture(g_app.hwnd);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	g_app.press_kind = h;
	g_app.press_idx = idx;
	trigger_button_ripple(h, idx, x, y);
	if (h != HIT_NONE) {
		SetCapture(g_app.hwnd);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	}
}

static void handle_lbutton_up(float x, float y)
{
	int idx = -1;
	enum ui_hit h;

	if (g_app.seek_dragging) {
		g_app.seek_dragging = false;
		ReleaseCapture();
		if (g_app.playing[0] && g_app.last_dur > 0) {
			int64_t target = (int64_t)(
				g_app.seek_drag_frac * (double)g_app.last_dur);

			win_player_seek(target);
			g_app.last_pos = target;
		}
		win_player_set_mute(false);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	if (g_app.press_kind == HIT_NONE)
		return;
	h = hit_test(x, y, &idx);
	ReleaseCapture();
	if (h == g_app.press_kind && (h != HIT_ROW || idx == g_app.press_idx))
		execute_hit_action(h, idx);
	g_app.press_kind = HIT_NONE;
	g_app.press_idx = -1;
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void step_animations(void)
{
	DWORD now = GetTickCount();
	float dt = (float)(now - g_app.last_anim_ms) / 1000.0f;
	bool playing = win_player_is_playing();
	float target_amp = playing ? 2.5f : 0.0f;
	float target_menu = g_app.mode_menu_open ? 1.0f : 0.0f;
	int i;

	g_app.last_anim_ms = now;
	if (dt < 0.0f || dt > 0.1f)
		dt = 0.016f;

	if (playing) {
		g_app.wave_phase += dt * 4.2f;
		if (g_app.wave_phase > 628.3f)
			g_app.wave_phase -= 628.3f;
	}
	g_app.wave_amp += (target_amp - g_app.wave_amp) * (dt * 12.0f);
	if (fabsf(target_amp - g_app.wave_amp) < 0.04f)
		g_app.wave_amp = target_amp;

	if (g_app.mode_menu_anim < target_menu) {
		g_app.mode_menu_anim += dt * 7.5f;
		if (g_app.mode_menu_anim > 1.0f)
			g_app.mode_menu_anim = 1.0f;
	} else if (g_app.mode_menu_anim > target_menu) {
		g_app.mode_menu_anim -= dt * 9.0f;
		if (g_app.mode_menu_anim < 0.0f)
			g_app.mode_menu_anim = 0.0f;
	}

	for (i = 0; i < MAX_RIPPLES; ++i) {
		if (g_app.ripples[i].active &&
		    (float)(now - g_app.ripples[i].start_ms) >= RIPPLE_MS)
			g_app.ripples[i].active = false;
	}

	InvalidateRect(g_app.hwnd, NULL, FALSE);
	sync_anim_timer();
}

static LRESULT handle_nchittest(HWND hwnd, LPARAM lp)
{
	POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
	RECT wr;
	float sc = dpi_scale(hwnd);
	float cx, cy;
	int border = (int)(6 * sc);

	GetWindowRect(hwnd, &wr);
	if (!IsZoomed(hwnd)) {
		bool left = pt.x < wr.left + border;
		bool right = pt.x >= wr.right - border;
		bool top = pt.y < wr.top + border;
		bool bottom = pt.y >= wr.bottom - border;

		if (top && left)
			return HTTOPLEFT;
		if (top && right)
			return HTTOPRIGHT;
		if (bottom && left)
			return HTBOTTOMLEFT;
		if (bottom && right)
			return HTBOTTOMRIGHT;
		if (left)
			return HTLEFT;
		if (right)
			return HTRIGHT;
		if (top)
			return HTTOP;
		if (bottom)
			return HTBOTTOM;
	}

	ScreenToClient(hwnd, &pt);
	cx = (float)pt.x / sc;
	cy = (float)pt.y / sc;
	if (cy < TITLEBAR_H) {
		if (win_pt_in_rect(cx, cy, g_app.rc_import) ||
		    win_pt_in_circle(cx, cy, g_app.rc_min) ||
		    win_pt_in_circle(cx, cy, g_app.rc_max) ||
		    win_pt_in_circle(cx, cy, g_app.rc_close))
			return HTCLIENT;
		return HTCAPTION;
	}
	return HTCLIENT;
}

static void handle_import_done(struct win_import_res *res)
{
	int idx;

	g_app.importing = false;
	set_status(res->message);
	if (res->ok) {
		scan_library();
		idx = find_track(res->audio_path);
		if (g_app.cfg.autoplay_import && idx >= 0)
			play_track(idx);
	}
	free(res);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
				      LPARAM lp)
{
	float sc;

	switch (msg) {
	case WM_NCCALCSIZE:
		if (wp == TRUE) {
			if (IsZoomed(hwnd)) {
				NCCALCSIZE_PARAMS *ncp =
					(NCCALCSIZE_PARAMS *)lp;
				int fx = GetSystemMetrics(SM_CXSIZEFRAME) +
					 GetSystemMetrics(SM_CXPADDEDBORDER);
				int fy = GetSystemMetrics(SM_CYSIZEFRAME) +
					 GetSystemMetrics(SM_CXPADDEDBORDER);

				ncp->rgrc[0].left += fx;
				ncp->rgrc[0].top += fy;
				ncp->rgrc[0].right -= fx;
				ncp->rgrc[0].bottom -= fy;
			}
			return 0;
		}
		break;
	case WM_NCHITTEST:
		return handle_nchittest(hwnd, lp);
	case WM_GETMINMAXINFO: {
		MINMAXINFO *mmi = (MINMAXINFO *)lp;

		sc = dpi_scale(hwnd);
		mmi->ptMinTrackSize.x = (LONG)(580 * sc);
		mmi->ptMinTrackSize.y = (LONG)(440 * sc);
		return 0;
	}
	case WM_DPICHANGED: {
		const RECT *nr = (const RECT *)lp;
		UINT dpi = HIWORD(wp);

		if (g_app.rt)
			ID2D1HwndRenderTarget_SetDpi(g_app.rt, (float)dpi,
						     (float)dpi);
		SetWindowPos(hwnd, NULL, nr->left, nr->top,
			     nr->right - nr->left, nr->bottom - nr->top,
			     SWP_NOZORDER | SWP_NOACTIVATE);
		return 0;
	}
	case WM_ACTIVATE:
		if (LOWORD(wp) == WA_INACTIVE && g_app.mode_menu_open) {
			g_app.mode_menu_open = false;
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_SIZE:
		if (g_app.rt && LOWORD(lp) > 0 && HIWORD(lp) > 0) {
			D2D1_SIZE_U sz = { LOWORD(lp), HIWORD(lp) };

			ID2D1HwndRenderTarget_Resize(g_app.rt, &sz);
		}
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT: {
		PAINTSTRUCT ps;

		BeginPaint(hwnd, &ps);
		paint_main();
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_MOUSEMOVE: {
		int idx = -1;
		enum ui_hit nh;
		float x, y;

		sc = dpi_scale(hwnd);
		x = (float)GET_X_LPARAM(lp) / sc;
		y = (float)GET_Y_LPARAM(lp) / sc;
		if (!g_app.tracking_leave) {
			TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE,
						hwnd, 0 };

			TrackMouseEvent(&tme);
			g_app.tracking_leave = true;
		}
		if (g_app.seek_dragging) {
			g_app.seek_drag_frac = seek_frac_from_x(x);
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		nh = hit_test(x, y, &idx);
		if (nh != g_app.hover_kind || idx != g_app.hover_idx) {
			g_app.hover_kind = nh;
			g_app.hover_idx = idx;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_MOUSELEAVE:
		g_app.tracking_leave = false;
		if (g_app.hover_kind != HIT_NONE) {
			g_app.hover_kind = HIT_NONE;
			g_app.hover_idx = -1;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_LBUTTONDOWN:
		sc = dpi_scale(hwnd);
		handle_lbutton_down((float)GET_X_LPARAM(lp) / sc,
				    (float)GET_Y_LPARAM(lp) / sc);
		return 0;
	case WM_LBUTTONUP:
		sc = dpi_scale(hwnd);
		handle_lbutton_up((float)GET_X_LPARAM(lp) / sc,
				  (float)GET_Y_LPARAM(lp) / sc);
		return 0;
	case WM_RBUTTONUP: {
		int idx = -1;

		if (g_app.mode_menu_open) {
			g_app.mode_menu_open = false;
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		sc = dpi_scale(hwnd);
		if (hit_test((float)GET_X_LPARAM(lp) / sc,
			     (float)GET_Y_LPARAM(lp) / sc, &idx) == HIT_ROW)
			do_rename_track(idx);
		return 0;
	}
	case WM_MOUSEWHEEL: {
		short delta = GET_WHEEL_DELTA_WPARAM(wp);

		if (g_app.mode_menu_open)
			return 0;
		g_app.scroll_y -= ((float)delta / 120.0f) * (ROW_H * 2.0f);
		if (g_app.scroll_y < 0.0f)
			g_app.scroll_y = 0.0f;
		if (g_app.scroll_y > g_app.max_scroll)
			g_app.scroll_y = g_app.max_scroll;
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	}
	case WM_KEYDOWN:
		if (wp == VK_ESCAPE && g_app.mode_menu_open) {
			g_app.mode_menu_open = false;
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (wp == VK_SPACE) {
			if (g_app.playing[0]) {
				win_player_toggle();
				sync_anim_timer();
				InvalidateRect(hwnd, NULL, FALSE);
			} else if (g_app.track_count > 0) {
				play_track(0);
			}
			return 0;
		}
		if (wp == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) {
			start_import_from_clipboard();
			return 0;
		}
		return 0;
	case WM_TIMER:
		if (wp == TIMER_ANIM_ID) {
			step_animations();
			return 0;
		}
		if (wp == TIMER_TICK_ID && g_app.playing[0]) {
			int64_t pos = win_player_position();
			int64_t dur = win_player_duration();

			if (dur > 0)
				g_app.last_dur = dur;
			if (pos >= 0 && !g_app.seek_dragging)
				g_app.last_pos = pos;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_APP_PLAYER_EOS:
		handle_eos((uintptr_t)wp);
		return 0;
	case WM_APP_IMPORT_PROGRESS: {
		struct win_import_prog *ev = (struct win_import_prog *)lp;

		if (ev) {
			g_app.import_frac = ev->fraction;
			_snwprintf(g_app.import_text, 128, L"%ls", ev->text);
			set_status(ev->text);
			free(ev);
		}
		return 0;
	}
	case WM_APP_IMPORT_DONE:
		if (lp)
			handle_import_done((struct win_import_res *)lp);
		return 0;
	case WM_APP_WALLPAPER_READY: {
		struct win_image_buf *img = (struct win_image_buf *)lp;

		if (img) {
			if ((uintptr_t)wp == g_app.wp_req_id) {
				win_image_free(&g_app.wp_img);
				g_app.wp_img = *img;
				upload_wallpaper_bitmap();
				InvalidateRect(hwnd, NULL, FALSE);
			} else {
				win_image_free(img);
			}
			free(img);
		}
		return 0;
	}
	case WM_DESTROY:
		KillTimer(hwnd, TIMER_TICK_ID);
		if (g_app.anim_timer_on)
			KillTimer(hwnd, TIMER_ANIM_ID);
		win_settings_close();
		discard_rt();
		PostQuitMessage(0);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool activate_existing_instance(void)
{
	HWND prev = FindWindowW(MAIN_WND_CLASS, NULL);

	if (!prev)
		return false;
	if (IsIconic(prev))
		ShowWindow(prev, SW_RESTORE);
	SetForegroundWindow(prev);
	return true;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
	HANDLE single_mtx;
	WNDCLASSEXW wc = { 0 };
	MARGINS margins = { 0, 0, 0, 1 };
	DWORD corner = DWMWCP_ROUND;
	float sc;
	int win_w;
	int win_h;
	int sx;
	int sy;
	MSG msg;

	(void)prev;
	(void)cmdline;

	SetProcessDpiAwarenessContext(
		DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

	single_mtx = CreateMutexW(NULL, FALSE, L"Local\\dev.lumigtk.app");
	if (single_mtx && GetLastError() == ERROR_ALREADY_EXISTS) {
		activate_existing_instance();
		CloseHandle(single_mtx);
		return 0;
	}

	srand((unsigned int)GetTickCount());
	if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
		if (single_mtx)
			CloseHandle(single_mtx);
		return 1;
	}
	if (!win_gfx_init(&g_app.gfx)) {
		CoUninitialize();
		if (single_mtx)
			CloseHandle(single_mtx);
		return 1;
	}

	win_settings_load(&g_app.cfg);
	win_palette_compute(&g_app.cfg, &g_app.pal);
	scan_library();
	_snwprintf(g_app.status, 512, L"%ls",
		   g_app.track_count == 0
		   ? L"曲库为空：复制视频链接后点击右上角“导入”"
		   : L"就绪");

	wc.cbSize = sizeof(wc);
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = main_wnd_proc;
	wc.hInstance = inst;
	wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
	wc.hIconSm = LoadIconW(inst, MAKEINTRESOURCEW(1));
	wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
	wc.lpszClassName = MAIN_WND_CLASS;
	RegisterClassExW(&wc);

	sc = (float)GetDpiForSystem() / 96.0f;
	win_w = (int)(960 * sc);
	win_h = (int)(680 * sc);
	sx = (GetSystemMetrics(SM_CXSCREEN) - win_w) / 2;
	sy = (GetSystemMetrics(SM_CYSCREEN) - win_h) / 2;

	g_app.hwnd = CreateWindowExW(
		0, MAIN_WND_CLASS, L"LumiGTK", WS_OVERLAPPEDWINDOW,
		sx, sy, win_w, win_h, NULL, NULL, inst, NULL);
	if (!g_app.hwnd) {
		win_gfx_shutdown(&g_app.gfx);
		CoUninitialize();
		if (single_mtx)
			CloseHandle(single_mtx);
		return 1;
	}

	DwmSetWindowAttribute(g_app.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE,
			      &corner, sizeof(corner));
	DwmExtendFrameIntoClientArea(g_app.hwnd, &margins);
	SetWindowPos(g_app.hwnd, NULL, 0, 0, 0, 0,
		     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
		     SWP_FRAMECHANGED);

	request_wallpaper_async();
	if (!win_player_init(g_app.hwnd))
		set_status(L"音频播放器初始化失败");

	ShowWindow(g_app.hwnd, show);
	UpdateWindow(g_app.hwnd);
	SetTimer(g_app.hwnd, TIMER_TICK_ID, TIMER_TICK_MS, NULL);

	while (GetMessageW(&msg, NULL, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}

	win_player_shutdown();
	win_image_free(&g_app.wp_img);
	free(g_app.tracks);
	win_gfx_shutdown(&g_app.gfx);
	CoUninitialize();
	if (single_mtx)
		CloseHandle(single_mtx);
	return (int)msg.wParam;
}
