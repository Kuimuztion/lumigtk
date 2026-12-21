/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * LUMIGTK Windows 原生入口（v2，对齐 Android 全功能）：
 * Win32 + Direct2D + DirectWrite + WIC + MFPlay。
 * Material Design 3 Expressive（Chrome Classic 全自绘风格）：
 * OKLCH Monet 5 级色调表面、正圆主按钮、全跑道胶囊控件、波浪进度条、
 * 径向波纹反馈、自绘 M3 播放模式/曲目操作浮层菜单、拖拽排序、
 * 纯随机无放回洗牌袋、多格式本地音频导入、播放倍速、睡眠定时、
 * 屏幕常亮、自定义 HSV 取色器、Cookies/缓存管理与 yt-dlp 在线更新。
 */
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "win_audio_opt.h"
#include "win_common.h"
#include "win_dialogs.h"
#include "win_draw.h"
#include "win_importer.h"
#include "win_messages.h"
#include "win_player.h"
#include "win_queue.h"
#include "win_settings.h"

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE	33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND			2
#endif

#define MAIN_WND_CLASS		L"LumigtkMainWindow"
#define SINGLE_MUTEX_NAME	L"Local\\dev.lumigtk.app"
#define TIMER_TICK_ID		1
#define TIMER_TICK_MS		200
#define TIMER_ANIM_ID		2
#define TIMER_ANIM_MS		16
#define TIMER_SLEEP_ID		3
#define TIMER_SLEEP_MS		1000
#define TITLEBAR_H		52.0f
#define ROW_H			44.0f
#define ROW_GAP			4.0f
#define ROW_MORE_SZ		30.0f
#define MENU_ITEM_H		40.0f
#define MENU_PAD		8.0f
#define TRACK_MENU_ITEMS	6
#define TRACK_MENU_W		196.0f
#define TRACK_MENU_ITEM_H	36.0f
#define TRACK_MENU_PAD		8.0f
#define DRAG_THRESHOLD_DIP	8.0f
#define WP_MAX_DIM		2560
#define MAX_RIPPLES		4
#define RIPPLE_MS		320.0f

enum ui_hit {
	HIT_NONE = 0,
	HIT_TRACK_MENU_ITEM,
	HIT_TRACK_MENU_BG,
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
	HIT_ROW_MORE,
	HIT_ROW,
};

struct track_entry {
	wchar_t		path[WIN_PATH_CAP];
	wchar_t		fname[WIN_PATH_CAP];
	wchar_t		title[WIN_PATH_CAP];
	uint64_t	size_bytes;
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
	struct win_queue_nav	queue;
	ID2D1HwndRenderTarget	*rt;
	ID2D1SolidColorBrush	*br;
	ID2D1Bitmap		*wp_bmp;
	struct win_image_buf	wp_img;
	uintptr_t		wp_req_id;

	struct track_entry	*tracks;
	int			track_count;
	int			track_cap;
	uint64_t		total_library_bytes;
	wchar_t			playing[WIN_PATH_CAP];
	wchar_t			status[512];
	bool			importing;
	double			import_frac;
	wchar_t			import_text[128];

	/* 睡眠定时、后台解析更新与曲库体积优化状态 */
	int			sleep_remaining_sec;
	int			sleep_selected_min;
	bool			updating_ytdl;
	bool			opt_retry_after_play;

	float			scroll_y;
	float			max_scroll;
	bool			seek_dragging;
	double			seek_drag_frac;
	int64_t			last_pos;
	int64_t			last_dur;

	/* 拖拽排序状态 */
	int			drag_cand_idx;
	float			drag_start_y;
	bool			drag_active;
	int			drag_target_idx;

	enum ui_hit		hover_kind;
	int			hover_idx;
	enum ui_hit		press_kind;
	int			press_idx;
	bool			tracking_leave;

	/* M3 自绘播放模式浮层菜单、曲目操作浮层菜单与动画状态 */
	bool			mode_menu_open;
	float			mode_menu_anim;
	bool			track_menu_open;
	int			track_menu_idx;
	D2D1_RECT_F		rc_track_menu;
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
	D2D1_RECT_F		rc_status_badge;
	D2D1_RECT_F		rc_mode_menu;
};

static struct app_state g_app;

static const wchar_t *const mode_names[4] = {
	L"顺序播放", L"列表循环", L"单曲循环", L"随机播放",
};

static const wchar_t *const track_menu_labels[TRACK_MENU_ITEMS] = {
	L"重命名曲目",
	L"导出音频文件",
	L"在资源管理器中定位",
	L"上移一位",
	L"下移一位",
	L"删除曲目",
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
	buf[cap - 1] = L'\0';
}

static void format_speed_label(wchar_t *buf, size_t cap, double speed)
{
	if (fabs(speed - 0.75) < 0.01)
		_snwprintf(buf, cap, L"0.75x");
	else if (fabs(speed - 1.25) < 0.01)
		_snwprintf(buf, cap, L"1.25x");
	else
		_snwprintf(buf, cap, L"%.1fx", speed);
	buf[cap - 1] = L'\0';
}

static void apply_keep_screen_on(bool keep_on)
{
	EXECUTION_STATE flags = ES_CONTINUOUS;

	if (keep_on)
		flags |= ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED;
	SetThreadExecutionState(flags);
}

static void build_settings_info(struct win_settings_info *info)
{
	wchar_t cpath[WIN_PATH_CAP];

	memset(info, 0, sizeof(*info));
	info->track_count = g_app.track_count;
	info->total_library_bytes = g_app.total_library_bytes;
	info->temp_cache_bytes = win_temp_cache_bytes();
	info->sleep_remaining_sec = g_app.sleep_remaining_sec;
	info->sleep_selected_min = g_app.sleep_selected_min;
	info->has_cookies = win_cookies_path(cpath, WIN_PATH_CAP);
	info->updating_ytdl = g_app.updating_ytdl;
}

static void refresh_settings_snapshot(void)
{
	struct win_settings_info info;

	build_settings_info(&info);
	win_settings_refresh(&info);
}

/* ---------- 曲库扫描、自定义排序与队列同步 ---------- */

static int cmp_tracks(const void *a, const void *b)
{
	const struct track_entry *ta = a;
	const struct track_entry *tb = b;

	return _wcsicmp(ta->fname, tb->fname);
}

static void sync_queue_tracks(void)
{
	const wchar_t **paths = NULL;
	int i;

	if (g_app.track_count > 0) {
		paths = malloc((size_t)g_app.track_count * sizeof(*paths));
		if (!paths)
			return;
		for (i = 0; i < g_app.track_count; ++i)
			paths[i] = g_app.tracks[i].path;
	}
	win_queue_set_tracks(&g_app.queue, paths, g_app.track_count);
	free(paths);
}

static void save_current_track_order(void)
{
	const wchar_t **names = NULL;
	int i;

	if (g_app.track_count > 0) {
		names = malloc((size_t)g_app.track_count * sizeof(*names));
		if (!names)
			return;
		for (i = 0; i < g_app.track_count; ++i)
			names[i] = g_app.tracks[i].fname;
	}
	win_track_order_save(names, g_app.track_count);
	free(names);
}

static void add_track(const wchar_t *dir, const wchar_t *fname,
		      uint64_t size_bytes)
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
	_snwprintf(e->fname, WIN_PATH_CAP, L"%ls", fname);
	_snwprintf(e->title, WIN_PATH_CAP, L"%ls", fname);
	dot = wcsrchr(e->title, L'.');
	if (dot)
		*dot = L'\0';
	e->size_bytes = size_bytes;
	g_app.total_library_bytes += size_bytes;
}

static void apply_saved_track_order(void)
{
	wchar_t **saved = NULL;
	int saved_count = 0;
	struct track_entry *ordered;
	bool *used;
	int out = 0;
	int i, j;

	if (g_app.track_count <= 1)
		return;
	win_track_order_load(&saved, &saved_count);
	if (saved_count <= 0) {
		win_track_order_free(saved, saved_count);
		return;
	}
	ordered = malloc((size_t)g_app.track_count * sizeof(*ordered));
	used = calloc((size_t)g_app.track_count, sizeof(*used));
	if (!ordered || !used) {
		free(ordered);
		free(used);
		win_track_order_free(saved, saved_count);
		return;
	}
	for (i = 0; i < saved_count; ++i) {
		for (j = 0; j < g_app.track_count; ++j) {
			if (!used[j] &&
			    _wcsicmp(g_app.tracks[j].fname, saved[i]) == 0) {
				ordered[out++] = g_app.tracks[j];
				used[j] = true;
				break;
			}
		}
	}
	for (j = 0; j < g_app.track_count; ++j) {
		if (!used[j])
			ordered[out++] = g_app.tracks[j];
	}
	memcpy(g_app.tracks, ordered,
	       (size_t)g_app.track_count * sizeof(*ordered));
	free(ordered);
	free(used);
	win_track_order_free(saved, saved_count);
}

static void scan_library(void)
{
	wchar_t dir[WIN_PATH_CAP];
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE h;

	g_app.track_count = 0;
	g_app.total_library_bytes = 0;
	if (!win_audio_dir(dir, WIN_PATH_CAP))
		return;
	_snwprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
	h = FindFirstFileW(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if ((fd.dwFileAttributes &
			     FILE_ATTRIBUTE_DIRECTORY) != 0)
				continue;
			if (!win_is_supported_audio(fd.cFileName))
				continue;
			add_track(dir, fd.cFileName,
				  ((uint64_t)fd.nFileSizeHigh << 32) |
				  (uint64_t)fd.nFileSizeLow);
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	if (g_app.track_count > 1) {
		qsort(g_app.tracks, (size_t)g_app.track_count,
		      sizeof(*g_app.tracks), cmp_tracks);
		apply_saved_track_order();
	}
	sync_queue_tracks();
	refresh_settings_snapshot();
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

/* ---------- 播放控制与曲目操作 ---------- */

static void maybe_start_optimization(void)
{
	if (g_app.cfg.optimize_audio)
		win_audio_opt_start_library(g_app.hwnd, g_app.playing);
}

static void clear_playback_state(void)
{
	g_app.playing[0] = L'\0';
	g_app.last_pos = 0;
	g_app.last_dur = -1;
	win_audio_opt_set_playing(NULL);
	win_queue_on_selected(&g_app.queue, NULL);
}

static void play_track(int idx)
{
	if (idx < 0 || idx >= g_app.track_count)
		return;
	if (!win_player_open(g_app.tracks[idx].path)) {
		clear_playback_state();
		set_status(L"无法播放该文件");
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	_snwprintf(g_app.playing, WIN_PATH_CAP, L"%ls",
		   g_app.tracks[idx].path);
	win_audio_opt_set_playing(g_app.playing);
	win_queue_on_selected(&g_app.queue, g_app.tracks[idx].path);
	g_app.last_pos = 0;
	g_app.last_dur = win_player_duration();
	set_status(L"正在播放");
	sync_anim_timer();
	if (g_app.opt_retry_after_play && !win_audio_opt_is_running()) {
		g_app.opt_retry_after_play = false;
		maybe_start_optimization();
	}
}

static void handle_eos(uintptr_t gen)
{
	int idx;

	if (!win_player_is_current_gen(gen))
		return;
	idx = win_queue_next(&g_app.queue, true);
	if (idx < 0) {
		win_player_stop();
		clear_playback_state();
		set_status(L"播放结束");
		sync_anim_timer();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		if (g_app.opt_retry_after_play && !win_audio_opt_is_running()) {
			g_app.opt_retry_after_play = false;
			maybe_start_optimization();
		}
		return;
	}
	play_track(idx);
}

static void handle_player_error(uintptr_t gen, HRESULT hr)
{
	wchar_t buf[128];

	if (!win_player_is_current_gen(gen))
		return;
	win_player_stop();
	clear_playback_state();
	_snwprintf(buf, 128, L"播放失败（错误 0x%08lX）",
		   (unsigned long)hr);
	buf[127] = L'\0';
	set_status(buf);
	sync_anim_timer();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_move_track(int from, int to)
{
	struct track_entry moved;
	int i;

	if (from < 0 || from >= g_app.track_count ||
	    to < 0 || to >= g_app.track_count || from == to)
		return;
	moved = g_app.tracks[from];
	if (from < to) {
		for (i = from; i < to; ++i)
			g_app.tracks[i] = g_app.tracks[i + 1];
	} else {
		for (i = from; i > to; --i)
			g_app.tracks[i] = g_app.tracks[i - 1];
	}
	g_app.tracks[to] = moved;
	save_current_track_order();
	sync_queue_tracks();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_rename_track(int idx)
{
	wchar_t input[WIN_PATH_CAP] = { 0 };
	wchar_t clean[WIN_PATH_CAP] = { 0 };
	wchar_t dir[WIN_PATH_CAP] = { 0 };
	wchar_t new_fname[WIN_PATH_CAP] = { 0 };
	wchar_t new_path[WIN_PATH_CAP] = { 0 };
	wchar_t old_path[WIN_PATH_CAP] = { 0 };
	wchar_t old_fname[WIN_PATH_CAP] = { 0 };
	wchar_t old_title[WIN_PATH_CAP] = { 0 };
	const wchar_t *ext_dot;
	wchar_t ext_buf[32] = L".flac";
	bool same_entry;
	bool was_playing;
	size_t in_len, ext_len;

	if (idx < 0 || idx >= g_app.track_count)
		return;
	/* 模态框期间后台导入可能刷新曲库，先保存目标路径与标题 */
	_snwprintf(old_path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	old_path[WIN_PATH_CAP - 1] = L'\0';
	_snwprintf(old_fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
	old_fname[WIN_PATH_CAP - 1] = L'\0';
	_snwprintf(old_title, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].title);
	old_title[WIN_PATH_CAP - 1] = L'\0';
	if (!win_open_rename_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				    old_title, input, WIN_PATH_CAP))
		return;
	idx = find_track(old_path);
	if (idx < 0)
		return;

	ext_dot = wcsrchr(old_fname, L'.');
	if (ext_dot && wcslen(ext_dot) < 30) {
		_snwprintf(ext_buf, 32, L"%ls", ext_dot);
		ext_buf[31] = L'\0';
	}

	in_len = wcslen(input);
	ext_len = wcslen(ext_buf);
	if (in_len > ext_len &&
	    _wcsicmp(input + in_len - ext_len, ext_buf) == 0)
		input[in_len - ext_len] = L'\0';

	win_sanitize_filename(input, clean, WIN_PATH_CAP);
	if (!clean[0]) {
		set_status(L"名称不能为空");
		return;
	}
	if (!win_audio_dir(dir, WIN_PATH_CAP))
		return;
	_snwprintf(new_fname, WIN_PATH_CAP, L"%ls%ls", clean, ext_buf);
	new_fname[WIN_PATH_CAP - 1] = L'\0';
	_snwprintf(new_path, WIN_PATH_CAP, L"%ls\\%ls", dir, new_fname);
	new_path[WIN_PATH_CAP - 1] = L'\0';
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
		win_audio_opt_set_playing(NULL);
		win_queue_on_selected(&g_app.queue, NULL);
		g_app.last_pos = 0;
		g_app.last_dur = -1;
		sync_anim_timer();
	}
	if (!MoveFileW(old_path, new_path)) {
		set_status(L"重命名失败");
		return;
	}
	/* 先原地更新文件名并持久化顺序，同步更新优化记录表 */
	_snwprintf(g_app.tracks[idx].fname, WIN_PATH_CAP, L"%ls", new_fname);
	g_app.tracks[idx].fname[WIN_PATH_CAP - 1] = L'\0';
	win_audio_opt_rename_record(old_fname, new_fname);
	save_current_track_order();
	scan_library();
	set_status(L"已重命名");
}

static void do_export_track(int idx)
{
	wchar_t src_path[WIN_PATH_CAP] = { 0 };
	wchar_t src_fname[WIN_PATH_CAP] = { 0 };
	wchar_t dst[WIN_PATH_CAP] = { 0 };

	if (idx < 0 || idx >= g_app.track_count)
		return;
	_snwprintf(src_path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	src_path[WIN_PATH_CAP - 1] = L'\0';
	_snwprintf(src_fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
	src_fname[WIN_PATH_CAP - 1] = L'\0';
	if (!win_pick_export_audio(g_app.hwnd, src_fname, dst, WIN_PATH_CAP))
		return;
	if (_wcsicmp(src_path, dst) == 0) {
		set_status(L"目标路径与原文件相同");
		return;
	}
	if (!CopyFileW(src_path, dst, FALSE)) {
		set_status(L"导出音频文件失败");
		return;
	}
	set_status(L"已导出音频文件");
}

static void do_reveal_track(int idx)
{
	wchar_t param[WIN_PATH_CAP + 32];

	if (idx < 0 || idx >= g_app.track_count)
		return;
	_snwprintf(param, WIN_PATH_CAP + 32, L"/select,\"%ls\"",
		   g_app.tracks[idx].path);
	param[WIN_PATH_CAP + 31] = L'\0';
	ShellExecuteW(g_app.hwnd, L"open", L"explorer.exe", param,
		      NULL, SW_SHOWNORMAL);
}

static void do_delete_track(int idx)
{
	bool was_playing;
	wchar_t path[WIN_PATH_CAP];
	wchar_t title[WIN_PATH_CAP];
	int i;

	if (idx < 0 || idx >= g_app.track_count)
		return;
	_snwprintf(path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	path[WIN_PATH_CAP - 1] = L'\0';
	_snwprintf(title, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].title);
	title[WIN_PATH_CAP - 1] = L'\0';
	if (!win_open_delete_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg, title))
		return;
	idx = find_track(path);
	if (idx < 0)
		return;

	was_playing = g_app.playing[0] &&
		      _wcsicmp(g_app.playing, path) == 0;
	if (was_playing) {
		win_player_stop();
		g_app.playing[0] = L'\0';
		win_audio_opt_set_playing(NULL);
		win_queue_on_selected(&g_app.queue, NULL);
		g_app.last_pos = 0;
		g_app.last_dur = -1;
		sync_anim_timer();
	}
	if (!DeleteFileW(path)) {
		set_status(L"删除失败：文件可能正被占用");
		return;
	}
	win_audio_opt_remove_record(g_app.tracks[idx].fname);
	for (i = idx; i + 1 < g_app.track_count; ++i)
		g_app.tracks[i] = g_app.tracks[i + 1];
	--g_app.track_count;
	save_current_track_order();
	scan_library();
	set_status(L"已删除曲目");
}

/* ---------- 在线链接与本地音频导入 ---------- */

static void start_import_url(const wchar_t *url)
{
	if (!url || !*url)
		return;
	if (g_app.importing) {
		set_status(L"已有导入任务在进行中");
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
}

static void do_import_local_audio(void)
{
	wchar_t src[WIN_PATH_CAP] = { 0 };
	wchar_t dir[WIN_PATH_CAP] = { 0 };
	wchar_t stem[WIN_PATH_CAP] = { 0 };
	wchar_t clean[WIN_PATH_CAP] = { 0 };
	wchar_t dst[WIN_PATH_CAP] = { 0 };
	const wchar_t *slash1;
	const wchar_t *slash2;
	const wchar_t *fname;
	const wchar_t *dot;
	const wchar_t *ext;
	size_t dir_len;
	int idx;

	if (!win_pick_local_audio(g_app.hwnd, src, WIN_PATH_CAP))
		return;
	slash1 = wcsrchr(src, L'\\');
	slash2 = wcsrchr(src, L'/');
	fname = src;
	if (slash1 && slash1 + 1 > fname)
		fname = slash1 + 1;
	if (slash2 && slash2 + 1 > fname)
		fname = slash2 + 1;
	if (!win_is_supported_audio(fname)) {
		set_status(L"不支持该音频格式");
		return;
	}
	if (!win_audio_dir(dir, WIN_PATH_CAP))
		return;
	/* 若所选音频已在曲库目录内，避免重复拷贝出冗余副本 */
	dir_len = wcslen(dir);
	if (_wcsnicmp(src, dir, dir_len) == 0 &&
	    (src[dir_len] == L'\\' || src[dir_len] == L'/')) {
		scan_library();
		idx = find_track(src);
		if (g_app.cfg.autoplay_import && idx >= 0)
			play_track(idx);
		set_status(L"该音频已在曲库中");
		maybe_start_optimization();
		return;
	}

	dot = wcsrchr(fname, L'.');
	ext = (dot && dot[1]) ? dot + 1 : L"flac";
	_snwprintf(stem, WIN_PATH_CAP, L"%.*ls",
		   (int)(dot ? (dot - fname) : (ptrdiff_t)wcslen(fname)),
		   fname);
	win_sanitize_filename(stem, clean, WIN_PATH_CAP);
	if (!clean[0])
		_snwprintf(clean, WIN_PATH_CAP, L"audio");

	win_unique_audio_path(dir, clean, ext, dst, WIN_PATH_CAP);
	if (!CopyFileW(src, dst, FALSE)) {
		set_status(L"导入本地音频失败");
		return;
	}
	scan_library();
	idx = find_track(dst);
	if (g_app.cfg.autoplay_import && idx >= 0)
		play_track(idx);
	set_status(L"已导入本地音频");
	maybe_start_optimization();
}

static void open_import_dialog_flow(void)
{
	wchar_t text[1024] = { 0 };
	bool pick_local = false;
	wchar_t *url;

	if (!win_open_import_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				    text, 1024, &pick_local)) {
		if (pick_local)
			do_import_local_audio();
		return;
	}
	url = win_importer_extract_url(text);
	if (!url) {
		set_status(L"未识别到受支持的链接（B 站 / 抖音 / 快手）");
		return;
	}
	start_import_url(url);
	free(url);
}

static void start_import_from_clipboard(bool fallback_dialog)
{
	HANDLE hdata;
	const wchar_t *clip;
	wchar_t *url = NULL;

	if (g_app.importing) {
		set_status(L"已有导入任务在进行中");
		return;
	}
	if (OpenClipboard(g_app.hwnd)) {
		hdata = GetClipboardData(CF_UNICODETEXT);
		if (hdata) {
			clip = GlobalLock(hdata);
			if (clip) {
				url = win_importer_extract_url(clip);
				GlobalUnlock(hdata);
			}
		}
		CloseClipboard();
	}
	if (!url) {
		if (fallback_dialog)
			open_import_dialog_flow();
		else
			set_status(L"剪贴板中没有受支持的链接（B 站 / 抖音 / 快手）");
		return;
	}
	start_import_url(url);
	free(url);
}

/* ---------- 设置窗口回调 ---------- */

static void on_settings_changed(bool wp_changed, bool persist, void *ctx)
{
	(void)ctx;
	win_palette_compute(&g_app.cfg, &g_app.pal);
	if (persist)
		win_settings_save(&g_app.cfg);
	if (wp_changed) {
		request_wallpaper_async();
		set_status(g_app.cfg.wallpaper[0]
			   ? L"已设置壁纸并提取 Monet 动态配色"
			   : L"已清除壁纸");
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void on_speed_changed(double speed, void *ctx)
{
	wchar_t sbuf[16];
	wchar_t buf[64];

	(void)ctx;
	g_app.cfg.playback_speed = speed;
	win_settings_save(&g_app.cfg);
	win_player_set_speed((float)speed);
	format_speed_label(sbuf, 16, speed);
	_snwprintf(buf, 64, L"播放倍速已设为 %ls", sbuf);
	buf[63] = L'\0';
	set_status(buf);
}

static void on_keep_screen_changed(bool keep_on, void *ctx)
{
	(void)ctx;
	g_app.cfg.keep_screen_on = keep_on;
	win_settings_save(&g_app.cfg);
	apply_keep_screen_on(keep_on);
	set_status(keep_on ? L"已开启保持屏幕常亮" : L"已关闭保持屏幕常亮");
}

static void on_sleep_timer_select(int minutes, void *ctx)
{
	wchar_t buf[64];

	(void)ctx;
	if (minutes <= 0) {
		g_app.sleep_remaining_sec = 0;
		g_app.sleep_selected_min = 0;
		KillTimer(g_app.hwnd, TIMER_SLEEP_ID);
		set_status(L"已关闭定时停止");
	} else {
		g_app.sleep_remaining_sec = minutes * 60;
		g_app.sleep_selected_min = minutes;
		SetTimer(g_app.hwnd, TIMER_SLEEP_ID, TIMER_SLEEP_MS, NULL);
		_snwprintf(buf, 64, L"已开启定时停止：%d 分钟", minutes);
		buf[63] = L'\0';
		set_status(buf);
	}
	refresh_settings_snapshot();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void on_import_local_cb(void *ctx)
{
	(void)ctx;
	do_import_local_audio();
}

static void on_clear_temp_cache_cb(void *ctx)
{
	uint64_t freed;
	wchar_t buf[96];

	(void)ctx;
	if (g_app.importing || win_audio_opt_is_running()) {
		set_status(L"导入或音频优化进行中，请稍后再清理缓存");
		return;
	}
	freed = win_clear_temp_cache();
	refresh_settings_snapshot();
	if (freed == 0) {
		set_status(L"当前无临时缓存可清理");
	} else if (freed >= 1024ULL * 1024ULL) {
		_snwprintf(buf, 96, L"已清理临时缓存 %.1f MB",
			   (double)freed / (1024.0 * 1024.0));
		set_status(buf);
	} else {
		_snwprintf(buf, 96, L"已清理临时缓存 %.1f KB",
			   (double)freed / 1024.0);
		set_status(buf);
	}
}

static void on_import_cookies_cb(void *ctx)
{
	wchar_t path[WIN_PATH_CAP] = { 0 };

	(void)ctx;
	if (!win_pick_cookies_file(g_app.hwnd, path, WIN_PATH_CAP))
		return;
	if (!win_import_cookies(path)) {
		set_status(L"导入 Cookies 失败（文件为空或无法读取）");
		return;
	}
	refresh_settings_snapshot();
	set_status(L"已导入 Cookies，在线解析将自动生效");
}

static void on_clear_cookies_cb(void *ctx)
{
	(void)ctx;
	win_clear_cookies();
	refresh_settings_snapshot();
	set_status(L"已清除 Cookies");
}

static void on_update_ytdl_cb(void *ctx)
{
	(void)ctx;
	if (g_app.updating_ytdl)
		return;
	g_app.updating_ytdl = true;
	refresh_settings_snapshot();
	if (!win_importer_update_ytdl(g_app.hwnd)) {
		g_app.updating_ytdl = false;
		refresh_settings_snapshot();
		set_status(L"无法启动解析组件更新线程");
		return;
	}
	set_status(L"正在后台更新 yt-dlp...");
}

static void open_settings_window(void)
{
	struct win_settings_info info;
	struct win_settings_callbacks cbs = { 0 };

	build_settings_info(&info);
	cbs.on_changed = on_settings_changed;
	cbs.on_speed_changed = on_speed_changed;
	cbs.on_keep_screen_changed = on_keep_screen_changed;
	cbs.on_sleep_timer_select = on_sleep_timer_select;
	cbs.on_import_local_audio = on_import_local_cb;
	cbs.on_clear_temp_cache = on_clear_temp_cache_cb;
	cbs.on_import_cookies = on_import_cookies_cb;
	cbs.on_clear_cookies = on_clear_cookies_cb;
	cbs.on_update_ytdl = on_update_ytdl_cb;
	win_settings_open(g_app.hwnd, &g_app.gfx, &g_app.cfg, &info, &cbs);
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

	g_app.rc_close = win_d2d_rect(w - 14.0f - cap_sz, cap_y,
				      cap_sz, cap_sz);
	g_app.rc_max = win_d2d_rect(g_app.rc_close.left - cap_gap - cap_sz,
				    cap_y, cap_sz, cap_sz);
	g_app.rc_min = win_d2d_rect(g_app.rc_max.left - cap_gap - cap_sz,
				    cap_y, cap_sz, cap_sz);
	g_app.rc_import = win_d2d_rect(g_app.rc_min.left - 14.0f - imp_w,
				       (TITLEBAR_H - imp_h) * 0.5f,
				       imp_w, imp_h);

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
	g_app.rc_status_badge = win_d2d_rect(
		g_app.rc_bottom.right - 18.0f - 170.0f, y, 170.0f, 20.0f);
	g_app.rc_status = win_d2d_rect(
		g_app.rc_bottom.left + 18.0f, y,
		(g_app.rc_status_badge.left - (g_app.rc_bottom.left + 18.0f)) -
		8.0f, 20.0f);

	menu_x = g_app.rc_mode.left;
	if (menu_x + menu_w > w - pad)
		menu_x = w - pad - menu_w;
	if (menu_x < pad)
		menu_x = pad;
	g_app.rc_mode_menu = win_d2d_rect(menu_x,
					  g_app.rc_mode.top - 8.0f - menu_h,
					  menu_w, menu_h);
}

static D2D1_RECT_F row_more_rect(float ry, float rw)
{
	float rx = g_app.rc_list_inner.left + rw - 8.0f - ROW_MORE_SZ;

	return win_d2d_rect(rx, ry + (ROW_H - ROW_MORE_SZ) * 0.5f,
			    ROW_MORE_SZ, ROW_MORE_SZ);
}

static void open_track_menu(int idx, float ax, float ay)
{
	float mh = TRACK_MENU_ITEMS * TRACK_MENU_ITEM_H + TRACK_MENU_PAD * 2.0f;
	float mx = ax;
	float my = ay;

	if (idx < 0 || idx >= g_app.track_count)
		return;
	if (mx + TRACK_MENU_W > g_app.win_w - 12.0f)
		mx = g_app.win_w - 12.0f - TRACK_MENU_W;
	if (mx < 12.0f)
		mx = 12.0f;
	if (my + mh > g_app.win_h - 12.0f)
		my = g_app.win_h - 12.0f - mh;
	if (my < TITLEBAR_H + 8.0f)
		my = TITLEBAR_H + 8.0f;

	g_app.mode_menu_open = false;
	g_app.track_menu_open = true;
	g_app.track_menu_idx = idx;
	g_app.rc_track_menu = win_d2d_rect(mx, my, TRACK_MENU_W, mh);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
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

	ID2D1SolidColorBrush_SetColor(g_app.br, &g_app.pal.panel_titlebar);
	ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &g_app.rc_titlebar,
					    (ID2D1Brush *)g_app.br);
	line_col.a = 0.35f;
	ID2D1SolidColorBrush_SetColor(g_app.br, &line_col);
	ID2D1HwndRenderTarget_DrawLine(g_app.rt, l0, l1, (ID2D1Brush *)g_app.br,
				       1.0f, NULL);

	win_draw_circle_fill(g_app.rt, g_app.br, g_app.rc_brand_icon,
			     g_app.pal.primary_container);
	win_draw_icon_note(g_app.rt, &g_app.gfx, g_app.br, g_app.rc_brand_icon,
			   g_app.pal.on_primary_container);
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_header, L"LumiGTK",
		      g_app.rc_brand_text, g_app.pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_LEADING);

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
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label,
		      g_app.importing ? L"取消" : L"导入",
		      imp_tx, g_app.pal.on_primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	paint_caption_circle(g_app.rc_min, HIT_MIN, WIN_CAP_MIN, maxd);
	paint_caption_circle(g_app.rc_max, HIT_MAX, WIN_CAP_MAX, maxd);
	paint_caption_circle(g_app.rc_close, HIT_CLOSE, WIN_CAP_CLOSE, maxd);
}

static void paint_track_row(int i, int cur, float ry, float rw)
{
	D2D1_RECT_F rc = win_d2d_rect(g_app.rc_list_inner.left, ry, rw, ROW_H);
	D2D1_RECT_F more_rc = row_more_rect(ry, rw);
	D2D1_RECT_F trc = rc;
	D2D1_COLOR_F fg = g_app.pal.on_surface;
	D2D1_COLOR_F more_fg = g_app.pal.on_surface_variant;
	IDWriteTextFormat *fmt = g_app.gfx.fmt_regular;
	bool dragging_me = g_app.drag_active && g_app.drag_cand_idx == i;
	bool more_hov = g_app.hover_kind == HIT_ROW_MORE &&
			g_app.hover_idx == i;
	bool row_hov = (g_app.hover_kind == HIT_ROW ||
			g_app.hover_kind == HIT_ROW_MORE) &&
		       g_app.hover_idx == i;

	if (dragging_me) {
		D2D1_COLOR_F dbg = g_app.pal.primary_container;

		dbg.a = 0.72f;
		win_draw_pill_fill(g_app.rt, g_app.br, rc, dbg);
		fg = g_app.pal.on_primary_container;
		more_fg = fg;
		fmt = g_app.gfx.fmt_label;
		trc.left += 16.0f;
	} else if (i == cur) {
		D2D1_COLOR_F sel = g_app.pal.secondary_container;
		D2D1_RECT_F ic = win_d2d_rect(rc.left + 12.0f, rc.top,
					      20.0f, ROW_H);

		sel.a = 0.88f;
		win_draw_pill_fill(g_app.rt, g_app.br, rc, sel);
		fg = g_app.pal.on_secondary_container;
		more_fg = fg;
		fmt = g_app.gfx.fmt_label;
		win_draw_icon_note(g_app.rt, &g_app.gfx, g_app.br, ic, fg);
		trc.left += 38.0f;
	} else {
		if (g_app.press_kind == HIT_ROW && g_app.press_idx == i)
			win_draw_pill_fill(g_app.rt, g_app.br, rc,
					   g_app.pal.state_pressed);
		else if (row_hov)
			win_draw_pill_fill(g_app.rt, g_app.br, rc,
					   g_app.pal.state_hover);
		trc.left += 16.0f;
	}
	paint_ripples_for_rect(rc);
	trc.right = more_rc.left - 8.0f;
	win_draw_text(g_app.rt, g_app.br, fmt, g_app.tracks[i].title, trc, fg,
		      DWRITE_TEXT_ALIGNMENT_LEADING);

	/* 行尾三点更多按钮（悬停、当前播放或已打开该行菜单时更醒目） */
	if (more_hov)
		win_draw_circle_fill(g_app.rt, g_app.br, more_rc,
				     g_app.pal.state_pressed);
	else if (g_app.track_menu_open && g_app.track_menu_idx == i)
		win_draw_circle_fill(g_app.rt, g_app.br, more_rc,
				     g_app.pal.state_hover);
	if (!row_hov && i != cur &&
	    !(g_app.track_menu_open && g_app.track_menu_idx == i))
		more_fg.a = 0.55f;
	win_draw_icon_more(g_app.rt, g_app.br, more_rc, more_fg);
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
			      L"曲库为空：点击右上角“导入”粘贴链接或导入本地音频",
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

	/* 拖拽排序目标插入线 */
	if (g_app.drag_active && g_app.drag_target_idx >= 0 &&
	    g_app.drag_target_idx != g_app.drag_cand_idx) {
		float rw = row_w - (g_app.max_scroll > 0.0f ? 10.0f : 0.0f);
		float line_y = y0 + (float)g_app.drag_target_idx *
			       (ROW_H + ROW_GAP) - ROW_GAP * 0.5f;
		D2D1_POINT_2F p0 = { g_app.rc_list_inner.left + 8.0f, line_y };
		D2D1_POINT_2F p1 = { g_app.rc_list_inner.left + rw - 8.0f,
				     line_y };

		if (g_app.drag_target_idx > g_app.drag_cand_idx)
			line_y += ROW_H + ROW_GAP;
		p0.y = line_y;
		p1.y = line_y;
		ID2D1SolidColorBrush_SetColor(g_app.br, &g_app.pal.primary);
		ID2D1HwndRenderTarget_DrawLine(
			g_app.rt, p0, p1, (ID2D1Brush *)g_app.br, 2.6f,
			g_app.gfx.stroke_round);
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
	wchar_t badge[64] = { 0 };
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

	/* 右下角显示倍速 / 睡眠定时实时状态徽标 */
	if (fabs(g_app.cfg.playback_speed - 1.0) > 0.01 &&
	    g_app.sleep_remaining_sec > 0) {
		wchar_t sbuf[16];

		format_speed_label(sbuf, 16, g_app.cfg.playback_speed);
		_snwprintf(badge, 64, L"%ls · 定时 %02d:%02d", sbuf,
			   g_app.sleep_remaining_sec / 60,
			   g_app.sleep_remaining_sec % 60);
	} else if (g_app.sleep_remaining_sec > 0) {
		_snwprintf(badge, 64, L"定时 %02d:%02d",
			   g_app.sleep_remaining_sec / 60,
			   g_app.sleep_remaining_sec % 60);
	} else if (fabs(g_app.cfg.playback_speed - 1.0) > 0.01) {
		wchar_t sbuf[16];

		format_speed_label(sbuf, 16, g_app.cfg.playback_speed);
		_snwprintf(badge, 64, L"倍速 %ls", sbuf);
	}
	badge[63] = L'\0';
	if (badge[0])
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small, badge,
			      g_app.rc_status_badge, g_app.pal.primary,
			      DWRITE_TEXT_ALIGNMENT_TRAILING);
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

static bool track_menu_item_enabled(int item)
{
	if (item == 3)
		return g_app.track_menu_idx > 0;
	if (item == 4)
		return g_app.track_menu_idx >= 0 &&
		       g_app.track_menu_idx + 1 < g_app.track_count;
	return true;
}

static void paint_track_menu(void)
{
	D2D1_RECT_F mrc = g_app.rc_track_menu;
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	int i;

	if (!g_app.track_menu_open)
		return;
	win_draw_soft_shadow(g_app.rt, g_app.br, mrc, 16.0f,
			     g_app.cfg.mode == WIN_THEME_DARK);
	win_draw_round_fill(g_app.rt, g_app.br, mrc, 16.0f, g_app.pal.menu_bg);
	win_draw_round_stroke(g_app.rt, g_app.br, mrc, 16.0f, 1.0f, bdr);

	for (i = 0; i < TRACK_MENU_ITEMS; ++i) {
		float iy = mrc.top + TRACK_MENU_PAD +
			   (float)i * TRACK_MENU_ITEM_H;
		D2D1_RECT_F irc = win_d2d_rect(
			mrc.left + TRACK_MENU_PAD, iy + 2.0f,
			(mrc.right - mrc.left) - TRACK_MENU_PAD * 2.0f,
			TRACK_MENU_ITEM_H - 4.0f);
		bool en = track_menu_item_enabled(i);
		bool hov = en && g_app.hover_kind == HIT_TRACK_MENU_ITEM &&
			   g_app.hover_idx == i;
		D2D1_COLOR_F fg = (i == 5) ? g_app.pal.error
					   : g_app.pal.on_surface;
		D2D1_RECT_F tx = irc;

		if (!en)
			fg.a = 0.38f;
		if (hov)
			win_draw_round_fill(g_app.rt, g_app.br, irc, 10.0f,
					    g_app.pal.state_hover);
		tx.left += 12.0f;
		tx.right -= 12.0f;
		win_draw_text(g_app.rt, g_app.br,
			      i == 5 ? g_app.gfx.fmt_label
				     : g_app.gfx.fmt_regular,
			      track_menu_labels[i], tx, fg,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
	}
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
	paint_track_menu();
	hr = ID2D1HwndRenderTarget_EndDraw(g_app.rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		discard_rt();
}

/* ---------- 命中测试与交互 ---------- */

static enum ui_hit hit_test(float x, float y, int *out_idx)
{
	if (out_idx)
		*out_idx = -1;
	/* 顶层曲目操作菜单与播放模式菜单优先命中 */
	if (g_app.track_menu_open &&
	    win_pt_in_rect(x, y, g_app.rc_track_menu)) {
		float ry = y - (g_app.rc_track_menu.top + TRACK_MENU_PAD);
		int idx = (int)floorf(ry / TRACK_MENU_ITEM_H);

		if (idx >= 0 && idx < TRACK_MENU_ITEMS) {
			if (out_idx)
				*out_idx = idx;
			return HIT_TRACK_MENU_ITEM;
		}
		return HIT_TRACK_MENU_BG;
	}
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
			float row_y = g_app.rc_list_inner.top - g_app.scroll_y +
				      (float)idx * (ROW_H + ROW_GAP);
			float rw = (g_app.rc_list_inner.right -
				    g_app.rc_list_inner.left) -
				   (g_app.max_scroll > 0.0f ? 10.0f : 0.0f);
			D2D1_RECT_F mrc = row_more_rect(row_y, rw);

			if (out_idx)
				*out_idx = idx;
			if (win_pt_in_circle(x, y, mrc))
				return HIT_ROW_MORE;
			return HIT_ROW;
		}
	}
	return HIT_NONE;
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

static void execute_track_menu_action(int item)
{
	int target = g_app.track_menu_idx;

	g_app.track_menu_open = false;
	InvalidateRect(g_app.hwnd, NULL, FALSE);
	if (target < 0 || target >= g_app.track_count)
		return;
	switch (item) {
	case 0:
		do_rename_track(target);
		break;
	case 1:
		do_export_track(target);
		break;
	case 2:
		do_reveal_track(target);
		break;
	case 3:
		if (target > 0) {
			do_move_track(target, target - 1);
			set_status(L"已上移曲目");
		}
		break;
	case 4:
		if (target + 1 < g_app.track_count) {
			do_move_track(target, target + 1);
			set_status(L"已下移曲目");
		}
		break;
	case 5:
		do_delete_track(target);
		break;
	default:
		break;
	}
}

static void execute_hit_action(enum ui_hit h, int idx, float x, float y)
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
		if (g_app.importing) {
			win_importer_cancel();
			set_status(L"正在取消导入…");
			return;
		}
		start_import_from_clipboard(true);
		return;
	case HIT_PREV: {
		int prv = win_queue_prev(&g_app.queue);

		if (prv >= 0)
			play_track(prv);
		return;
	}
	case HIT_PLAY:
		if (!g_app.playing[0]) {
			if (g_app.track_count > 0)
				play_track(0);
			else
				set_status(L"曲库为空，请先点击右上角“导入”");
		} else {
			win_player_toggle();
			set_status(win_player_is_playing() ? L"正在播放" : L"已暂停");
			sync_anim_timer();
			InvalidateRect(g_app.hwnd, NULL, FALSE);
		}
		return;
	case HIT_NEXT: {
		int nxt = win_queue_next(&g_app.queue, false);

		if (nxt < 0)
			set_status(L"已经是最后一首");
		else
			play_track(nxt);
		return;
	}
	case HIT_MODE:
		g_app.track_menu_open = false;
		g_app.mode_menu_open = !g_app.mode_menu_open;
		sync_anim_timer();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_SETTINGS:
		open_settings_window();
		return;
	case HIT_ROW_MORE:
		open_track_menu(idx, x - TRACK_MENU_W + 20.0f, y + 8.0f);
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

	if (g_app.track_menu_open) {
		if (h == HIT_TRACK_MENU_ITEM && idx >= 0 &&
		    idx < TRACK_MENU_ITEMS) {
			if (track_menu_item_enabled(idx))
				execute_track_menu_action(idx);
			return;
		}
		if (h == HIT_TRACK_MENU_BG)
			return;
		g_app.track_menu_open = false;
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	if (g_app.mode_menu_open) {
		if (h == HIT_MENU_ITEM && idx >= 0 && idx < 4) {
			g_app.cfg.play_mode = idx;
			win_queue_set_mode(&g_app.queue,
					   (enum win_play_mode)idx);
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
	g_app.drag_cand_idx = (h == HIT_ROW) ? idx : -1;
	g_app.drag_start_y = y;
	g_app.drag_active = false;
	g_app.drag_target_idx = idx;

	trigger_button_ripple(h, idx, x, y);
	if (h != HIT_NONE) {
		SetCapture(g_app.hwnd);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	}
}

static void handle_lbutton_up(float x, float y)
{
	bool was_drag;
	int drag_from;
	int drag_to;
	enum ui_hit pressed;
	int pressed_idx;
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
	/*
	 * ReleaseCapture() 会同步派发 WM_CAPTURECHANGED 并清空按下/拖拽状态，
	 * 必须先快照并复位状态再释放捕获，否则后续命中判断全部失效。
	 */
	was_drag = g_app.drag_active;
	drag_from = g_app.drag_cand_idx;
	drag_to = g_app.drag_target_idx;
	pressed = g_app.press_kind;
	pressed_idx = g_app.press_idx;
	g_app.drag_active = false;
	g_app.drag_cand_idx = -1;
	g_app.press_kind = HIT_NONE;
	g_app.press_idx = -1;
	ReleaseCapture();

	if (was_drag) {
		if (drag_from >= 0 && drag_to >= 0 && drag_from != drag_to) {
			do_move_track(drag_from, drag_to);
			set_status(L"已调整曲目顺序");
		}
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	h = hit_test(x, y, &idx);
	if (h == pressed &&
	    ((h != HIT_ROW && h != HIT_ROW_MORE) || idx == pressed_idx))
		execute_hit_action(h, idx, x, y);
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
	if (!res->ok) {
		if (wcscmp(res->message, L"已取消导入") != 0)
			MessageBoxW(g_app.hwnd, res->message, L"导入失败",
				    MB_OK | MB_ICONWARNING);
		free(res);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	scan_library();
	idx = find_track(res->audio_path);
	if (g_app.cfg.autoplay_import && idx >= 0)
		play_track(idx);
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
		if (LOWORD(wp) == WA_INACTIVE &&
		    (g_app.mode_menu_open || g_app.track_menu_open)) {
			g_app.mode_menu_open = false;
			g_app.track_menu_open = false;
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
		if (g_app.press_kind == HIT_ROW && g_app.drag_cand_idx >= 0 &&
		    g_app.track_count > 1) {
			if (!g_app.drag_active &&
			    fabsf(y - g_app.drag_start_y) >= DRAG_THRESHOLD_DIP)
				g_app.drag_active = true;
			if (g_app.drag_active) {
				float ry = (y - g_app.rc_list_inner.top) +
					   g_app.scroll_y;
				int ti = (int)(ry / (ROW_H + ROW_GAP));

				if (ti < 0)
					ti = 0;
				if (ti >= g_app.track_count)
					ti = g_app.track_count - 1;
				g_app.drag_target_idx = ti;
				if (y < g_app.rc_list_inner.top + 24.0f &&
				    g_app.scroll_y > 0.0f) {
					g_app.scroll_y -= 10.0f;
					if (g_app.scroll_y < 0.0f)
						g_app.scroll_y = 0.0f;
				} else if (y > g_app.rc_list_inner.bottom -
					       24.0f &&
					   g_app.scroll_y < g_app.max_scroll) {
					g_app.scroll_y += 10.0f;
					if (g_app.scroll_y > g_app.max_scroll)
						g_app.scroll_y =
							g_app.max_scroll;
				}
				InvalidateRect(hwnd, NULL, FALSE);
				return 0;
			}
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
	case WM_CAPTURECHANGED:
		/* 意外失去鼠标捕获时安全复位拖动状态与静音，防止永久静音 */
		if (g_app.seek_dragging) {
			g_app.seek_dragging = false;
			win_player_set_mute(false);
		}
		if (g_app.drag_active || g_app.press_kind != HIT_NONE) {
			g_app.drag_active = false;
			g_app.drag_cand_idx = -1;
			g_app.press_kind = HIT_NONE;
			g_app.press_idx = -1;
		}
		InvalidateRect(hwnd, NULL, FALSE);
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
		float x, y;
		enum ui_hit h;

		if (g_app.mode_menu_open || g_app.track_menu_open) {
			g_app.mode_menu_open = false;
			g_app.track_menu_open = false;
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		sc = dpi_scale(hwnd);
		x = (float)GET_X_LPARAM(lp) / sc;
		y = (float)GET_Y_LPARAM(lp) / sc;
		h = hit_test(x, y, &idx);
		if (h == HIT_ROW || h == HIT_ROW_MORE)
			open_track_menu(idx, x, y);
		else if (h == HIT_IMPORT)
			open_import_dialog_flow();
		return 0;
	}
	case WM_MOUSEWHEEL: {
		short delta = GET_WHEEL_DELTA_WPARAM(wp);

		if (g_app.mode_menu_open || g_app.track_menu_open)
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
		if (wp == VK_ESCAPE && g_app.drag_active) {
			g_app.drag_active = false;
			g_app.drag_cand_idx = -1;
			g_app.press_kind = HIT_NONE;
			g_app.press_idx = -1;
			ReleaseCapture();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (wp == VK_ESCAPE &&
		    (g_app.mode_menu_open || g_app.track_menu_open)) {
			g_app.mode_menu_open = false;
			g_app.track_menu_open = false;
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (wp == VK_SPACE) {
			if (g_app.playing[0]) {
				win_player_toggle();
				set_status(win_player_is_playing() ? L"正在播放" : L"已暂停");
				sync_anim_timer();
				InvalidateRect(hwnd, NULL, FALSE);
			} else if (g_app.track_count > 0) {
				play_track(0);
			}
			return 0;
		}
		if (wp == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) {
			start_import_from_clipboard(false);
			return 0;
		}
		return 0;
	case WM_TIMER:
		if (wp == TIMER_ANIM_ID) {
			step_animations();
			return 0;
		}
		if (wp == TIMER_SLEEP_ID) {
			if (g_app.sleep_remaining_sec > 0)
				--g_app.sleep_remaining_sec;
			if (g_app.sleep_remaining_sec <= 0) {
				KillTimer(hwnd, TIMER_SLEEP_ID);
				g_app.sleep_remaining_sec = 0;
				g_app.sleep_selected_min = 0;
				win_player_pause();
				sync_anim_timer();
				set_status(L"定时停止已触发，已暂停播放");
			}
			refresh_settings_snapshot();
			InvalidateRect(hwnd, NULL, FALSE);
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
	case WM_APP_PLAYER_READY:
		win_player_on_ready((uintptr_t)wp);
		return 0;
	case WM_APP_PLAYER_ERROR:
		handle_player_error((uintptr_t)wp, (HRESULT)lp);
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
	case WM_APP_YTDL_UPDATE_DONE: {
		wchar_t *umsg = (wchar_t *)lp;

		g_app.updating_ytdl = false;
		set_status(umsg ? umsg : L"解析组件更新结束");
		free(umsg);
		refresh_settings_snapshot();
		return 0;
	}
	case WM_APP_OPT_PROGRESS: {
		struct win_opt_prog *ev = (struct win_opt_prog *)lp;

		if (ev) {
			if (ev->old_fname[0] && ev->new_fname[0] &&
			    _wcsicmp(ev->old_fname, ev->new_fname) != 0) {
				int ti;

				for (ti = 0; ti < g_app.track_count; ++ti) {
					if (_wcsicmp(g_app.tracks[ti].fname,
						     ev->old_fname) == 0) {
						_snwprintf(
							g_app.tracks[ti].fname,
							WIN_PATH_CAP, L"%ls",
							ev->new_fname);
						g_app.tracks[ti]
							.fname[WIN_PATH_CAP - 1]
							= L'\0';
						save_current_track_order();
						break;
					}
				}
				scan_library();
			}
			if (ev->text[0])
				set_status(ev->text);
			free(ev);
		}
		return 0;
	}
	case WM_APP_OPT_DONE: {
		struct win_opt_done *ev = (struct win_opt_done *)lp;

		if (ev) {
			if (ev->skipped_busy > 0)
				g_app.opt_retry_after_play = true;
			if (ev->optimized > 0) {
				wchar_t omsg[160];

				scan_library();
				_snwprintf(
					omsg, 160,
					L"曲库体积优化完成：优化 %d 首，释放 %.1f MB",
					ev->optimized,
					(double)ev->bytes_saved /
						(1024.0 * 1024.0));
				omsg[159] = L'\0';
				set_status(omsg);
			}
			free(ev);
		}
		return 0;
	}
	case WM_DESTROY:
		if (g_app.importing)
			win_importer_cancel();
		win_audio_opt_request_stop();
		KillTimer(hwnd, TIMER_TICK_ID);
		KillTimer(hwnd, TIMER_SLEEP_ID);
		if (g_app.anim_timer_on)
			KillTimer(hwnd, TIMER_ANIM_ID);
		apply_keep_screen_on(false);
		win_settings_close();
		discard_rt();
		PostQuitMessage(0);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static HANDLE g_child_job;

static void init_child_job(void)
{
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = { 0 };
	HANDLE job = CreateJobObjectW(NULL, NULL);

	if (!job)
		return;
	jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation,
				     &jeli, sizeof(jeli)) ||
	    !AssignProcessToJobObject(job, GetCurrentProcess())) {
		CloseHandle(job);
		return;
	}
	g_child_job = job;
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

	single_mtx = CreateMutexW(NULL, FALSE, SINGLE_MUTEX_NAME);
	if (single_mtx && GetLastError() == ERROR_ALREADY_EXISTS) {
		activate_existing_instance();
		CloseHandle(single_mtx);
		return 0;
	}

	init_child_job();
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

	win_queue_init(&g_app.queue);
	win_settings_load(&g_app.cfg);
	win_palette_compute(&g_app.cfg, &g_app.pal);
	apply_keep_screen_on(g_app.cfg.keep_screen_on);
	scan_library();
	win_queue_set_mode(&g_app.queue,
			   (enum win_play_mode)(g_app.cfg.play_mode & 3));
	_snwprintf(g_app.status, 512, L"%ls",
		   g_app.track_count == 0
		   ? L"曲库为空：点击右上角“导入”粘贴链接或导入本地音频"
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
		win_queue_free(&g_app.queue);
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
	else
		win_player_set_speed((float)g_app.cfg.playback_speed);

	ShowWindow(g_app.hwnd, show);
	UpdateWindow(g_app.hwnd);
	SetTimer(g_app.hwnd, TIMER_TICK_ID, TIMER_TICK_MS, NULL);
	maybe_start_optimization();

	while (GetMessageW(&msg, NULL, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}

	apply_keep_screen_on(false);
	win_player_shutdown();
	win_queue_free(&g_app.queue);
	win_image_free(&g_app.wp_img);
	free(g_app.tracks);
	win_gfx_shutdown(&g_app.gfx);
	CoUninitialize();
	if (single_mtx)
		CloseHandle(single_mtx);
	return (int)msg.wParam;
}
