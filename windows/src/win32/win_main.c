/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * LUMIGTK Windows 原生入口（v3）：
 * Win32 + Direct2D + DirectWrite + WIC + MFPlay + SMTC + System Tray。
 * Material Design 3 Expressive（Chrome Classic 全自绘风格）：
 * - 歌曲封面自动抓取/内嵌提取与用户自定义封面持久记录
 * - 全屏沉浸播放页（Spotify / 网易云风格）+ 大圆形封面 + M3 动态波浪进度环
 * - 封面高斯氛围背景、可选随封面自动 Monet 取色、唱片旋转动效
 * - 对纯音乐友好的轻量歌词支持（.lrc / 平台字幕 / 按需在线匹配）
 * - Windows 原生 SMTC、系统托盘、全局与窗内快捷键、曲库搜索、音量记忆、
 *   导入起止裁剪、窗口置顶与记住上次播放位置。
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

#include "win_audio_fx.h"
#include "win_audio_opt.h"
#include "win_backup.h"
#include "win_common.h"
#include "win_covers.h"
#include "win_desktop.h"
#include "win_dialogs.h"
#include "win_draw.h"
#include "win_importer.h"
#include "win_lyrics.h"
#include "win_messages.h"
#include "win_meta.h"
#include "win_player.h"
#include "win_playlists.h"
#include "win_poster.h"
#include "win_queue.h"
#include "win_settings.h"
#include "win_smtc.h"
#include "win_sync.h"

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE	33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND			2
#endif

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION	0x00000002
#endif

#define PI_F			3.14159265f
#define MAIN_WND_CLASS		L"LumigtkMainWindow"
#define SINGLE_MUTEX_NAME	L"Local\\dev.lumigtk.app"
#define TIMER_TICK_ID		1
#define TIMER_TICK_MS		150
#define TIMER_SLEEP_ID		3
#define TIMER_SLEEP_MS		1000
#define TRAY_UID		1001
#define IDM_TRAY_SHOW		4001
#define IDM_TRAY_TOGGLE		4002
#define IDM_TRAY_PREV		4003
#define IDM_TRAY_NEXT		4004
#define IDM_TRAY_FLRC		4006
#define IDM_TRAY_FLRC_LOCK	4008
#define IDM_TRAY_MINI		4007
#define IDM_TRAY_EXIT		4005
#define HK_TOGGLE		5001
#define HK_PREV			5002
#define HK_NEXT			5003
#define HK_FLRC			5004
#define TITLEBAR_H		52.0f
#define SEARCH_H		34.0f
#define ROW_H			44.0f
#define ROW_GAP			4.0f
#define ROW_MORE_SZ		30.0f
#define MENU_ITEM_H		40.0f
#define MENU_PAD		8.0f
#define TRACK_MENU_ITEMS	16
#define TRACK_MENU_W		208.0f
#define TRACK_MENU_ITEM_H	28.0f
#define TRACK_MENU_PAD		8.0f
#define PL_SUBMENU_W		196.0f
#define PL_CTX_MENU_W		184.0f
#define PL_CTX_ITEMS		6
#define HOME_CTX_MENU_W		184.0f
#define HOME_CTX_ITEMS		4
#define PL_ROW_H		68.0f
#define PL_ROW_GAP		8.0f
#define PICKER_ROW_H		44.0f
#define SPEED_MENU_COUNT	5
#define SPEED_MENU_W		106.0f
#define SPEED_MENU_ITEM_H	34.0f
#define THUMB_CACHE_MAX		32
#define THUMB_DIM		72
#define HOME_THUMB_DIM		256
#define THUMB_MAX_INFLIGHT	4
#define DRAG_THRESHOLD_DIP	8.0f
#define WP_MAX_DIM_CAP		1600
#define MAX_RIPPLES		4
#define RIPPLE_MS		300.0f
#define LYRIC_LINE_H		38.0f
#define LYRIC_LINE_H_BI		52.0f

enum app_view {
	VIEW_HOME = 0,
	VIEW_LIBRARY = 1,
	VIEW_FAVORITES = 2,
	VIEW_PLAYLISTS = 3,
	VIEW_PLAYLIST_DETAIL = 4,
};

enum queue_scope {
	Q_SCOPE_LIBRARY = 0,
	Q_SCOPE_FAVORITES = 1,
	Q_SCOPE_PLAYLIST = 2,
};

enum ui_hit {
	HIT_NONE = 0,
	HIT_PICKER_CLOSE,
	HIT_PICKER_SEARCH,
	HIT_PICKER_SEARCH_CLEAR,
	HIT_PICKER_ROW,
	HIT_PICKER_BG,
	HIT_PICKER_SCRIM,
	HIT_HOME_CTX_ITEM,
	HIT_HOME_CTX_BG,
	HIT_PL_CTX_ITEM,
	HIT_PL_CTX_BG,
	HIT_PL_SUBMENU_ITEM,
	HIT_PL_SUBMENU_BG,
	HIT_TRACK_MENU_ITEM,
	HIT_TRACK_MENU_BG,
	HIT_SPEED_MENU_ITEM,
	HIT_SPEED_MENU_BG,
	HIT_MENU_ITEM,
	HIT_MENU_BG,
	HIT_NP_BACK,
	HIT_PIN,
	HIT_IMPORT,
	HIT_MIN,
	HIT_MAX,
	HIT_CLOSE,
	HIT_HOME_CARD_MORE,
	HIT_HOME_CARD,
	HIT_SEARCH_BOX,
	HIT_SEARCH_CLEAR,
	HIT_BOTTOM_COVER,
	HIT_STATUS_OPEN_NP,
	HIT_NP_COVER,
	HIT_NP_RING,
	HIT_NP_BTN_FAV,
	HIT_NP_BTN_SPEED,
	HIT_NP_BTN_LYRICS,
	HIT_NP_BTN_FLRC,
	HIT_NP_BTN_AB_A,
	HIT_NP_BTN_AB_B,
	HIT_NP_BTN_AB_TRIM,
	HIT_NP_BTN_POSTER,
	HIT_NP_BTN_EDIT_LRC,
	HIT_NP_LRC_MINUS,
	HIT_NP_LRC_RESET,
	HIT_NP_LRC_PLUS,
	HIT_NP_LYRIC_LINE,
	HIT_LIB_SMART_CYCLE,
	HIT_LIB_MULTI_TOGGLE,
	HIT_BATCH_BTN,
	HIT_FAV_PLAY_ALL,
	HIT_PL_ADD_NEW,
	HIT_PL_CARD_COVER,
	HIT_PL_CARD_MORE,
	HIT_PL_CARD,
	HIT_PL_HDR_COVER,
	HIT_PL_HDR_PLAY_ALL,
	HIT_PL_HDR_ADD_TRACKS,
	HIT_PL_HDR_MORE,
	HIT_PREV,
	HIT_PLAY,
	HIT_NEXT,
	HIT_MODE,
	HIT_VOL_MUTE,
	HIT_VOL_SLIDER,
	HIT_SETTINGS,
	HIT_SEEK,
	HIT_ROW_MORE,
	HIT_ROW,
};

struct thumb_slot {
	wchar_t		path[WIN_PATH_CAP];
	uint32_t	req_dim;
	ID2D1Bitmap	*bmp;
	uint32_t	w;
	uint32_t	h;
	bool		loading;
	bool		failed;
	uint64_t	last_used;
};

struct thumb_load_req {
	HWND		hwnd;
	uintptr_t	gen;
	uint32_t	dim;
	wchar_t		path[WIN_PATH_CAP];
};

struct thumb_load_res {
	uint32_t		dim;
	wchar_t			path[WIN_PATH_CAP];
	struct win_image_buf	img;
	bool			ok;
};

struct track_entry {
	wchar_t		path[WIN_PATH_CAP];
	wchar_t		fname[WIN_PATH_CAP];
	wchar_t		title[WIN_PATH_CAP];
	wchar_t		cover_path[WIN_PATH_CAP];
	uint64_t	size_bytes;
	uint64_t	mtime_ft;
};

struct wp_load_req {
	HWND		hwnd;
	uintptr_t	id;
	uint32_t	max_dim;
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
	struct win_palette	pal_base;
	struct win_palette	pal_np;
	struct win_queue_nav	queue;
	enum queue_scope	q_scope;
	wchar_t			q_pl_id[48];
	ID2D1HwndRenderTarget	*rt;
	ID2D1SolidColorBrush	*br;

	/* 全局壁纸与当前曲目封面/氛围模糊位图（上传 GPU 后立即释放 CPU 像素） */
	ID2D1Bitmap		*wp_bmp;
	uint32_t		wp_w;
	uint32_t		wp_h;
	float			wp_luma;
	uintptr_t		wp_req_id;

	ID2D1Bitmap		*cover_bmp;
	uint32_t		cover_w;
	uint32_t		cover_h;
	ID2D1Bitmap		*blur_bmp;
	uint32_t		blur_w;
	uint32_t		blur_h;
	uintptr_t		cover_req_id;
	wchar_t			cover_path[WIN_PATH_CAP];
	bool			cover_has_palette;
	int			cover_palette_rgb[3][3];
	bool			cover_is_custom;

	/* 当前曲目歌词文档与滚动状态 */
	struct win_lyrics_doc	lyrics;
	bool			np_show_lyrics;
	bool			fetching_lyrics;
	float			lyric_scroll_y;
	float			lyric_target_y;
	DWORD			lyric_manual_until_ms;

	/* 视图状态与丝滑页面过渡动画 */
	enum app_view		view;
	float			page_anim;
	float			page_dir;
	float			np_anim;
	float			popup_anim;

	/* 曲库、收藏、歌单与搜索过滤视图 */
	struct track_entry		*tracks;
	int				track_count;
	int				track_cap;
	int				*vis_indices;
	int				vis_count;
	int				vis_cap;
	wchar_t				search_query[128];
	bool				search_focused;
	uint64_t			total_library_bytes;

	struct win_favorites_store	favorites;
	struct win_playlist_store	playlists;
	int				active_playlist_idx;
	float				pl_scroll_y;
	float				pl_scroll_target_y;
	float				pl_max_scroll;

	/* 异步 LRU 缩略图缓存 */
	struct thumb_slot		thumbs[THUMB_CACHE_MAX];
	int				thumb_count;
	uint64_t			thumb_clock;
	uintptr_t			thumb_gen;
	int				thumb_inflight;

	wchar_t			playing[WIN_PATH_CAP];
	wchar_t			status[512];
	bool			importing;
	double			import_frac;
	wchar_t			import_text[128];

	/* 全屏播放页、系统托盘、全局热键、睡眠定时与优化状态 */
	bool			now_playing_open;
	bool			tray_added;
	bool			hotkeys_registered;
	bool			force_quit;
	wchar_t			pending_installer[WIN_PATH_CAP];
	int			sleep_remaining_sec;
	int			sleep_selected_min;
	bool			sleep_after_current;
	bool			updating_ytdl;
	bool			opt_retry_after_play;
	bool			cover_gc_pending;
	bool			mini_mode;
	RECT			saved_normal_rc;

	/* v1.5.0：A-B 复读、真实音频波形、批量多选与智能合集 */
	int64_t			ab_a_ms;
	int64_t			ab_b_ms;
	float			wf_bars[64];
	bool			wf_ready;
	bool			multi_mode;
	bool			*multi_sel;
	int			multi_cap;
	int			smart_filter;
	wchar_t			(*batch_lrc_fnames)[WIN_PATH_CAP];
	int			batch_lrc_count;
	int			batch_lrc_cursor;

	/* 批量链接导入队列、淡入淡出与本地听歌统计计时 */
	wchar_t			**batch_urls;
	int			batch_count;
	int			batch_cursor;
	float			fade_elapsed_ms;
	bool			fade_active;
	double			stat_accum_sec;
	bool			stat_play_counted;
	wchar_t			stat_track_fname[WIN_PATH_CAP];
	wchar_t			active_tag_filter[64];

	float			scroll_y;
	float			scroll_target_y;
	float			max_scroll;
	bool			seek_dragging;
	bool			ring_dragging;
	bool			vol_dragging;
	double			seek_drag_frac;
	int64_t			last_pos;
	int64_t			last_dur;

	/* 拖拽排序状态（曲库 / 收藏 / 歌单详情均支持） */
	int			drag_cand_vis;
	float			drag_start_y;
	bool			drag_active;
	int			drag_target_vis;

	enum ui_hit		hover_kind;
	int			hover_idx;
	enum ui_hit		press_kind;
	int			press_idx;
	bool			tracking_leave;

	/* 浮层菜单、歌单选歌浮层与高精度动画状态 */
	bool			mode_menu_open;
	float			mode_menu_anim;
	bool			speed_menu_open;
	D2D1_RECT_F		rc_speed_menu;
	bool			track_menu_open;
	int			track_menu_idx;
	int			track_menu_vis;
	D2D1_RECT_F		rc_track_menu;
	bool			pl_submenu_open;
	D2D1_RECT_F		rc_pl_submenu;
	bool			pl_ctx_open;
	int			pl_ctx_idx;
	D2D1_RECT_F		rc_pl_ctx;
	bool			home_ctx_open;
	int			home_ctx_card;
	D2D1_RECT_F		rc_home_ctx;

	/* 歌单内“+ 添加歌曲”多选浮层 */
	bool			picker_open;
	wchar_t			picker_query[128];
	bool			picker_search_focused;
	int			*picker_indices;
	int			picker_count;
	int			picker_cap;
	float			picker_scroll_y;
	float			picker_scroll_target_y;
	float			picker_max_scroll;
	D2D1_RECT_F		rc_picker_panel;
	D2D1_RECT_F		rc_picker_close;
	D2D1_RECT_F		rc_picker_search;
	D2D1_RECT_F		rc_picker_search_clear;
	D2D1_RECT_F		rc_picker_list;

	float			wave_phase;
	float			wave_amp;
	float			cover_spin_deg;
	bool			anim_timer_on;
	bool			tick_timer_on;
	HANDLE			frame_timer;
	LARGE_INTEGER		qpc_freq;
	LARGE_INTEGER		qpc_last;
	LARGE_INTEGER		next_frame_qpc;
	double			display_hz;
	HMONITOR		cur_monitor;
	struct ripple_wave	ripples[MAX_RIPPLES];

	/* 逻辑布局矩形（DIP） */
	float			win_w;
	float			win_h;
	D2D1_RECT_F		rc_titlebar;
	D2D1_RECT_F		rc_brand_icon;
	D2D1_RECT_F		rc_brand_text;
	D2D1_RECT_F		rc_np_back;
	D2D1_RECT_F		rc_pin;
	D2D1_RECT_F		rc_import;
	D2D1_RECT_F		rc_min;
	D2D1_RECT_F		rc_max;
	D2D1_RECT_F		rc_close;

	/* 首页三大封面与歌单目录内存缓存（避免 WM_PAINT 高频磁盘 syscall） */
	wchar_t			playlists_dir_cache[WIN_PATH_CAP];
	wchar_t			home_cover_paths[HOME_CARD_COUNT][WIN_PATH_CAP];
	bool			home_cover_none[HOME_CARD_COUNT];

	/* 首页三大封面卡片矩形 */
	D2D1_RECT_F		rc_home_cards[HOME_CARD_COUNT];
	D2D1_RECT_F		rc_home_more[HOME_CARD_COUNT];

	/* 列表与底栏视图矩形 */
	D2D1_RECT_F		rc_list_panel;
	D2D1_RECT_F		rc_search_box;
	D2D1_RECT_F		rc_search_clear;
	D2D1_RECT_F		rc_list_inner;
	D2D1_RECT_F		rc_bottom;
	D2D1_RECT_F		rc_bottom_cover;
	D2D1_RECT_F		rc_title;
	D2D1_RECT_F		rc_time;
	D2D1_RECT_F		rc_seek;
	D2D1_RECT_F		rc_prev;
	D2D1_RECT_F		rc_play;
	D2D1_RECT_F		rc_next;
	D2D1_RECT_F		rc_mode;
	D2D1_RECT_F		rc_vol_mute;
	D2D1_RECT_F		rc_vol_slider;
	D2D1_RECT_F		rc_settings;
	D2D1_RECT_F		rc_prog;
	D2D1_RECT_F		rc_status;
	D2D1_RECT_F		rc_status_badge;
	D2D1_RECT_F		rc_mode_menu;

	/* 全屏播放页、收藏与歌单视图专属矩形 */
	D2D1_RECT_F		rc_np_cover;
	float			np_ring_cx;
	float			np_ring_cy;
	float			np_ring_r;
	D2D1_RECT_F		rc_np_lyrics;
	bool			np_split_mode;
	D2D1_RECT_F		rc_np_deck;
	D2D1_RECT_F		rc_np_btn_fav;
	D2D1_RECT_F		rc_np_btn_speed;
	D2D1_RECT_F		rc_np_btn_lyrics;
	D2D1_RECT_F		rc_np_btn_flrc;
	D2D1_RECT_F		rc_np_ab_a;
	D2D1_RECT_F		rc_np_ab_b;
	D2D1_RECT_F		rc_np_ab_trim;
	D2D1_RECT_F		rc_np_poster;
	D2D1_RECT_F		rc_np_edit_lrc;
	D2D1_RECT_F		rc_np_lrc_minus;
	D2D1_RECT_F		rc_np_lrc_reset;
	D2D1_RECT_F		rc_np_lrc_plus;
	D2D1_RECT_F		rc_lib_smart;
	D2D1_RECT_F		rc_lib_multi;
	D2D1_RECT_F		rc_batch_bar;
	D2D1_RECT_F		rc_batch_btns[6];
	D2D1_RECT_F		rc_fav_play_all;
	D2D1_RECT_F		rc_pl_add_btn;
	D2D1_RECT_F		rc_pl_header;
	D2D1_RECT_F		rc_pl_hdr_cover;
	D2D1_RECT_F		rc_pl_hdr_play;
	D2D1_RECT_F		rc_pl_hdr_add;
	D2D1_RECT_F		rc_pl_hdr_more;
};

static struct app_state g_app;

static const wchar_t *const mode_names[4] = {
	L"顺序播放", L"列表循环", L"单曲循环", L"随机播放",
};

static const double speed_opts[SPEED_MENU_COUNT] = {
	0.75, 1.0, 1.25, 1.5, 2.0,
};

static const wchar_t *const speed_opt_labels[SPEED_MENU_COUNT] = {
	L"0.75x", L"1.0x", L"1.25x", L"1.5x", L"2.0x",
};

static const wchar_t *const track_menu_labels[TRACK_MENU_ITEMS] = {
	L"添加到歌单 ▸",
	L"添加到收藏",
	L"下一首播放",
	L"加入待播队列",
	L"更换封面",
	L"恢复默认封面",
	L"导入歌词 (.lrc)",
	L"匹配/翻译双语歌词",
	L"编辑标签 (#标签)",
	L"无损裁剪片头/片尾",
	L"重命名曲目",
	L"导出音频文件",
	L"在资源管理器中定位",
	L"上移一位",
	L"下移一位",
	L"删除曲目",
};

static const wchar_t *const pl_ctx_labels[PL_CTX_ITEMS] = {
	L"重命名歌单",
	L"更换封面并裁剪",
	L"调整当前封面位置",
	L"切换初始封面（无图）",
	L"恢复自动跟随封面",
	L"删除歌单",
};

static const wchar_t *const home_ctx_labels[HOME_CTX_ITEMS] = {
	L"更换封面并裁剪",
	L"调整当前封面位置",
	L"切换初始封面（无图）",
	L"恢复自动跟随封面",
};

/* ---------- 基础辅助 ---------- */

static float dpi_scale(HWND hwnd)
{
	UINT dpi = GetDpiForWindow(hwnd);

	return dpi > 0 ? (float)dpi / 96.0f : 1.0f;
}

static float ease_out_emphasized(float t)
{
	float u;

	if (t <= 0.0f)
		return 0.0f;
	if (t >= 1.0f)
		return 1.0f;
	u = 1.0f - t;
	return 1.0f - u * u * u * sqrtf(u);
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

/* 查询当前窗口所在显示器的刷新率（精确适配 75Hz/120Hz/144Hz/240Hz 等） */
static double query_monitor_refresh_hz(HWND hwnd)
{
	HMONITOR mon;
	MONITORINFOEXW mi = { 0 };
	DEVMODEW dm = { 0 };
	DWM_TIMING_INFO dti = { 0 };
	double active_hz = 0.0;
	double dwm_hz = 0.0;
	double max_hz = 0.0;
	double hz = 60.0;

	mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
	mi.cbSize = sizeof(mi);
	if (mon && GetMonitorInfoW(mon, (MONITORINFO *)&mi)) {
		dm.dmSize = sizeof(dm);
		if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS,
					 &dm)) {
			if (dm.dmDisplayFrequency > 1)
				active_hz = (double)dm.dmDisplayFrequency;
		}
		if (active_hz <= 1.0) {
			DEVMODEW mode = { 0 };
			DWORD idx = 0;

			mode.dmSize = sizeof(mode);
			while (EnumDisplaySettingsW(mi.szDevice, idx++,
						    &mode)) {
				if (dm.dmPelsWidth > 0 &&
				    (mode.dmPelsWidth != dm.dmPelsWidth ||
				     mode.dmPelsHeight != dm.dmPelsHeight))
					continue;
				if ((double)mode.dmDisplayFrequency > max_hz)
					max_hz =
						(double)mode.dmDisplayFrequency;
			}
		}
	}

	dti.cbSize = sizeof(dti);
	if (SUCCEEDED(DwmGetCompositionTimingInfo(NULL, &dti)) &&
	    dti.rateRefresh.uiDenominator > 0) {
		dwm_hz = (double)dti.rateRefresh.uiNumerator /
			 (double)dti.rateRefresh.uiDenominator;
	}

	if (active_hz > 1.0) {
		if (dwm_hz > 1.0 && fabs(dwm_hz - active_hz) <= 1.5)
			hz = dwm_hz;
		else
			hz = active_hz;
	} else if (max_hz > 1.0) {
		hz = max_hz;
	} else if (dwm_hz > 1.0) {
		hz = dwm_hz;
	}

	if (hz < 30.0)
		hz = 60.0;
	if (hz > 480.0)
		hz = 480.0;
	return hz;
}

static void refresh_display_hz(HWND hwnd)
{
	if (!hwnd)
		return;
	g_app.cur_monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
	g_app.display_hz = query_monitor_refresh_hz(hwnd);
}

static void sync_anim_timer(void)
{
	bool playing = win_player_is_playing();
	bool minimized = g_app.hwnd &&
			 (IsIconic(g_app.hwnd) || !IsWindowVisible(g_app.hwnd));
	float target_menu = g_app.mode_menu_open ? 1.0f : 0.0f;
	float target_np = g_app.now_playing_open ? 1.0f : 0.0f;
	bool need;

	if (!g_app.hwnd)
		return;
	/*
	 * 只要处于真实播放态，即使主窗口最小化或隐藏至托盘也保持轻量校时定时器，
	 * 确保桌面悬浮歌词、后台淡入与听歌统计持续更新；暂停/空闲彻底零唤醒。
	 */
	if (playing && g_app.playing[0]) {
		if (!g_app.tick_timer_on) {
			SetTimer(g_app.hwnd, TIMER_TICK_ID, TIMER_TICK_MS,
				 NULL);
			g_app.tick_timer_on = true;
		}
	} else if (g_app.tick_timer_on) {
		KillTimer(g_app.hwnd, TIMER_TICK_ID);
		g_app.tick_timer_on = false;
	}
	if (minimized) {
		g_app.anim_timer_on = false;
		return;
	}
	need = playing || g_app.wave_amp > 0.05f ||
	       fabsf(g_app.np_anim - target_np) > 0.002f ||
	       g_app.page_anim < 0.998f ||
	       g_app.popup_anim < 0.998f ||
	       fabsf(g_app.mode_menu_anim - target_menu) > 0.005f ||
	       fabsf(g_app.scroll_y - g_app.scroll_target_y) > 0.35f ||
	       fabsf(g_app.pl_scroll_y - g_app.pl_scroll_target_y) > 0.35f ||
	       (g_app.picker_open &&
		fabsf(g_app.picker_scroll_y -
		      g_app.picker_scroll_target_y) > 0.35f) ||
	       (g_app.np_anim > 0.01f && g_app.lyrics.count > 0 &&
		fabsf(g_app.lyric_scroll_y - g_app.lyric_target_y) > 0.35f) ||
	       has_active_ripples();

	if (need && !g_app.anim_timer_on) {
		QueryPerformanceCounter(&g_app.qpc_last);
		g_app.next_frame_qpc = g_app.qpc_last;
		g_app.anim_timer_on = true;
	} else if (!need && g_app.anim_timer_on) {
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
	win_swprintf(g_app.status, 512, L"%ls", msg ? msg : L"");
	g_app.status[511] = L'\0';
	if (g_app.hwnd)
		InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void format_mmss(wchar_t *buf, size_t cap, int64_t ns)
{
	int64_t s = ns > 0 ? ns / 1000000000LL : 0;

	win_swprintf(buf, cap, L"%02d:%02d", (int)(s / 60), (int)(s % 60));
	buf[cap - 1] = L'\0';
}

static void format_speed_label(wchar_t *buf, size_t cap, double speed)
{
	if (fabs(speed - 0.75) < 0.01)
		win_swprintf(buf, cap, L"0.75x");
	else if (fabs(speed - 1.25) < 0.01)
		win_swprintf(buf, cap, L"1.25x");
	else
		win_swprintf(buf, cap, L"%.1fx", speed);
	buf[cap - 1] = L'\0';
}

static void sync_float_lyrics_now(void);

static void recompute_active_palette(void)
{
	/* 全局基色板始终由全局壁纸/种子决定；播放页色板独立响应封面取色 */
	win_palette_compute(&g_app.cfg, &g_app.pal_base);
	if (g_app.cfg.cover_dynamic_color && g_app.cover_has_palette) {
		struct win_settings tmp = g_app.cfg;

		memcpy(tmp.colors, g_app.cover_palette_rgb, sizeof(tmp.colors));
		win_palette_compute(&tmp, &g_app.pal_np);
	} else {
		g_app.pal_np = g_app.pal_base;
	}
	g_app.pal = (g_app.now_playing_open || g_app.np_anim > 0.5f)
		    ? g_app.pal_np : g_app.pal_base;
	if (win_float_lrc_is_visible())
		sync_float_lyrics_now();
}

static void apply_keep_screen_on(bool keep_on)
{
	EXECUTION_STATE flags = ES_CONTINUOUS;

	if (keep_on)
		flags |= ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED;
	SetThreadExecutionState(flags);
}

static void apply_always_on_top(bool on_top)
{
	if (!g_app.hwnd)
		return;
	SetWindowPos(g_app.hwnd, on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
		     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void sync_tray_icon(bool enable)
{
	NOTIFYICONDATAW nid = { 0 };

	if (!g_app.hwnd)
		return;
	nid.cbSize = sizeof(nid);
	nid.hWnd = g_app.hwnd;
	nid.uID = TRAY_UID;
	if (enable && !g_app.tray_added) {
		nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
		nid.uCallbackMessage = WM_APP_TRAY_ICON;
		nid.hIcon = LoadIconW(GetModuleHandleW(NULL),
				      MAKEINTRESOURCEW(1));
		win_swprintf(nid.szTip, 128, L"LumiGTK 音乐播放器");
		if (Shell_NotifyIconW(NIM_ADD, &nid))
			g_app.tray_added = true;
	} else if (!enable && g_app.tray_added) {
		Shell_NotifyIconW(NIM_DELETE, &nid);
		g_app.tray_added = false;
	}
}

static void sync_global_hotkeys(bool enable)
{
	if (!g_app.hwnd)
		return;
	if (enable && !g_app.hotkeys_registered) {
		RegisterHotKey(g_app.hwnd, HK_TOGGLE, MOD_CONTROL | MOD_ALT,
			       VK_SPACE);
		RegisterHotKey(g_app.hwnd, HK_PREV, MOD_CONTROL | MOD_ALT,
			       VK_LEFT);
		RegisterHotKey(g_app.hwnd, HK_NEXT, MOD_CONTROL | MOD_ALT,
			       VK_RIGHT);
		RegisterHotKey(g_app.hwnd, HK_FLRC, MOD_CONTROL | MOD_ALT,
			       'L');
		g_app.hotkeys_registered = true;
	} else if (!enable && g_app.hotkeys_registered) {
		UnregisterHotKey(g_app.hwnd, HK_TOGGLE);
		UnregisterHotKey(g_app.hwnd, HK_PREV);
		UnregisterHotKey(g_app.hwnd, HK_NEXT);
		UnregisterHotKey(g_app.hwnd, HK_FLRC);
		g_app.hotkeys_registered = false;
	}
}

static void build_settings_info(struct win_settings_info *info)
{
	wchar_t cpath[WIN_PATH_CAP];

	memset(info, 0, sizeof(*info));
	info->track_count = g_app.track_count;
	info->total_library_bytes = g_app.total_library_bytes;
	info->temp_cache_bytes = win_temp_cache_bytes() +
				 win_covers_orphan_bytes() +
				 win_playlists_orphan_bytes();
	info->sleep_remaining_sec = g_app.sleep_remaining_sec;
	info->sleep_selected_min = g_app.sleep_selected_min;
	info->has_cookies = win_cookies_path(cpath, WIN_PATH_CAP);
	info->updating_ytdl = g_app.updating_ytdl;
}

static void refresh_settings_snapshot(void)
{
	struct win_settings_info info;

	if (!win_settings_is_open())
		return;
	build_settings_info(&info);
	win_settings_refresh(&info);
}

/* ---------- 曲库扫描、搜索过滤、自定义排序与队列同步 ---------- */

static int cmp_tracks(const void *a, const void *b)
{
	const struct track_entry *ta = a;
	const struct track_entry *tb = b;

	return _wcsicmp(ta->fname, tb->fname);
}

static bool wide_contains_ci(const wchar_t *haystack, const wchar_t *needle)
{
	size_t nlen;
	const wchar_t *p;

	if (!needle || !*needle)
		return true;
	if (!haystack)
		return false;
	nlen = wcslen(needle);
	for (p = haystack; *p; ++p) {
		if (_wcsnicmp(p, needle, nlen) == 0)
			return true;
	}
	return false;
}

static int find_track_by_fname(const wchar_t *fname);

static void rebuild_picker_tracks(void)
{
	int i;

	g_app.picker_count = 0;
	if (g_app.track_count > g_app.picker_cap) {
		int ncap = g_app.track_count + 32;
		int *np = realloc(g_app.picker_indices,
				  (size_t)ncap * sizeof(*np));

		if (!np)
			return;
		g_app.picker_indices = np;
		g_app.picker_cap = ncap;
	}
	for (i = 0; i < g_app.track_count; ++i) {
		if (!g_app.picker_query[0] ||
		    wide_contains_ci(g_app.tracks[i].title,
				     g_app.picker_query))
			g_app.picker_indices[g_app.picker_count++] = i;
	}
}

static const wchar_t *const smart_filter_labels[5] = {
	L"全部曲目", L"最多播放", L"最近常听", L"最近导入", L"从未听过",
};

static int cmp_vis_most_played(const void *a, const void *b)
{
	int ia = *(const int *)a;
	int ib = *(const int *)b;
	uint32_t pa = 0, pb = 0;

	win_meta_get_track_stat(g_app.tracks[ia].fname, &pa, NULL);
	win_meta_get_track_stat(g_app.tracks[ib].fname, &pb, NULL);
	if (pb != pa)
		return pb > pa ? 1 : -1;
	return _wcsicmp(g_app.tracks[ia].title, g_app.tracks[ib].title);
}

static int cmp_vis_recent_played(const void *a, const void *b)
{
	int ia = *(const int *)a;
	int ib = *(const int *)b;
	int64_t ta = 0, tb = 0;

	win_meta_get_track_stat(g_app.tracks[ia].fname, NULL, &ta);
	win_meta_get_track_stat(g_app.tracks[ib].fname, NULL, &tb);
	if (tb != ta)
		return tb > ta ? 1 : -1;
	return _wcsicmp(g_app.tracks[ia].title, g_app.tracks[ib].title);
}

static int cmp_vis_recent_added(const void *a, const void *b)
{
	int ia = *(const int *)a;
	int ib = *(const int *)b;

	if (g_app.tracks[ib].mtime_ft != g_app.tracks[ia].mtime_ft)
		return g_app.tracks[ib].mtime_ft > g_app.tracks[ia].mtime_ft
		       ? 1 : -1;
	return _wcsicmp(g_app.tracks[ia].title, g_app.tracks[ib].title);
}

static void ensure_multi_sel_cap(void)
{
	if (g_app.track_count <= g_app.multi_cap)
		return;
	{
		int ncap = g_app.track_count + 32;
		bool *ns = realloc(g_app.multi_sel, (size_t)ncap * sizeof(*ns));

		if (!ns)
			return;
		memset(ns + g_app.multi_cap, 0,
		       (size_t)(ncap - g_app.multi_cap) * sizeof(*ns));
		g_app.multi_sel = ns;
		g_app.multi_cap = ncap;
	}
}

static void clear_multi_sel(void)
{
	if (g_app.multi_sel && g_app.multi_cap > 0)
		memset(g_app.multi_sel, 0,
		       (size_t)g_app.multi_cap * sizeof(*g_app.multi_sel));
}

static int count_multi_sel(void)
{
	int i, cnt = 0;

	if (!g_app.multi_sel)
		return 0;
	for (i = 0; i < g_app.track_count && i < g_app.multi_cap; ++i) {
		if (g_app.multi_sel[i])
			++cnt;
	}
	return cnt;
}

static void rebuild_visible_tracks(void)
{
	int i;

	g_app.vis_count = 0;
	if (g_app.track_count > g_app.vis_cap) {
		int ncap = g_app.track_count + 32;
		int *nv = realloc(g_app.vis_indices,
				  (size_t)ncap * sizeof(*nv));

		if (!nv)
			return;
		g_app.vis_indices = nv;
		g_app.vis_cap = ncap;
	}
	if (g_app.view == VIEW_PLAYLIST_DETAIL &&
	    g_app.active_playlist_idx >= 0 &&
	    g_app.active_playlist_idx < g_app.playlists.count) {
		const struct win_playlist *pl =
			&g_app.playlists.items[g_app.active_playlist_idx];

		for (i = 0; i < pl->track_count; ++i) {
			int ti = find_track_by_fname(pl->tracks[i]);

			if (ti >= 0)
				g_app.vis_indices[g_app.vis_count++] = ti;
		}
		return;
	}
	if (g_app.view == VIEW_FAVORITES) {
		for (i = 0; i < g_app.favorites.count; ++i) {
			int ti = find_track_by_fname(g_app.favorites.tracks[i]);

			if (ti >= 0 &&
			    (!g_app.search_query[0] ||
			     wide_contains_ci(g_app.tracks[ti].title,
					      g_app.search_query)))
				g_app.vis_indices[g_app.vis_count++] = ti;
		}
		return;
	}
	for (i = 0; i < g_app.track_count; ++i) {
		bool ok = true;

		if (g_app.search_query[0]) {
			if (g_app.search_query[0] == L'#' &&
			    g_app.search_query[1]) {
				ok = win_meta_track_has_tag(
					g_app.tracks[i].fname,
					g_app.search_query + 1);
			} else {
				ok = wide_contains_ci(g_app.tracks[i].title,
						      g_app.search_query) ||
				     win_meta_track_has_tag(
					g_app.tracks[i].fname,
					g_app.search_query);
			}
		}
		if (ok && g_app.active_tag_filter[0])
			ok = win_meta_track_has_tag(g_app.tracks[i].fname,
						    g_app.active_tag_filter);
		if (ok && g_app.smart_filter > 0) {
			uint32_t plays = 0;
			int64_t last_ep = 0;

			win_meta_get_track_stat(g_app.tracks[i].fname,
						&plays, &last_ep);
			if (g_app.smart_filter == 1 && plays == 0)
				ok = false;
			else if (g_app.smart_filter == 2 && last_ep == 0)
				ok = false;
			else if (g_app.smart_filter == 4 && plays > 0)
				ok = false;
		}
		if (ok)
			g_app.vis_indices[g_app.vis_count++] = i;
	}
	if (g_app.vis_count > 1) {
		if (g_app.smart_filter == 1)
			qsort(g_app.vis_indices, (size_t)g_app.vis_count,
			      sizeof(int), cmp_vis_most_played);
		else if (g_app.smart_filter == 2)
			qsort(g_app.vis_indices, (size_t)g_app.vis_count,
			      sizeof(int), cmp_vis_recent_played);
		else if (g_app.smart_filter == 3)
			qsort(g_app.vis_indices, (size_t)g_app.vis_count,
			      sizeof(int), cmp_vis_recent_added);
	}
}

static int find_playlist_by_id(const wchar_t *id)
{
	int i;

	if (!id || !*id)
		return -1;
	for (i = 0; i < g_app.playlists.count; ++i) {
		if (_wcsicmp(g_app.playlists.items[i].id, id) == 0)
			return i;
	}
	return -1;
}

static void sync_queue_tracks(void)
{
	const wchar_t **paths = NULL;
	int cnt = 0;
	int i;

	if (g_app.track_count <= 0) {
		win_queue_set_tracks(&g_app.queue, NULL, 0);
		return;
	}
	paths = malloc((size_t)g_app.track_count * sizeof(*paths));
	if (!paths)
		return;

	if (g_app.q_scope == Q_SCOPE_PLAYLIST) {
		int p_idx = find_playlist_by_id(g_app.q_pl_id);

		if (p_idx >= 0) {
			const struct win_playlist *pl =
				&g_app.playlists.items[p_idx];

			for (i = 0; i < pl->track_count; ++i) {
				int ti = find_track_by_fname(pl->tracks[i]);

				if (ti >= 0 && cnt < g_app.track_count)
					paths[cnt++] = g_app.tracks[ti].path;
			}
		} else {
			g_app.q_scope = Q_SCOPE_LIBRARY;
		}
	} else if (g_app.q_scope == Q_SCOPE_FAVORITES) {
		for (i = 0; i < g_app.favorites.count; ++i) {
			int ti = find_track_by_fname(g_app.favorites.tracks[i]);

			if (ti >= 0 && cnt < g_app.track_count)
				paths[cnt++] = g_app.tracks[ti].path;
		}
	}

	if (cnt == 0 && g_app.q_scope == Q_SCOPE_LIBRARY) {
		for (i = 0; i < g_app.track_count; ++i)
			paths[cnt++] = g_app.tracks[i].path;
	}
	win_queue_set_tracks(&g_app.queue, paths, cnt);
	free(paths);
}

static void bind_queue_to_current_view(void)
{
	if (g_app.view == VIEW_PLAYLIST_DETAIL &&
	    g_app.active_playlist_idx >= 0 &&
	    g_app.active_playlist_idx < g_app.playlists.count) {
		g_app.q_scope = Q_SCOPE_PLAYLIST;
		win_swprintf(g_app.q_pl_id, 48, L"%ls",
			   g_app.playlists.items[g_app.active_playlist_idx].id);
		g_app.q_pl_id[47] = L'\0';
	} else if (g_app.view == VIEW_FAVORITES) {
		g_app.q_scope = Q_SCOPE_FAVORITES;
		g_app.q_pl_id[0] = L'\0';
	} else {
		g_app.q_scope = Q_SCOPE_LIBRARY;
		g_app.q_pl_id[0] = L'\0';
	}
	sync_queue_tracks();
}

static void refresh_all_track_cover_paths(void)
{
	int i;

	for (i = 0; i < g_app.track_count; ++i) {
		g_app.tracks[i].cover_path[0] = L'\0';
		win_covers_get_path(g_app.tracks[i].fname,
				    g_app.tracks[i].cover_path, WIN_PATH_CAP,
				    NULL);
	}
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
		      uint64_t size_bytes, uint64_t mtime_ft)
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
	memset(e, 0, sizeof(*e));
	win_swprintf(e->path, WIN_PATH_CAP, L"%ls\\%ls", dir, fname);
	win_swprintf(e->fname, WIN_PATH_CAP, L"%ls", fname);
	win_swprintf(e->title, WIN_PATH_CAP, L"%ls", fname);
	dot = wcsrchr(e->title, L'.');
	if (dot)
		*dot = L'\0';
	e->size_bytes = size_bytes;
	e->mtime_ft = mtime_ft;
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
	win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir);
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
				  (uint64_t)fd.nFileSizeLow,
				  ((uint64_t)fd.ftLastWriteTime.dwHighDateTime
				   << 32) |
				  (uint64_t)fd.ftLastWriteTime.dwLowDateTime);
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	if (g_app.track_count > 1) {
		qsort(g_app.tracks, (size_t)g_app.track_count,
		      sizeof(*g_app.tracks), cmp_tracks);
		apply_saved_track_order();
	}
	ensure_multi_sel_cap();
	clear_multi_sel();
	refresh_all_track_cover_paths();
	rebuild_visible_tracks();
	if (g_app.picker_open)
		rebuild_picker_tracks();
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

static int find_track_by_fname(const wchar_t *fname)
{
	int i;

	if (!fname || !*fname)
		return -1;
	for (i = 0; i < g_app.track_count; ++i) {
		if (_wcsicmp(g_app.tracks[i].fname, fname) == 0)
			return i;
	}
	return -1;
}

/* ---------- GPU 位图上传（壁纸 / 封面 / 氛围模糊背景） ---------- */

static void upload_image_to_bmp(const struct win_image_buf *img,
				ID2D1Bitmap **dst)
{
	D2D1_SIZE_U sz;
	D2D1_BITMAP_PROPERTIES bp = { 0 };

	if (*dst) {
		ID2D1Bitmap_Release(*dst);
		*dst = NULL;
	}
	if (!g_app.rt || !img || !img->pixels ||
	    img->width == 0 || img->height == 0)
		return;
	sz.width = img->width;
	sz.height = img->height;
	bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	bp.dpiX = 96.0f;
	bp.dpiY = 96.0f;
	ID2D1HwndRenderTarget_CreateBitmap(g_app.rt, sz, img->pixels,
					   img->stride, &bp, dst);
}

static void refresh_cached_home_and_pl_paths(void)
{
	int c;

	win_playlists_dir(g_app.playlists_dir_cache, WIN_PATH_CAP);
	for (c = 0; c < HOME_CARD_COUNT; ++c) {
		g_app.home_cover_none[c] =
			win_home_cover_is_none((enum win_home_card)c);
		if (g_app.home_cover_none[c] ||
		    !win_home_cover_get((enum win_home_card)c,
					g_app.home_cover_paths[c],
					WIN_PATH_CAP))
			g_app.home_cover_paths[c][0] = L'\0';
	}
}

static void clear_thumb_cache(void)
{
	int i;

	refresh_cached_home_and_pl_paths();
	++g_app.thumb_gen;
	g_app.thumb_inflight = 0;
	for (i = 0; i < g_app.thumb_count; ++i) {
		if (g_app.thumbs[i].bmp) {
			ID2D1Bitmap_Release(g_app.thumbs[i].bmp);
			g_app.thumbs[i].bmp = NULL;
		}
	}
	g_app.thumb_count = 0;
}

static DWORD WINAPI thumb_worker(LPVOID arg)
{
	struct thumb_load_req *req = arg;
	struct thumb_load_res *res = calloc(1, sizeof(*res));
	HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

	if (res) {
		res->dim = req->dim;
		win_swprintf(res->path, WIN_PATH_CAP, L"%ls", req->path);
		res->path[WIN_PATH_CAP - 1] = L'\0';
		if (req->dim <= 128)
			res->ok = win_decode_square_cover(req->path, req->dim,
							  &res->img);
		else
			res->ok = win_decode_wallpaper(req->path, req->dim,
						       &res->img);
		if (!PostMessageW(req->hwnd, WM_APP_THUMB_READY,
				  (WPARAM)req->gen, (LPARAM)res)) {
			win_image_free(&res->img);
			free(res);
		}
	}
	if (SUCCEEDED(hr))
		CoUninitialize();
	free(req);
	return 0;
}

static struct thumb_slot *get_thumb_for_path_dim(const wchar_t *img_path,
						 uint32_t dim)
{
	struct thumb_slot *slot = NULL;
	struct thumb_load_req *req;
	HANDLE th;
	int i;

	if (!g_app.rt || !img_path || !*img_path)
		return NULL;
	for (i = 0; i < g_app.thumb_count; ++i) {
		if (g_app.thumbs[i].req_dim == dim &&
		    _wcsicmp(g_app.thumbs[i].path, img_path) == 0) {
			g_app.thumbs[i].last_used = ++g_app.thumb_clock;
			return &g_app.thumbs[i];
		}
	}
	/* 限制并发解码线程数，避免切页瞬间拉起大量线程争抢内存 */
	if (g_app.thumb_inflight >= THUMB_MAX_INFLIGHT)
		return NULL;

	if (g_app.thumb_count < THUMB_CACHE_MAX) {
		slot = &g_app.thumbs[g_app.thumb_count++];
	} else {
		int evict = -1;

		for (i = 0; i < g_app.thumb_count; ++i) {
			if (g_app.thumbs[i].loading)
				continue;
			if (evict < 0 ||
			    g_app.thumbs[i].last_used <
			    g_app.thumbs[evict].last_used)
				evict = i;
		}
		if (evict < 0)
			return NULL;
		if (g_app.thumbs[evict].bmp) {
			ID2D1Bitmap_Release(g_app.thumbs[evict].bmp);
			g_app.thumbs[evict].bmp = NULL;
		}
		slot = &g_app.thumbs[evict];
	}

	memset(slot, 0, sizeof(*slot));
	win_swprintf(slot->path, WIN_PATH_CAP, L"%ls", img_path);
	slot->path[WIN_PATH_CAP - 1] = L'\0';
	slot->req_dim = dim;
	slot->loading = true;
	slot->last_used = ++g_app.thumb_clock;

	req = calloc(1, sizeof(*req));
	if (!req) {
		slot->loading = false;
		slot->failed = true;
		return slot;
	}
	req->hwnd = g_app.hwnd;
	req->gen = g_app.thumb_gen;
	req->dim = dim;
	win_swprintf(req->path, WIN_PATH_CAP, L"%ls", img_path);
	req->path[WIN_PATH_CAP - 1] = L'\0';
	++g_app.thumb_inflight;
	th = CreateThread(NULL, 0, thumb_worker, req, 0, NULL);
	if (th) {
		CloseHandle(th);
	} else {
		--g_app.thumb_inflight;
		slot->loading = false;
		slot->failed = true;
		free(req);
	}
	return slot;
}

static struct thumb_slot *get_thumb_for_track_idx(int real_idx)
{
	if (real_idx < 0 || real_idx >= g_app.track_count)
		return NULL;
	if (!g_app.tracks[real_idx].cover_path[0])
		return NULL;
	return get_thumb_for_path_dim(g_app.tracks[real_idx].cover_path,
				      THUMB_DIM);
}

static bool resolve_playlist_display_cover(const struct win_playlist *pl,
					   wchar_t *out, size_t cap)
{
	int i;

	if (!pl || !out || cap == 0)
		return false;
	out[0] = L'\0';
	if (win_playlists_cover_is_none(pl))
		return false;
	if (win_is_safe_basename(pl->cover_file) &&
	    g_app.playlists_dir_cache[0]) {
		win_swprintf(out, cap, L"%ls\\%ls",
			   g_app.playlists_dir_cache, pl->cover_file);
		out[cap - 1] = L'\0';
		return true;
	}
	for (i = 0; i < pl->track_count; ++i) {
		int ti = find_track_by_fname(pl->tracks[i]);

		if (ti >= 0 && g_app.tracks[ti].cover_path[0]) {
			win_swprintf(out, cap, L"%ls",
				   g_app.tracks[ti].cover_path);
			out[cap - 1] = L'\0';
			return true;
		}
	}
	return false;
}

static struct thumb_slot *get_thumb_for_playlist(const struct win_playlist *pl)
{
	wchar_t cpath[WIN_PATH_CAP];

	if (!resolve_playlist_display_cover(pl, cpath, WIN_PATH_CAP))
		return NULL;
	return get_thumb_for_path_dim(cpath, THUMB_DIM);
}

static bool resolve_home_card_display_cover(enum win_home_card card,
					    wchar_t *out, size_t cap)
{
	int i;

	if (card < 0 || card >= HOME_CARD_COUNT || !out || cap == 0)
		return false;
	out[0] = L'\0';
	if (g_app.home_cover_none[card])
		return false;
	if (g_app.home_cover_paths[card][0]) {
		win_swprintf(out, cap, L"%ls", g_app.home_cover_paths[card]);
		out[cap - 1] = L'\0';
		return true;
	}

	/* 未自定义且未切初始无图时，智能回退至对应分区首个有效封面 */
	if (card == HOME_CARD_PLAYLISTS) {
		for (i = 0; i < g_app.playlists.count; ++i) {
			if (resolve_playlist_display_cover(
				    &g_app.playlists.items[i], out, cap))
				return true;
		}
	} else if (card == HOME_CARD_FAVORITES) {
		for (i = 0; i < g_app.favorites.count; ++i) {
			int ti = find_track_by_fname(g_app.favorites.tracks[i]);

			if (ti >= 0 && g_app.tracks[ti].cover_path[0]) {
				win_swprintf(out, cap, L"%ls",
					   g_app.tracks[ti].cover_path);
				out[cap - 1] = L'\0';
				return true;
			}
		}
	} else if (card == HOME_CARD_LIBRARY) {
		int cur = find_track(g_app.playing);

		if (cur >= 0 && g_app.tracks[cur].cover_path[0]) {
			win_swprintf(out, cap, L"%ls",
				   g_app.tracks[cur].cover_path);
			out[cap - 1] = L'\0';
			return true;
		}
		for (i = 0; i < g_app.track_count; ++i) {
			if (g_app.tracks[i].cover_path[0]) {
				win_swprintf(out, cap, L"%ls",
					   g_app.tracks[i].cover_path);
				out[cap - 1] = L'\0';
				return true;
			}
		}
	}
	return false;
}

static struct thumb_slot *get_thumb_for_home_card(enum win_home_card card)
{
	wchar_t cpath[WIN_PATH_CAP];

	if (!resolve_home_card_display_cover(card, cpath, WIN_PATH_CAP))
		return NULL;
	return get_thumb_for_path_dim(cpath, HOME_THUMB_DIM);
}

static void handle_thumb_ready(uintptr_t gen, struct thumb_load_res *res)
{
	int i;

	if (!res)
		return;
	if (gen == g_app.thumb_gen) {
		if (g_app.thumb_inflight > 0)
			--g_app.thumb_inflight;
		for (i = 0; i < g_app.thumb_count; ++i) {
			if (g_app.thumbs[i].req_dim == res->dim &&
			    _wcsicmp(g_app.thumbs[i].path, res->path) == 0) {
				g_app.thumbs[i].loading = false;
				if (res->ok && g_app.rt) {
					g_app.thumbs[i].w = res->img.width;
					g_app.thumbs[i].h = res->img.height;
					upload_image_to_bmp(
						&res->img,
						&g_app.thumbs[i].bmp);
				} else {
					g_app.thumbs[i].failed = true;
				}
				break;
			}
		}
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	}
	win_image_free(&res->img);
	free(res);
	if (g_app.cover_gc_pending && g_app.thumb_inflight == 0) {
		win_covers_gc_orphans();
		win_playlists_gc_orphans();
		if (win_covers_orphan_bytes() == 0 &&
		    win_playlists_orphan_bytes() == 0)
			g_app.cover_gc_pending = false;
		refresh_settings_snapshot();
	}
}

static uint32_t effective_wp_max_dim(void)
{
	int sx = GetSystemMetrics(SM_CXSCREEN);
	int sy = GetSystemMetrics(SM_CYSCREEN);
	int m = sx > sy ? sx : sy;

	if (m < 1280)
		m = 1280;
	if (m > WP_MAX_DIM_CAP)
		m = WP_MAX_DIM_CAP;
	return (uint32_t)m;
}

static DWORD WINAPI wallpaper_worker(LPVOID arg)
{
	struct wp_load_req *req = arg;
	struct win_image_buf *img = calloc(1, sizeof(*img));
	HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

	if (img && win_decode_wallpaper(req->path, req->max_dim, img)) {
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
	g_app.wp_w = 0;
	g_app.wp_h = 0;
	if (!g_app.cfg.wallpaper[0]) {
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
	req->max_dim = effective_wp_max_dim();
	win_swprintf(req->path, WIN_PATH_CAP, L"%ls", g_app.cfg.wallpaper);
	th = CreateThread(NULL, 0, wallpaper_worker, req, 0, NULL);
	if (th)
		CloseHandle(th);
	else
		free(req);
}

static void clear_current_cover_and_lyrics(void)
{
	++g_app.cover_req_id;
	g_app.cover_w = 0;
	g_app.cover_h = 0;
	g_app.blur_w = 0;
	g_app.blur_h = 0;
	if (g_app.cover_bmp) {
		ID2D1Bitmap_Release(g_app.cover_bmp);
		g_app.cover_bmp = NULL;
	}
	if (g_app.blur_bmp) {
		ID2D1Bitmap_Release(g_app.blur_bmp);
		g_app.blur_bmp = NULL;
	}
	g_app.cover_path[0] = L'\0';
	g_app.cover_has_palette = false;
	g_app.cover_is_custom = false;
	win_lyrics_free(&g_app.lyrics);
	win_audio_fx_clear_active_envelope();
	g_app.lyric_scroll_y = 0.0f;
	g_app.lyric_target_y = 0.0f;
	g_app.lyric_manual_until_ms = 0;
	recompute_active_palette();
}

static void flush_listen_stats(void)
{
	if (g_app.stat_track_fname[0] && g_app.stat_accum_sec >= 1.0) {
		uint32_t sec = (uint32_t)g_app.stat_accum_sec;

		win_meta_record_play(g_app.stat_track_fname, false, sec);
		g_app.stat_accum_sec -= (double)sec;
	}
}

static void apply_track_audio_fx(int idx)
{
	float db = 0.0f;

	g_app.wf_ready = false;
	if (idx < 0 || idx >= g_app.track_count) {
		win_player_set_gain_linear(1.0f);
		win_audio_fx_clear_active_envelope();
		return;
	}
	if (g_app.cfg.replay_gain &&
	    win_audio_fx_get_gain_db(g_app.tracks[idx].fname, &db))
		win_player_set_gain_linear(win_audio_fx_db_to_linear(db));
	else
		win_player_set_gain_linear(1.0f);

	if (win_audio_fx_load_envelope(g_app.tracks[idx].fname))
		g_app.wf_ready = win_audio_fx_sample_waveform(g_app.wf_bars,
							      64);
	if (!g_app.wf_ready ||
	    !win_audio_fx_get_gain_db(g_app.tracks[idx].fname, &db)) {
		win_audio_fx_analyze_async(g_app.hwnd, g_app.tracks[idx].path,
					   g_app.tracks[idx].fname);
	}
}

static void sync_float_lyrics_now(void)
{
	int cur;
	const wchar_t *primary = L"LumiGTK";
	const wchar_t *trans = L"";

	if (!win_float_lrc_is_visible())
		return;
	cur = find_track(g_app.playing);
	if (cur >= 0) {
		primary = g_app.tracks[cur].title;
		if (g_app.lyrics.count > 0) {
			int li = win_lyrics_active_index(
				&g_app.lyrics, g_app.last_pos / 1000000LL);

			if (li >= 0) {
				primary = g_app.lyrics.lines[li].text;
				trans = g_app.lyrics.lines[li].trans;
			}
		}
	}
	win_float_lrc_update(primary, trans, &g_app.pal_np);
}

static void reload_current_track_assets(int idx)
{
	wchar_t tmp_cov[WIN_PATH_CAP] = { 0 };

	clear_current_cover_and_lyrics();
	if (idx < 0 || idx >= g_app.track_count)
		return;
	win_covers_get_path(g_app.tracks[idx].fname, tmp_cov, WIN_PATH_CAP,
			    &g_app.cover_is_custom);
	if (win_lyrics_load(g_app.tracks[idx].path, g_app.tracks[idx].fname,
			    &g_app.lyrics))
		g_app.np_show_lyrics = true;
	else
		g_app.np_show_lyrics = false;
	win_cover_request_async(g_app.hwnd, g_app.cover_req_id,
				g_app.tracks[idx].path,
				g_app.tracks[idx].fname);
	apply_track_audio_fx(idx);
	sync_float_lyrics_now();
	win_smtc_update_metadata(g_app.tracks[idx].title, tmp_cov);
}

/* ---------- 播放控制、进度记忆与曲目操作 ---------- */

static void persist_last_playback(void)
{
	int cur;
	int64_t live_pos;

	if (!g_app.cfg.remember_playback)
		return;
	live_pos = win_player_position();
	if (live_pos > 0)
		g_app.last_pos = live_pos;
	cur = find_track(g_app.playing);
	if (cur >= 0) {
		win_swprintf(g_app.cfg.last_track, WIN_PATH_CAP, L"%ls",
			     g_app.tracks[cur].fname);
		g_app.cfg.last_position_sec = g_app.last_pos > 0
					      ? (double)g_app.last_pos / 1e9
					      : 0.0;
	}
	win_settings_save(&g_app.cfg);
}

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
	clear_current_cover_and_lyrics();
	win_smtc_update_state(false, true);
}

static void play_track_ex(int idx, int64_t start_ns, bool start_paused)
{
	if (idx < 0 || idx >= g_app.track_count)
		return;
	flush_listen_stats();
	if (!start_paused && g_app.cfg.crossfade_ms > 0) {
		g_app.fade_active = true;
		g_app.fade_elapsed_ms = 0.0f;
		win_player_set_fade_factor(0.05f);
	} else {
		g_app.fade_active = false;
		win_player_set_fade_factor(1.0f);
	}
	if (!win_player_open_at(g_app.tracks[idx].path, start_ns,
				start_paused)) {
		win_player_set_fade_factor(1.0f);
		g_app.fade_active = false;
		clear_playback_state();
		set_status(L"无法播放该文件");
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	win_swprintf(g_app.stat_track_fname, WIN_PATH_CAP, L"%ls",
		     g_app.tracks[idx].fname);
	g_app.stat_accum_sec = 0.0;
	g_app.stat_play_counted = false;
	win_swprintf(g_app.playing, WIN_PATH_CAP, L"%ls",
		   g_app.tracks[idx].path);
	win_audio_opt_set_playing(g_app.playing);
	win_queue_on_selected(&g_app.queue, g_app.tracks[idx].path);
	g_app.last_pos = start_ns > 0 ? start_ns : 0;
	g_app.last_dur = win_player_duration();
	g_app.ab_a_ms = -1;
	g_app.ab_b_ms = -1;
	g_app.cover_spin_deg = 0.0f;
	reload_current_track_assets(idx);
	win_smtc_update_state(!start_paused, false);
	set_status(start_paused ? L"已恢复上次播放位置" : L"正在播放");
	if (g_app.cfg.remember_playback) {
		win_swprintf(g_app.cfg.last_track, WIN_PATH_CAP, L"%ls",
			   g_app.tracks[idx].fname);
		g_app.cfg.last_track[WIN_PATH_CAP - 1] = L'\0';
		g_app.cfg.last_position_sec = start_ns > 0
					      ? (double)start_ns / 1e9 : 0.0;
		win_settings_save(&g_app.cfg);
	}
	sync_anim_timer();
	if (!start_paused && g_app.opt_retry_after_play &&
	    !win_audio_opt_is_running()) {
		g_app.opt_retry_after_play = false;
		maybe_start_optimization();
	}
}

static void play_track(int idx)
{
	play_track_ex(idx, 0, false);
}

static void do_toggle_play(void)
{
	if (!g_app.playing[0]) {
		if (g_app.track_count > 0)
			play_track(0);
		else
			set_status(L"曲库为空，请先点击右上角“导入”");
		return;
	}
	win_player_toggle();
	win_smtc_update_state(win_player_is_playing(), false);
	set_status(win_player_is_playing() ? L"正在播放" : L"已暂停");
	sync_anim_timer();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void play_queue_index(int qidx)
{
	int ti;

	if (qidx < 0 || qidx >= g_app.queue.count || !g_app.queue.paths[qidx])
		return;
	ti = find_track(g_app.queue.paths[qidx]);
	if (ti >= 0)
		play_track(ti);
}

static void do_prev_track(void)
{
	int prv = win_queue_prev(&g_app.queue);

	if (prv >= 0)
		play_queue_index(prv);
}

static void do_next_track(void)
{
	int nxt = win_queue_next(&g_app.queue, false);

	if (nxt == WIN_QUEUE_EXTERNAL) {
		int ti = find_track(g_app.queue.current);

		if (ti >= 0)
			play_track(ti);
		else
			set_status(L"已经是最后一首");
	} else if (nxt < 0) {
		set_status(L"已经是最后一首");
	} else {
		play_queue_index(nxt);
	}
}

static void handle_eos(uintptr_t gen)
{
	int idx;

	if (!win_player_is_current_gen(gen))
		return;
	if (g_app.sleep_after_current) {
		g_app.sleep_after_current = false;
		g_app.sleep_selected_min = 0;
		g_app.sleep_remaining_sec = 0;
		win_player_pause();
		win_smtc_update_state(false, false);
		refresh_settings_snapshot();
		set_status(L"本首已播完，定时停止已触发");
		sync_anim_timer();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	idx = win_queue_next(&g_app.queue, true);
	if (idx == WIN_QUEUE_EXTERNAL) {
		int ti = find_track(g_app.queue.current);

		if (ti >= 0) {
			play_track(ti);
			return;
		}
		idx = -1;
	}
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
	play_queue_index(idx);
}

static void handle_player_error(uintptr_t gen, HRESULT hr)
{
	wchar_t buf[128];

	if (!win_player_is_current_gen(gen))
		return;
	win_player_stop();
	clear_playback_state();
	win_swprintf(buf, 128, L"播放失败（错误 0x%08lX）", (unsigned long)hr);
	buf[127] = L'\0';
	set_status(buf);
	sync_anim_timer();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_change_cover(int idx)
{
	wchar_t img_path[WIN_PATH_CAP] = { 0 };
	wchar_t fname[WIN_PATH_CAP] = { 0 };
	wchar_t path[WIN_PATH_CAP] = { 0 };
	wchar_t title[WIN_PATH_CAP] = { 0 };

	if (idx < 0 || idx >= g_app.track_count)
		return;
	win_swprintf(fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
	win_swprintf(path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	win_swprintf(title, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].title);

	float cx = 0.0f, cy = 0.0f, cw = 1.0f, ch = 1.0f;

	if (!win_pick_cover_image(g_app.hwnd, img_path, WIN_PATH_CAP))
		return;
	if (!win_open_crop_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"调整歌曲封面位置与裁剪", img_path, 1.0f,
				  true, &cx, &cy, &cw, &ch))
		return;
	/* 模态文件选择期间曲库数组可能变更，用先前深拷贝的 title 解绑 SMTC 缩略图 */
	if (g_app.playing[0] && _wcsicmp(g_app.playing, path) == 0)
		win_smtc_update_metadata(title, NULL);
	if (!win_covers_set_custom_cropped(fname, img_path, cx, cy, cw, ch)) {
		set_status(L"保存自定义封面失败（请确认图片格式有效）");
		return;
	}
	g_app.cover_gc_pending = true;
	win_covers_gc_orphans();
	ensure_multi_sel_cap();
	clear_multi_sel();
	refresh_all_track_cover_paths();
	clear_thumb_cache();
	idx = find_track(path);
	if (idx >= 0 && g_app.playing[0] &&
	    _wcsicmp(g_app.playing, path) == 0)
		reload_current_track_assets(idx);
	refresh_settings_snapshot();
	set_status(L"已更换并持久化保存歌曲封面");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_reset_cover(int idx)
{
	if (idx < 0 || idx >= g_app.track_count)
		return;
	if (g_app.playing[0] &&
	    _wcsicmp(g_app.playing, g_app.tracks[idx].path) == 0)
		win_smtc_update_metadata(g_app.tracks[idx].title, NULL);
	if (!win_covers_clear_custom(g_app.tracks[idx].fname)) {
		set_status(L"该曲目当前未使用自定义封面");
		return;
	}
	g_app.cover_gc_pending = true;
	win_covers_gc_orphans();
	ensure_multi_sel_cap();
	clear_multi_sel();
	refresh_all_track_cover_paths();
	clear_thumb_cache();
	if (g_app.playing[0] &&
	    _wcsicmp(g_app.playing, g_app.tracks[idx].path) == 0)
		reload_current_track_assets(idx);
	refresh_settings_snapshot();
	set_status(L"已恢复默认封面");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

/* ---------- 收藏与首页卡片封面管理 ---------- */

static void do_toggle_favorite(int track_idx)
{
	wchar_t msg[256];
	bool added;

	if (track_idx < 0 || track_idx >= g_app.track_count)
		return;
	added = win_favorites_toggle(&g_app.favorites,
				     g_app.tracks[track_idx].fname);
	if (g_app.view == VIEW_FAVORITES)
		rebuild_visible_tracks();
	if (g_app.q_scope == Q_SCOPE_FAVORITES)
		sync_queue_tracks();
	win_swprintf(msg, 256,
		   added ? L"已收藏“%ls”" : L"已取消收藏“%ls”",
		   g_app.tracks[track_idx].title);
	msg[255] = L'\0';
	set_status(msg);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_change_home_cover(enum win_home_card card)
{
	wchar_t img_path[WIN_PATH_CAP] = { 0 };
	float cx = 0.0f, cy = 0.0f, cw = 1.0f, ch = 1.0f;

	if (!win_pick_cover_image(g_app.hwnd, img_path, WIN_PATH_CAP))
		return;
	if (!win_open_crop_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"调整入口封面位置与裁剪", img_path, 1.0f,
				  false, &cx, &cy, &cw, &ch))
		return;
	if (!win_home_cover_set_cropped(card, img_path, cx, cy, cw, ch)) {
		set_status(L"保存入口封面失败");
		return;
	}
	clear_thumb_cache();
	set_status(L"已裁剪并更新首页入口封面");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_crop_current_home_cover(enum win_home_card card)
{
	wchar_t cur_path[WIN_PATH_CAP] = { 0 };
	float cx = 0.0f, cy = 0.0f, cw = 1.0f, ch = 1.0f;

	if (!resolve_home_card_display_cover(card, cur_path, WIN_PATH_CAP)) {
		set_status(L"当前卡片为无图初始封面，请先“更换封面并裁剪”");
		return;
	}
	if (!win_open_crop_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"调整当前入口封面位置", cur_path, 1.0f,
				  false, &cx, &cy, &cw, &ch))
		return;
	if (!win_home_cover_set_cropped(card, cur_path, cx, cy, cw, ch)) {
		set_status(L"保存裁剪封面失败");
		return;
	}
	clear_thumb_cache();
	set_status(L"已更新入口封面裁剪位置");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_set_home_cover_none(enum win_home_card card)
{
	if (win_home_cover_set_none(card)) {
		clear_thumb_cache();
		set_status(L"已切换为初始无图封面");
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	}
}

static void do_reset_home_cover(enum win_home_card card)
{
	if (win_home_cover_clear(card)) {
		clear_thumb_cache();
		set_status(L"已恢复自动跟随封面");
	} else {
		set_status(L"当前已处于自动跟随封面模式");
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

/* ---------- 歌单管理交互 ---------- */

static int do_create_playlist(void)
{
	wchar_t name[128] = { 0 };
	wchar_t msg[192];
	int idx;

	if (!win_open_name_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"新建歌单", L"", name, 128))
		return -1;
	idx = win_playlists_create(&g_app.playlists, name);
	if (idx < 0) {
		set_status(L"新建歌单失败（名称不能为空）");
		return -1;
	}
	win_swprintf(msg, 192, L"已创建歌单“%ls”", g_app.playlists.items[idx].name);
	msg[191] = L'\0';
	set_status(msg);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
	return idx;
}

static void do_rename_playlist(int pl_idx)
{
	wchar_t name[128] = { 0 };

	if (pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	if (!win_open_name_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"重命名歌单",
				  g_app.playlists.items[pl_idx].name,
				  name, 128))
		return;
	if (win_playlists_rename(&g_app.playlists, pl_idx, name))
		set_status(L"已更新歌单名称");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_change_playlist_cover(int pl_idx)
{
	wchar_t img_path[WIN_PATH_CAP] = { 0 };
	float cx = 0.0f, cy = 0.0f, cw = 1.0f, ch = 1.0f;

	if (pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	if (!win_pick_cover_image(g_app.hwnd, img_path, WIN_PATH_CAP))
		return;
	if (!win_open_crop_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"调整歌单封面位置与裁剪", img_path, 1.0f,
				  true, &cx, &cy, &cw, &ch))
		return;
	if (!win_playlists_set_cover_cropped(&g_app.playlists, pl_idx, img_path,
					     cx, cy, cw, ch)) {
		set_status(L"保存歌单封面失败（请确认图片格式有效）");
		return;
	}
	g_app.cover_gc_pending = true;
	win_playlists_gc_orphans();
	clear_thumb_cache();
	refresh_settings_snapshot();
	set_status(L"已裁剪并更新歌单封面");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_crop_current_playlist_cover(int pl_idx)
{
	wchar_t cur_path[WIN_PATH_CAP] = { 0 };
	float cx = 0.0f, cy = 0.0f, cw = 1.0f, ch = 1.0f;

	if (pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	if (!resolve_playlist_display_cover(&g_app.playlists.items[pl_idx],
					    cur_path, WIN_PATH_CAP)) {
		set_status(L"该歌单当前无图片封面，请先选择“更换封面并裁剪”");
		return;
	}
	if (!win_open_crop_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"调整当前歌单封面位置", cur_path, 1.0f, true,
				  &cx, &cy, &cw, &ch))
		return;
	if (!win_playlists_set_cover_cropped(&g_app.playlists, pl_idx, cur_path,
					     cx, cy, cw, ch)) {
		set_status(L"保存裁剪封面失败");
		return;
	}
	g_app.cover_gc_pending = true;
	win_playlists_gc_orphans();
	clear_thumb_cache();
	refresh_settings_snapshot();
	set_status(L"已调整歌单封面位置");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_set_playlist_cover_none(int pl_idx)
{
	if (pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	if (win_playlists_set_cover_none(&g_app.playlists, pl_idx)) {
		win_playlists_gc_orphans();
		clear_thumb_cache();
		refresh_settings_snapshot();
		set_status(L"已切换为初始无图歌单封面");
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	}
}

static void do_clear_playlist_cover(int pl_idx)
{
	if (pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	if (win_playlists_clear_cover(&g_app.playlists, pl_idx)) {
		win_playlists_gc_orphans();
		clear_thumb_cache();
		refresh_settings_snapshot();
		set_status(L"已恢复自动跟随歌单内曲目封面");
	} else {
		set_status(L"当前已处于自动跟随封面模式");
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_delete_playlist(int pl_idx)
{
	wchar_t label[192];

	if (pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	win_swprintf(label, 192, L"歌单“%ls”（不会删除曲库原音频）",
		   g_app.playlists.items[pl_idx].name);
	label[191] = L'\0';
	if (!win_open_delete_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg, label))
		return;
	if (win_playlists_delete(&g_app.playlists, pl_idx)) {
		if (g_app.active_playlist_idx == pl_idx) {
			g_app.active_playlist_idx = -1;
			if (g_app.view == VIEW_PLAYLIST_DETAIL)
				g_app.view = VIEW_PLAYLISTS;
		} else if (g_app.active_playlist_idx > pl_idx) {
			--g_app.active_playlist_idx;
		}
		clear_thumb_cache();
		rebuild_visible_tracks();
		sync_queue_tracks();
		set_status(L"已删除歌单");
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_add_track_to_playlist(int track_idx, int pl_idx)
{
	wchar_t msg[256];
	int r;

	if (track_idx < 0 || track_idx >= g_app.track_count ||
	    pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	r = win_playlists_add_track(&g_app.playlists, pl_idx,
				    g_app.tracks[track_idx].fname);
	if (r == 1) {
		if (g_app.view == VIEW_PLAYLIST_DETAIL &&
		    g_app.active_playlist_idx == pl_idx)
			rebuild_visible_tracks();
		if (g_app.q_scope == Q_SCOPE_PLAYLIST)
			sync_queue_tracks();
		win_swprintf(msg, 256, L"已将“%ls”加入歌单“%ls”",
			   g_app.tracks[track_idx].title,
			   g_app.playlists.items[pl_idx].name);
		msg[255] = L'\0';
		set_status(msg);
	} else if (r == 0) {
		win_swprintf(msg, 256, L"该曲目已在歌单“%ls”中",
			   g_app.playlists.items[pl_idx].name);
		msg[255] = L'\0';
		set_status(msg);
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_remove_track_from_active_playlist(int track_idx)
{
	wchar_t msg[256];

	if (g_app.view != VIEW_PLAYLIST_DETAIL ||
	    g_app.active_playlist_idx < 0 ||
	    g_app.active_playlist_idx >= g_app.playlists.count ||
	    track_idx < 0 || track_idx >= g_app.track_count)
		return;
	if (win_playlists_remove_track(&g_app.playlists,
				       g_app.active_playlist_idx,
				       g_app.tracks[track_idx].fname)) {
		rebuild_visible_tracks();
		if (g_app.q_scope == Q_SCOPE_PLAYLIST)
			sync_queue_tracks();
		win_swprintf(msg, 256, L"已从歌单“%ls”移除该曲目",
			   g_app.playlists.items[g_app.active_playlist_idx].name);
		msg[255] = L'\0';
		set_status(msg);
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void open_song_picker(void)
{
	if (g_app.view != VIEW_PLAYLIST_DETAIL ||
	    g_app.active_playlist_idx < 0 ||
	    g_app.active_playlist_idx >= g_app.playlists.count)
		return;
	g_app.picker_open = true;
	g_app.picker_query[0] = L'\0';
	g_app.picker_search_focused = false;
	g_app.picker_scroll_y = 0.0f;
	g_app.picker_scroll_target_y = 0.0f;
	g_app.popup_anim = 0.0f;
	g_app.track_menu_open = false;
	g_app.pl_submenu_open = false;
	g_app.pl_ctx_open = false;
	rebuild_picker_tracks();
	sync_anim_timer();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void close_song_picker(void)
{
	if (!g_app.picker_open)
		return;
	g_app.picker_open = false;
	g_app.picker_search_focused = false;
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_import_lrc_for_track(int idx)
{
	wchar_t lrc_path[WIN_PATH_CAP] = { 0 };
	wchar_t fname[WIN_PATH_CAP] = { 0 };
	wchar_t path[WIN_PATH_CAP] = { 0 };

	if (idx < 0 || idx >= g_app.track_count)
		return;
	win_swprintf(fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
	win_swprintf(path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	if (!win_pick_lrc_file(g_app.hwnd, lrc_path, WIN_PATH_CAP))
		return;
	if (!win_lyrics_import_lrc(fname, lrc_path)) {
		set_status(L"导入歌词失败（未检测到有效 [mm:ss] 时间轴）");
		return;
	}
	idx = find_track(path);
	if (idx >= 0 && g_app.playing[0] &&
	    _wcsicmp(g_app.playing, path) == 0) {
		if (win_lyrics_load(g_app.tracks[idx].path,
				    g_app.tracks[idx].fname, &g_app.lyrics))
			g_app.np_show_lyrics = true;
	}
	set_status(L"已导入同步歌词");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_fetch_online_lyrics(int idx)
{
	if (idx < 0 || idx >= g_app.track_count)
		return;
	if (g_app.fetching_lyrics) {
		set_status(L"正在查询在线歌词，请稍候…");
		return;
	}
	g_app.fetching_lyrics = true;
	if (!win_lyrics_fetch_online_async(g_app.hwnd, g_app.tracks[idx].fname,
					   g_app.tracks[idx].title)) {
		g_app.fetching_lyrics = false;
		set_status(L"无法启动在线歌词查询");
		return;
	}
	set_status(L"正在尝试在线匹配同步歌词…");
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
	rebuild_visible_tracks();
	sync_queue_tracks();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_move_visible_track(int from_vis, int to_vis)
{
	if (from_vis < 0 || from_vis >= g_app.vis_count ||
	    to_vis < 0 || to_vis >= g_app.vis_count || from_vis == to_vis)
		return;
	if (g_app.view == VIEW_PLAYLIST_DETAIL &&
	    g_app.active_playlist_idx >= 0 &&
	    g_app.active_playlist_idx < g_app.playlists.count) {
		const struct win_playlist *pl =
			&g_app.playlists.items[g_app.active_playlist_idx];
		const wchar_t *fn_from =
			g_app.tracks[g_app.vis_indices[from_vis]].fname;
		const wchar_t *fn_to =
			g_app.tracks[g_app.vis_indices[to_vis]].fname;
		int pf = -1;
		int pt = -1;
		int i;

		for (i = 0; i < pl->track_count; ++i) {
			if (pf < 0 && _wcsicmp(pl->tracks[i], fn_from) == 0)
				pf = i;
			if (pt < 0 && _wcsicmp(pl->tracks[i], fn_to) == 0)
				pt = i;
		}
		if (pf >= 0 && pt >= 0 &&
		    win_playlists_move_track(&g_app.playlists,
					     g_app.active_playlist_idx,
					     pf, pt)) {
			rebuild_visible_tracks();
			if (g_app.q_scope == Q_SCOPE_PLAYLIST)
				sync_queue_tracks();
			InvalidateRect(g_app.hwnd, NULL, FALSE);
		}
		return;
	}
	if (g_app.view == VIEW_FAVORITES) {
		const wchar_t *fn_from =
			g_app.tracks[g_app.vis_indices[from_vis]].fname;
		const wchar_t *fn_to =
			g_app.tracks[g_app.vis_indices[to_vis]].fname;
		int ff = -1;
		int ft = -1;
		int i;

		for (i = 0; i < g_app.favorites.count; ++i) {
			if (ff < 0 &&
			    _wcsicmp(g_app.favorites.tracks[i], fn_from) == 0)
				ff = i;
			if (ft < 0 &&
			    _wcsicmp(g_app.favorites.tracks[i], fn_to) == 0)
				ft = i;
		}
		if (ff >= 0 && ft >= 0 &&
		    win_favorites_move(&g_app.favorites, ff, ft)) {
			rebuild_visible_tracks();
			if (g_app.q_scope == Q_SCOPE_FAVORITES)
				sync_queue_tracks();
			InvalidateRect(g_app.hwnd, NULL, FALSE);
		}
		return;
	}
	do_move_track(g_app.vis_indices[from_vis], g_app.vis_indices[to_vis]);
}

static void do_rename_track(int idx)
{
	struct rename_bufs {
		wchar_t	input[WIN_PATH_CAP];
		wchar_t	clean[WIN_PATH_CAP];
		wchar_t	dir[WIN_PATH_CAP];
		wchar_t	new_fname[WIN_PATH_CAP];
		wchar_t	new_path[WIN_PATH_CAP];
		wchar_t	old_path[WIN_PATH_CAP];
		wchar_t	old_fname[WIN_PATH_CAP];
		wchar_t	old_title[WIN_PATH_CAP];
	} *b;
	const wchar_t *ext_dot;
	wchar_t ext_buf[32] = L".m4a";
	bool same_entry;
	bool was_playing;
	size_t in_len, ext_len;

	if (idx < 0 || idx >= g_app.track_count)
		return;
	b = calloc(1, sizeof(*b));
	if (!b)
		return;
	win_swprintf(b->old_path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	win_swprintf(b->old_fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
	win_swprintf(b->old_title, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].title);
	if (!win_open_rename_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				    b->old_title, b->input, WIN_PATH_CAP))
		goto out;
	idx = find_track(b->old_path);
	if (idx < 0)
		goto out;

	ext_dot = wcsrchr(b->old_fname, L'.');
	if (ext_dot && wcslen(ext_dot) < 30) {
		win_swprintf(ext_buf, 32, L"%ls", ext_dot);
		ext_buf[31] = L'\0';
	}

	in_len = wcslen(b->input);
	ext_len = wcslen(ext_buf);
	if (in_len > ext_len &&
	    _wcsicmp(b->input + in_len - ext_len, ext_buf) == 0)
		b->input[in_len - ext_len] = L'\0';

	win_sanitize_filename(b->input, b->clean, WIN_PATH_CAP);
	if (!b->clean[0]) {
		set_status(L"名称不能为空");
		goto out;
	}
	if (!win_audio_dir(b->dir, WIN_PATH_CAP))
		goto out;
	win_swprintf(b->new_fname, WIN_PATH_CAP, L"%ls%ls", b->clean, ext_buf);
	win_swprintf(b->new_path, WIN_PATH_CAP, L"%ls\\%ls",
		     b->dir, b->new_fname);
	if (wcscmp(b->new_path, b->old_path) == 0)
		goto out;

	same_entry = _wcsicmp(b->new_path, b->old_path) == 0;
	if (!same_entry && win_file_exists(b->new_path)) {
		set_status(L"已存在同名歌曲");
		goto out;
	}
	was_playing = g_app.playing[0] &&
		      _wcsicmp(g_app.playing, b->old_path) == 0;
	if (was_playing) {
		win_player_stop();
		clear_playback_state();
		sync_anim_timer();
	}
	if (!MoveFileW(b->old_path, b->new_path)) {
		set_status(L"重命名失败");
		goto out;
	}
	idx = find_track(b->old_path);
	if (idx >= 0)
		win_swprintf(g_app.tracks[idx].fname, WIN_PATH_CAP, L"%ls",
			     b->new_fname);
	win_audio_opt_rename_record(b->old_fname, b->new_fname);
	win_audio_fx_on_rename(b->old_fname, b->new_fname);
	win_meta_on_rename(b->old_fname, b->new_fname);
	win_covers_on_rename(b->old_fname, b->new_fname);
	win_lyrics_on_rename(b->old_fname, b->new_fname);
	win_playlists_on_track_rename(&g_app.playlists, b->old_fname,
				      b->new_fname);
	win_favorites_on_track_rename(&g_app.favorites, b->old_fname,
				      b->new_fname);
	win_queue_on_rename(&g_app.queue, b->old_path, b->new_path);
	clear_thumb_cache();
	save_current_track_order();
	scan_library();
	set_status(L"已重命名（封面、歌词与歌单已同步跟随）");
out:
	free(b);
}

static void do_export_track(int idx)
{
	wchar_t src_path[WIN_PATH_CAP] = { 0 };
	wchar_t src_fname[WIN_PATH_CAP] = { 0 };
	wchar_t dst[WIN_PATH_CAP] = { 0 };

	if (idx < 0 || idx >= g_app.track_count)
		return;
	win_swprintf(src_path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	win_swprintf(src_fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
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
	win_swprintf(param, WIN_PATH_CAP + 32, L"/select,\"%ls\"",
		   g_app.tracks[idx].path);
	param[WIN_PATH_CAP + 31] = L'\0';
	ShellExecuteW(g_app.hwnd, L"open", L"explorer.exe", param,
		      NULL, SW_SHOWNORMAL);
}

static void do_delete_track(int idx)
{
	bool was_playing;
	wchar_t path[WIN_PATH_CAP];
	wchar_t fname[WIN_PATH_CAP];
	wchar_t title[WIN_PATH_CAP];
	int i;

	if (idx < 0 || idx >= g_app.track_count)
		return;
	win_swprintf(path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	win_swprintf(fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
	win_swprintf(title, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].title);
	if (!win_open_delete_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg, title))
		return;
	idx = find_track(path);
	if (idx < 0)
		return;

	was_playing = g_app.playing[0] &&
		      _wcsicmp(g_app.playing, path) == 0;
	if (was_playing) {
		win_player_stop();
		clear_playback_state();
		sync_anim_timer();
	}
	if (!DeleteFileW(path)) {
		set_status(L"删除失败：文件可能正被占用");
		return;
	}
	win_audio_opt_remove_record(fname);
	win_audio_fx_on_delete(fname);
	win_meta_on_delete(fname);
	win_covers_on_delete(fname);
	win_lyrics_on_delete(fname);
	win_playlists_on_track_delete(&g_app.playlists, fname);
	win_favorites_on_track_delete(&g_app.favorites, fname);
	win_queue_on_delete(&g_app.queue, path);
	clear_thumb_cache();
	for (i = idx; i + 1 < g_app.track_count; ++i)
		g_app.tracks[i] = g_app.tracks[i + 1];
	--g_app.track_count;
	save_current_track_order();
	scan_library();
	set_status(L"已删除曲目");
}

/* ---------- 在线链接（支持裁剪）与本地音频导入 ---------- */

static void start_import_url_range(const wchar_t *url, double start_sec,
				   double end_sec)
{
	if (!url || !*url)
		return;
	if (g_app.importing) {
		set_status(L"已有导入任务在进行中");
		return;
	}
	g_app.importing = true;
	g_app.import_frac = 0.0;
	win_swprintf(g_app.import_text, 128, L"正在解析链接");
	if (!win_importer_start_ex(g_app.hwnd, url, start_sec, end_sec)) {
		g_app.importing = false;
		set_status(L"无法启动后台导入线程");
	} else {
		set_status(L"开始导入");
	}
}

struct local_imp_job {
	HWND	hwnd;
	wchar_t	src[WIN_PATH_CAP];
	wchar_t	dst[WIN_PATH_CAP];
};

struct local_imp_res {
	bool	ok;
	wchar_t	dst[WIN_PATH_CAP];
};

static DWORD WINAPI local_import_worker(LPVOID arg)
{
	struct local_imp_job *job = arg;
	struct local_imp_res *res = calloc(1, sizeof(*res));
	HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

	if (res) {
		if (CopyFileW(job->src, job->dst, FALSE)) {
			const wchar_t *dst_fn = wcsrchr(job->dst, L'\\');

			if (dst_fn)
				win_covers_extract_embedded(job->dst,
							    dst_fn + 1);
			res->ok = true;
			win_swprintf(res->dst, WIN_PATH_CAP, L"%ls", job->dst);
			res->dst[WIN_PATH_CAP - 1] = L'\0';
		}
		if (!PostMessageW(job->hwnd, WM_APP_LOCAL_IMPORT_DONE, 0,
				  (LPARAM)res))
			free(res);
	}
	if (SUCCEEDED(hr))
		CoUninitialize();
	free(job);
	return 0;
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
	struct local_imp_job *job;
	HANDLE th;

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
	win_swprintf(stem, WIN_PATH_CAP, L"%.*ls",
		   (int)(dot ? (dot - fname) : (ptrdiff_t)wcslen(fname)),
		   fname);
	win_sanitize_filename(stem, clean, WIN_PATH_CAP);
	if (!clean[0])
		win_swprintf(clean, WIN_PATH_CAP, L"audio");

	win_unique_audio_path(dir, clean, ext, dst, WIN_PATH_CAP);
	job = calloc(1, sizeof(*job));
	if (!job) {
		set_status(L"导入本地音频失败");
		return;
	}
	job->hwnd = g_app.hwnd;
	win_swprintf(job->src, WIN_PATH_CAP, L"%ls", src);
	job->src[WIN_PATH_CAP - 1] = L'\0';
	win_swprintf(job->dst, WIN_PATH_CAP, L"%ls", dst);
	job->dst[WIN_PATH_CAP - 1] = L'\0';
	set_status(L"正在导入本地音频…");
	th = CreateThread(NULL, 0, local_import_worker, job, 0, NULL);
	if (th) {
		CloseHandle(th);
	} else {
		free(job);
		set_status(L"无法启动本地导入线程");
	}
}

static void clear_batch_queue(void)
{
	win_importer_free_urls(g_app.batch_urls, g_app.batch_count);
	g_app.batch_urls = NULL;
	g_app.batch_count = 0;
	g_app.batch_cursor = 0;
}

static void start_next_batch_url(void)
{
	wchar_t msg[160];

	if (g_app.importing || g_app.batch_cursor >= g_app.batch_count)
		return;
	win_swprintf(msg, 160, L"批量导入中 (%d/%d)...",
		     g_app.batch_cursor + 1, g_app.batch_count);
	set_status(msg);
	start_import_url_range(g_app.batch_urls[g_app.batch_cursor++],
			       -1.0, -1.0);
}

static bool import_single_local_file_sync(const wchar_t *src, wchar_t *out_dst,
					  size_t dst_cap)
{
	wchar_t dir[WIN_PATH_CAP] = { 0 };
	wchar_t stem[WIN_PATH_CAP] = { 0 };
	wchar_t clean[WIN_PATH_CAP] = { 0 };
	const wchar_t *s1 = wcsrchr(src, L'\\');
	const wchar_t *s2 = wcsrchr(src, L'/');
	const wchar_t *fname = src;
	const wchar_t *dot;
	const wchar_t *ext;
	size_t dlen;

	if (s1 && s1 + 1 > fname)
		fname = s1 + 1;
	if (s2 && s2 + 1 > fname)
		fname = s2 + 1;
	if (!win_is_supported_audio(fname) || !win_audio_dir(dir, WIN_PATH_CAP))
		return false;
	dlen = wcslen(dir);
	if (_wcsnicmp(src, dir, dlen) == 0 &&
	    (src[dlen] == L'\\' || src[dlen] == L'/'))
		return false;
	dot = wcsrchr(fname, L'.');
	ext = (dot && dot[1]) ? dot + 1 : L"flac";
	win_swprintf(stem, WIN_PATH_CAP, L"%.*ls",
		     (int)(dot ? (dot - fname) : (ptrdiff_t)wcslen(fname)),
		     fname);
	win_sanitize_filename(stem, clean, WIN_PATH_CAP);
	if (!clean[0])
		win_swprintf(clean, WIN_PATH_CAP, L"audio");
	win_unique_audio_path(dir, clean, ext, out_dst, dst_cap);
	if (!CopyFileW(src, out_dst, FALSE))
		return false;
	{
		const wchar_t *dfn = wcsrchr(out_dst, L'\\');

		if (dfn)
			win_covers_extract_embedded(out_dst, dfn + 1);
	}
	return true;
}

static int import_dropped_dir_recursive(const wchar_t *dir_path, int depth)
{
	wchar_t pat[WIN_PATH_CAP];
	WIN32_FIND_DATAW fd;
	HANDLE hf;
	int added = 0;

	if (depth > 3 || win_swprintf(pat, WIN_PATH_CAP, L"%ls\\*", dir_path) <= 0)
		return 0;
	hf = FindFirstFileW(pat, &fd);
	if (hf == INVALID_HANDLE_VALUE)
		return 0;
	do {
		wchar_t child[WIN_PATH_CAP];
		wchar_t dst[WIN_PATH_CAP];

		if (wcscmp(fd.cFileName, L".") == 0 ||
		    wcscmp(fd.cFileName, L"..") == 0)
			continue;
		if (win_swprintf(child, WIN_PATH_CAP, L"%ls\\%ls",
				 dir_path, fd.cFileName) <= 0)
			continue;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			added += import_dropped_dir_recursive(child, depth + 1);
		else if (import_single_local_file_sync(child, dst, WIN_PATH_CAP))
			++added;
	} while (FindNextFileW(hf, &fd));
	FindClose(hf);
	return added;
}

static void handle_drop_files(HDROP hdrop)
{
	UINT n = DragQueryFileW(hdrop, 0xFFFFFFFFU, NULL, 0);
	UINT i;
	int added = 0;

	for (i = 0; i < n; ++i) {
		wchar_t path[WIN_PATH_CAP] = { 0 };
		DWORD attr;
		wchar_t dst[WIN_PATH_CAP];

		if (!DragQueryFileW(hdrop, i, path, WIN_PATH_CAP))
			continue;
		attr = GetFileAttributesW(path);
		if (attr == INVALID_FILE_ATTRIBUTES)
			continue;
		if (attr & FILE_ATTRIBUTE_DIRECTORY)
			added += import_dropped_dir_recursive(path, 0);
		else if (import_single_local_file_sync(path, dst, WIN_PATH_CAP))
			++added;
	}
	DragFinish(hdrop);
	if (added > 0) {
		wchar_t msg[96];

		scan_library();
		maybe_start_optimization();
		win_swprintf(msg, 96, L"拖拽导入完成：新增 %d 首本地音频", added);
		set_status(msg);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	} else {
		set_status(L"未发现可导入的新音频文件");
	}
}

static void open_import_dialog_flow(void)
{
	wchar_t text[1024] = { 0 };
	bool pick_local = false;
	double start_sec = -1.0;
	double end_sec = -1.0;
	wchar_t **urls = NULL;
	int ucnt = 0;

	if (!win_open_import_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				    text, 1024, &pick_local,
				    &start_sec, &end_sec)) {
		if (pick_local)
			do_import_local_audio();
		return;
	}
	win_importer_extract_all_urls(text, &urls, &ucnt);
	if (ucnt == 0) {
		set_status(L"未识别到受支持的链接（B站 / 抖音 / 快手 / YouTube / TikTok）");
		return;
	}
	/* 单链接且无手工裁剪时，自动探测 B 站多 P / YouTube 播放列表并批量排队 */
	if (ucnt == 1 && start_sec < 0.0 && end_sec < 0.0) {
		wchar_t **exp_urls = NULL;
		int exp_cnt = 0;

		win_importer_expand_playlist(urls[0], &exp_urls, &exp_cnt);
		if (exp_cnt > 1) {
			wchar_t q[160];

			win_swprintf(q, 160,
				     L"检测到多 P / 播放列表（共 %d 项），是否全部批量导入？\n选“否”仅导入当前单个视频。",
				     exp_cnt);
			if (MessageBoxW(g_app.hwnd, q, L"批量导入确认",
					MB_YESNO | MB_ICONQUESTION) == IDYES) {
				win_importer_free_urls(urls, ucnt);
				urls = exp_urls;
				ucnt = exp_cnt;
			} else {
				win_importer_free_urls(exp_urls, exp_cnt);
			}
		}
	}
	if (ucnt == 1) {
		start_import_url_range(urls[0], start_sec, end_sec);
		win_importer_free_urls(urls, ucnt);
		return;
	}
	clear_batch_queue();
	g_app.batch_urls = urls;
	g_app.batch_count = ucnt;
	g_app.batch_cursor = 0;
	start_next_batch_url();
}

/* ---------- 设置窗口回调 ---------- */

static void on_settings_changed(bool wp_changed, bool persist, void *ctx)
{
	(void)ctx;
	recompute_active_palette();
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

static void apply_playback_speed(double speed)
{
	wchar_t sbuf[16];
	wchar_t buf[64];

	g_app.cfg.playback_speed = speed;
	win_settings_save(&g_app.cfg);
	win_player_set_speed((float)speed);
	format_speed_label(sbuf, 16, speed);
	win_swprintf(buf, 64, L"播放倍速已设为 %ls", sbuf);
	buf[63] = L'\0';
	set_status(buf);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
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
	if (minutes == -1) {
		KillTimer(g_app.hwnd, TIMER_SLEEP_ID);
		g_app.sleep_remaining_sec = 0;
		g_app.sleep_selected_min = -1;
		g_app.sleep_after_current = true;
		set_status(L"已设为播完当前曲目后自动暂停");
	} else if (minutes <= 0) {
		g_app.sleep_remaining_sec = 0;
		g_app.sleep_selected_min = 0;
		g_app.sleep_after_current = false;
		KillTimer(g_app.hwnd, TIMER_SLEEP_ID);
		set_status(L"已关闭定时停止");
	} else {
		g_app.sleep_after_current = false;
		g_app.sleep_remaining_sec = minutes * 60;
		g_app.sleep_selected_min = minutes;
		SetTimer(g_app.hwnd, TIMER_SLEEP_ID, TIMER_SLEEP_MS, NULL);
		win_swprintf(buf, 64, L"已开启定时停止：%d 分钟", minutes);
		buf[63] = L'\0';
		set_status(buf);
	}
	refresh_settings_snapshot();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void on_optimize_changed(bool enabled, void *ctx)
{
	(void)ctx;
	g_app.cfg.optimize_audio = enabled;
	win_settings_save(&g_app.cfg);
	if (enabled) {
		set_status(L"已开启自动曲库体积优化");
		maybe_start_optimization();
	} else {
		win_audio_opt_request_stop();
		set_status(L"已关闭自动曲库体积优化");
	}
}

static void on_bitrate_changed(int kbps, void *ctx)
{
	wchar_t buf[64];

	(void)ctx;
	g_app.cfg.audio_bitrate_kbps = kbps;
	win_audio_opt_set_bitrate(kbps);
	win_settings_save(&g_app.cfg);
	win_swprintf(buf, 64, L"音频压缩码率已设为 %d kbps", kbps);
	set_status(buf);
}

static void on_tray_changed(bool enabled, void *ctx)
{
	(void)ctx;
	g_app.cfg.minimize_to_tray = enabled;
	win_settings_save(&g_app.cfg);
	sync_tray_icon(enabled);
	set_status(enabled ? L"关闭窗口时将最小化到系统托盘"
			   : L"关闭窗口时将直接退出程序");
}

static void on_hotkeys_changed(bool enabled, void *ctx)
{
	(void)ctx;
	g_app.cfg.global_hotkeys = enabled;
	win_settings_save(&g_app.cfg);
	sync_global_hotkeys(enabled);
	set_status(enabled ? L"已启用全局媒体快捷键（Ctrl+Alt+Space / ← / →）"
			   : L"已关闭全局媒体快捷键");
}

static void on_import_local_cb(void *ctx)
{
	(void)ctx;
	do_import_local_audio();
}

static void on_import_local_folder_cb(void *ctx)
{
	wchar_t dir[WIN_PATH_CAP] = { 0 };
	int added;

	(void)ctx;
	if (!win_pick_folder(g_app.hwnd, dir, WIN_PATH_CAP))
		return;
	added = import_dropped_dir_recursive(dir, 0);
	if (added > 0) {
		wchar_t msg[128];

		scan_library();
		maybe_start_optimization();
		win_swprintf(msg, 128, L"整夹扫描导入完成：新增 %d 首本地音频",
			     added);
		set_status(msg);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	} else {
		set_status(L"所选文件夹未发现可导入的新音频文件");
	}
}

static void on_eq_changed_cb(bool enabled, int preset, const int bands[5],
			     void *ctx)
{
	int i;

	(void)ctx;
	g_app.cfg.eq_enabled = enabled;
	g_app.cfg.eq_preset = preset;
	if (bands) {
		for (i = 0; i < 5; ++i)
			g_app.cfg.eq_bands[i] = bands[i];
	}
	win_settings_save(&g_app.cfg);
	win_player_set_eq(g_app.cfg.eq_enabled, g_app.cfg.eq_bands);
	set_status(enabled ? L"已启用原生 5 段均衡器" : L"已关闭原生 5 段均衡器");
}

static void on_export_stats_poster_cb(void *ctx)
{
	struct win_stats_summary *st = calloc(1, sizeof(*st));
	wchar_t dst[WIN_PATH_CAP] = { 0 };

	(void)ctx;
	if (!st)
		return;
	flush_listen_stats();
	win_meta_get_summary(st);
	if (win_pick_save_png(g_app.hwnd, L"LumiGTK-听歌足迹海报.png",
			      dst, WIN_PATH_CAP)) {
		if (win_poster_export_stats(dst, st, &g_app.pal_base))
			set_status(L"已导出 M3 莫奈听歌足迹海报 PNG");
		else
			set_status(L"导出足迹海报 PNG 失败");
	}
	free(st);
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
	freed = win_clear_temp_cache() + win_covers_gc_orphans() +
		win_playlists_gc_orphans();
	refresh_settings_snapshot();
	if (freed == 0) {
		set_status(L"当前无临时缓存可清理");
	} else if (freed >= 1024ULL * 1024ULL) {
		win_swprintf(buf, 96, L"已清理临时缓存 %.1f MB",
			   (double)freed / (1024.0 * 1024.0));
		set_status(buf);
	} else {
		win_swprintf(buf, 96, L"已清理临时缓存 %.1f KB",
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

static void do_toggle_mini_mode(void)
{
	if (!g_app.hwnd)
		return;
	if (!g_app.mini_mode) {
		RECT cur;
		float sc = dpi_scale(g_app.hwnd);
		int mw = (int)(440 * sc);
		int mh = (int)(210 * sc);
		int sw = GetSystemMetrics(SM_CXSCREEN);

		GetWindowRect(g_app.hwnd, &cur);
		g_app.saved_normal_rc = cur;
		g_app.mini_mode = true;
		g_app.now_playing_open = false;
		SetWindowPos(g_app.hwnd, HWND_TOPMOST, sw - mw - 24, 48,
			     mw, mh, SWP_SHOWWINDOW);
		set_status(L"已切换至迷你贴边模式（再次点击或按 Esc 还原）");
	} else {
		RECT r = g_app.saved_normal_rc;

		g_app.mini_mode = false;
		SetWindowPos(g_app.hwnd,
			     g_app.cfg.always_on_top ? HWND_TOPMOST
						     : HWND_NOTOPMOST,
			     r.left, r.top, r.right - r.left, r.bottom - r.top,
			     SWP_SHOWWINDOW);
		set_status(L"已还原标准窗口模式");
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_open_stats_summary(void)
{
	struct win_stats_summary *st = calloc(1, sizeof(*st));
	wchar_t *msg = calloc(2048, sizeof(*msg));
	size_t off = 0;
	int i;

	if (!st || !msg) {
		free(st);
		free(msg);
		return;
	}
	flush_listen_stats();
	win_meta_get_summary(st);
	off += (size_t)win_swprintf(
		msg, 2048,
		L"纯本地听歌足迹（零数据上传）\n\n"
		L"累计有效播放：%llu 次\n"
		L"累计聆听时长：%llu 分钟 (%llu 秒)\n"
		L"已记录曲目数：%d 首\n",
		(unsigned long long)st->total_plays,
		(unsigned long long)(st->total_listen_sec / 60ULL),
		(unsigned long long)st->total_listen_sec,
		st->tracked_songs);
	if (st->top_count > 0) {
		off += (size_t)win_swprintf(msg + off, 2048 - off,
					    L"\n最常听 Top %d：\n",
					    st->top_count);
		for (i = 0; i < st->top_count && off + 96 < 2048; ++i) {
			wchar_t title[WIN_PATH_CAP];
			const wchar_t *dot;

			win_swprintf(title, WIN_PATH_CAP, L"%ls",
				     st->top[i].fname);
			dot = wcsrchr(title, L'.');
			if (dot && dot > title)
				*(wchar_t *)dot = L'\0';
			off += (size_t)win_swprintf(
				msg + off, 2048 - off,
				L"%d. %ls — %u 次 (%llu 分)\n",
				i + 1, title, st->top[i].play_count,
				(unsigned long long)(st->top[i].listen_sec /
						     60ULL));
		}
	}
	MessageBoxW(g_app.hwnd, msg, L"LumiGTK 本地听歌足迹",
		    MB_OK | MB_ICONINFORMATION);
	free(msg);
	free(st);
}

static void do_open_lan_sync_flow(void)
{
	struct win_sync_server_info info;
	wchar_t prompt[512];
	int choice;

	win_sync_server_status(&info);
	if (info.running) {
		win_swprintf(prompt, 512,
			     L"本机 LumiSync 局域网同步服务正在运行！\n\n"
			     L"局域网地址：%ls\n"
			     L"6 位配对码：%ls\n\n"
			     L"另一台设备（Windows / Linux / Android）输入以上地址与配对码即可增量同步曲目、封面、歌词与标签。\n\n"
			     L"点击“是”停止共享服务，“否”保持后台运行。",
			     info.endpoint, info.pin);
		if (MessageBoxW(g_app.hwnd, prompt, L"局域网同步服务运行中",
				MB_YESNO | MB_ICONINFORMATION) == IDYES) {
			win_sync_server_stop();
			set_status(L"已停止局域网同步服务");
		}
		return;
	}
	choice = MessageBoxW(
		g_app.hwnd,
		L"LumiSync 局域网零云端增量同步：\n\n"
		L"· 点“是”：作为发送端开启本机同步服务（生成局域网 IP:端口 与 6 位配对码）\n"
		L"· 点“否”：作为接收端连接局域网内的另一台 LumiGTK 设备增量拉取\n"
		L"· 点“取消”：关闭",
		L"局域网互传同步", MB_YESNOCANCEL | MB_ICONQUESTION);
	if (choice == IDYES) {
		if (win_sync_server_start(&info)) {
			win_swprintf(prompt, 512,
				     L"局域网同步服务已启动！\n\n"
				     L"请在另一台设备输入：\n"
				     L"地址：%ls\n"
				     L"配对码：%ls\n\n"
				     L"（服务将在后台持续运行，再次点击“局域网同步”或退出程序时停止）",
				     info.endpoint, info.pin);
			set_status(L"局域网同步服务已启动");
			MessageBoxW(g_app.hwnd, prompt, L"局域网同步就绪",
				    MB_OK | MB_ICONINFORMATION);
		} else {
			set_status(L"启动局域网同步服务失败");
		}
	} else if (choice == IDNO) {
		struct win_sync_peer peers[WIN_SYNC_MAX_PEERS];
		int pcnt;
		wchar_t host_port[128] = { 0 };
		wchar_t pin[32] = { 0 };
		wchar_t dlg_title[256] =
			L"输入对方局域网地址 (如 192.168.1.5:38500)";

		pcnt = win_sync_discover_peers(peers, WIN_SYNC_MAX_PEERS, 500);
		if (pcnt > 0) {
			win_swprintf(host_port, 128, L"%ls",
				     peers[0].endpoint);
			win_swprintf(dlg_title, 256,
				     L"发现 %d 台设备（已预填 %ls）",
				     pcnt, peers[0].name);
		}
		if (!win_open_name_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
					  dlg_title, host_port, host_port, 128))
			return;
		if (!win_open_name_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
					  L"输入对方 6 位配对码 (PIN)",
					  L"", pin, 32))
			return;
		if (!win_sync_pull_async(g_app.hwnd, host_port, pin)) {
			set_status(L"地址或 6 位配对码格式无效（仅允许局域网 IP）");
			return;
		}
		set_status(L"正在从局域网设备增量同步…");
	}
}

struct win_bak_job {
	HWND	hwnd;
	wchar_t	path[WIN_PATH_CAP];
	bool	is_export;
	bool	include_audio;
};

struct win_bak_done_res {
	bool	is_export;
	bool	ok;
	int	count;
	wchar_t	err[256];
};

static volatile LONG g_bak_inflight;

static DWORD WINAPI backup_worker_proc(LPVOID arg)
{
	struct win_bak_job *job = arg;
	struct win_bak_done_res *res = calloc(1, sizeof(*res));

	if (res) {
		res->is_export = job->is_export;
		if (job->is_export)
			res->ok = win_backup_export(job->path,
						    job->include_audio,
						    &res->count,
						    res->err, 256);
		else
			res->ok = win_backup_import(job->path, &res->count,
						    res->err, 256);
		if (!PostMessageW(job->hwnd, WM_APP_BACKUP_DONE, 0,
				  (LPARAM)res))
			free(res);
	}
	InterlockedExchange(&g_bak_inflight, 0);
	free(job);
	return 0;
}

static void start_backup_job(bool is_export, const wchar_t *path,
			     bool include_audio)
{
	struct win_bak_job *job;
	HANDLE th;

	if (InterlockedCompareExchange(&g_bak_inflight, 1, 0) != 0) {
		set_status(L"已有备份任务正在进行中，请稍候…");
		return;
	}
	job = calloc(1, sizeof(*job));
	if (!job) {
		InterlockedExchange(&g_bak_inflight, 0);
		return;
	}
	job->hwnd = g_app.hwnd;
	win_swprintf(job->path, WIN_PATH_CAP, L"%ls", path);
	job->is_export = is_export;
	job->include_audio = include_audio;
	th = CreateThread(NULL, 0, backup_worker_proc, job, 0, NULL);
	if (!th) {
		free(job);
		InterlockedExchange(&g_bak_inflight, 0);
		set_status(L"无法启动备份工作线程");
		return;
	}
	CloseHandle(th);
	set_status(is_export ? L"正在后台打包导出迁移包…"
			     : L"正在后台校验并恢复迁移包…");
}

static void do_export_backup_flow(void)
{
	wchar_t dst[WIN_PATH_CAP] = { 0 };
	int inc;

	inc = MessageBoxW(
		g_app.hwnd,
		L"导出跨端迁移包 (.lumibak，Windows / Linux / Android 互通)：\n\n"
		L"· 点“是”：完整迁移包（包含所有本地音频 + 歌单/收藏/封面/歌词/标签/设置）\n"
		L"· 点“否”：轻量迁移包（仅歌单/收藏/封面/歌词/标签/设置，不含音频）",
		L"导出迁移备份包", MB_YESNOCANCEL | MB_ICONQUESTION);
	if (inc == IDCANCEL)
		return;
	if (!win_pick_backup_save(g_app.hwnd, dst, WIN_PATH_CAP))
		return;
	flush_listen_stats();
	win_settings_save(&g_app.cfg);
	start_backup_job(true, dst, inc == IDYES);
}

static void do_import_backup_flow(void)
{
	wchar_t src[WIN_PATH_CAP] = { 0 };

	if (!win_pick_backup_open(g_app.hwnd, src, WIN_PATH_CAP))
		return;
	start_backup_job(false, src, false);
}

static void do_check_update_flow(void)
{
	if (!win_update_check_async(g_app.hwnd)) {
		set_status(L"无法启动更新检查线程");
		return;
	}
	set_status(L"正在连接官方服务器检查更新…");
}

static void do_edit_track_tags(int idx)
{
	wchar_t cur_tags[WIN_META_MAX_TAGS_TEXT] = { 0 };
	wchar_t new_tags[WIN_META_MAX_TAGS_TEXT] = { 0 };
	wchar_t fname[WIN_PATH_CAP];

	if (idx < 0 || idx >= g_app.track_count)
		return;
	win_swprintf(fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
	win_meta_get_tags(fname, cur_tags, WIN_META_MAX_TAGS_TEXT);
	if (!win_open_name_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"编辑曲目标签（逗号分隔，如：鸣潮,纯音乐）",
				  cur_tags, new_tags, WIN_META_MAX_TAGS_TEXT))
		return;
	win_meta_set_tags(fname, new_tags);
	rebuild_visible_tracks();
	set_status(new_tags[0] ? L"已更新曲目标签（搜索框输入 #标签名 可筛选）"
			       : L"已清除该曲目标签");
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static bool parse_mmss_or_sec(const wchar_t *s, double *out)
{
	int m = 0;
	double sec = 0.0;

	if (!s || !*s)
		return false;
	if (wcschr(s, L':')) {
		if (swscanf(s, L"%d:%lf", &m, &sec) == 2 && m >= 0 &&
		    sec >= 0.0) {
			*out = (double)m * 60.0 + sec;
			return true;
		}
		return false;
	}
	{
		wchar_t *end = NULL;
		double v = wcstod(s, &end);

		if (end && end != s && v >= 0.0) {
			*out = v;
			return true;
		}
	}
	return false;
}

static void do_trim_track_dialog(int idx)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t fname[WIN_PATH_CAP];
	wchar_t init_range[64] = L"0:00-";
	wchar_t range_buf[64] = { 0 };
	wchar_t *dash;
	double st = 0.0;
	double ed = 0.0;
	bool was_playing;

	if (idx < 0 || idx >= g_app.track_count)
		return;
	win_swprintf(path, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].path);
	win_swprintf(fname, WIN_PATH_CAP, L"%ls", g_app.tracks[idx].fname);
	if (g_app.playing[0] && _wcsicmp(g_app.playing, path) == 0 &&
	    g_app.last_dur > 0) {
		int tot = (int)(g_app.last_dur / 1000000000LL);
		int cur_s = g_app.last_pos > 0
			    ? (int)(g_app.last_pos / 1000000000LL) : 0;

		win_swprintf(init_range, 64, L"%d:%02d-%d:%02d",
			     cur_s / 60, cur_s % 60, tot / 60, tot % 60);
	}
	if (!win_open_name_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				  L"无损裁剪起止时间（格式 分:秒-分:秒，如 0:05-3:40）",
				  init_range, range_buf, 64))
		return;
	dash = wcschr(range_buf, L'-');
	if (!dash) {
		set_status(L"格式无效：请输入 起-止，例如 0:05-3:40");
		return;
	}
	*dash++ = L'\0';
	if (!parse_mmss_or_sec(range_buf, &st) ||
	    !parse_mmss_or_sec(dash, &ed) || ed <= st + 0.5) {
		set_status(L"裁剪起止时间无效（结束须大于起始 0.5 秒以上）");
		return;
	}
	was_playing = g_app.playing[0] && _wcsicmp(g_app.playing, path) == 0;
	if (was_playing) {
		win_player_stop();
		clear_playback_state();
		sync_anim_timer();
	}
	if (!win_audio_fx_trim_async(g_app.hwnd, path, fname, st, ed)) {
		set_status(L"无法启动无损裁剪线程");
		return;
	}
	set_status(L"正在毫秒级无损裁剪音频…");
}

static void do_shift_current_lyrics(int delta_ms)
{
	int cur = find_track(g_app.playing);
	int new_off = 0;
	wchar_t msg[96];

	if (cur < 0 || g_app.lyrics.count <= 0)
		return;
	if (!win_lyrics_shift_offset(g_app.tracks[cur].path,
				     g_app.tracks[cur].fname, delta_ms,
				     &new_off)) {
		set_status(L"无法写入歌词时间偏移");
		return;
	}
	win_lyrics_free(&g_app.lyrics);
	win_lyrics_load(g_app.tracks[cur].path, g_app.tracks[cur].fname,
			&g_app.lyrics);
	sync_float_lyrics_now();
	win_swprintf(msg, 96, L"歌词时间偏移已调整为 %+.1fs",
		     (double)new_off / 1000.0);
	set_status(msg);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void on_replay_gain_changed_cb(bool enabled, void *ctx)
{
	int cur = find_track(g_app.playing);

	(void)ctx;
	g_app.cfg.replay_gain = enabled;
	win_settings_save(&g_app.cfg);
	apply_track_audio_fx(cur);
	set_status(enabled ? L"已开启响度均衡 (ReplayGain)"
			   : L"已关闭响度均衡");
}

static void on_audio_reactive_changed_cb(bool enabled, void *ctx)
{
	(void)ctx;
	g_app.cfg.audio_reactive = enabled;
	win_settings_save(&g_app.cfg);
	set_status(enabled ? L"已开启实时音频能量律动"
			   : L"已切回平滑正弦波浪");
}

static void on_crossfade_changed_cb(int ms, void *ctx)
{
	wchar_t msg[96];

	(void)ctx;
	g_app.cfg.crossfade_ms = ms;
	win_settings_save(&g_app.cfg);
	if (ms <= 0)
		set_status(L"已关闭切歌淡入淡出");
	else {
		win_swprintf(msg, 96, L"切歌柔和淡入已设为 %.1f 秒",
			     (double)ms / 1000.0);
		set_status(msg);
	}
}

static void on_desktop_lyrics_lock_changed_cb(bool locked, void *ctx)
{
	(void)ctx;
	g_app.cfg.desktop_lyrics_locked = locked;
	win_settings_save(&g_app.cfg);
	win_float_lrc_set_locked(locked);
	refresh_settings_snapshot();
	set_status(locked ? L"桌面歌词已锁定（左键穿透，右键可随时解锁）"
			  : L"桌面歌词已解锁，可自由拖动");
}

static void on_desktop_lyrics_changed_cb(bool enabled, void *ctx)
{
	(void)ctx;
	g_app.cfg.desktop_lyrics = enabled;
	win_settings_save(&g_app.cfg);
	win_float_lrc_show(g_app.hwnd, enabled,
			   g_app.cfg.desktop_lyrics_locked);
	if (enabled)
		sync_float_lyrics_now();
	refresh_settings_snapshot();
	set_status(enabled ? L"已开启桌面悬浮歌词条（右键可锁定或解锁）"
			   : L"已隐藏桌面悬浮歌词条");
}

static void on_toggle_mini_cb(void *ctx) { (void)ctx; do_toggle_mini_mode(); }
static void on_open_stats_cb(void *ctx) { (void)ctx; do_open_stats_summary(); }
static void on_open_lan_sync_cb(void *ctx) { (void)ctx; do_open_lan_sync_flow(); }
static void on_export_backup_cb(void *ctx) { (void)ctx; do_export_backup_flow(); }
static void on_import_backup_cb(void *ctx) { (void)ctx; do_import_backup_flow(); }
static void on_check_update_cb(void *ctx) { (void)ctx; do_check_update_flow(); }

static void do_ab_set_a(void)
{
	int64_t pos_ms;

	if (!g_app.playing[0] || g_app.last_dur <= 0)
		return;
	pos_ms = g_app.last_pos / 1000000LL;
	if (g_app.ab_a_ms >= 0 && g_app.ab_b_ms > g_app.ab_a_ms) {
		g_app.ab_a_ms = -1;
		g_app.ab_b_ms = -1;
		set_status(L"已清除 A-B 复读区间");
	} else {
		wchar_t msg[96];

		g_app.ab_a_ms = pos_ms;
		if (g_app.ab_b_ms >= 0 && g_app.ab_b_ms <= g_app.ab_a_ms + 300)
			g_app.ab_b_ms = -1;
		win_swprintf(msg, 96, L"已设定 A 点：%02d:%02d",
			     (int)(pos_ms / 60000LL),
			     (int)((pos_ms / 1000LL) % 60LL));
		set_status(msg);
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_ab_set_b(void)
{
	int64_t pos_ms;
	wchar_t msg[128];

	if (!g_app.playing[0] || g_app.last_dur <= 0)
		return;
	pos_ms = g_app.last_pos / 1000000LL;
	if (g_app.ab_a_ms < 0)
		g_app.ab_a_ms = 0;
	if (pos_ms <= g_app.ab_a_ms + 300) {
		set_status(L"B 点须晚于 A 点 0.3 秒以上");
		return;
	}
	g_app.ab_b_ms = pos_ms;
	win_swprintf(msg, 128, L"A-B 复读生效：%02d:%02d - %02d:%02d",
		     (int)(g_app.ab_a_ms / 60000LL),
		     (int)((g_app.ab_a_ms / 1000LL) % 60LL),
		     (int)(g_app.ab_b_ms / 60000LL),
		     (int)((g_app.ab_b_ms / 1000LL) % 60LL));
	set_status(msg);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void do_ab_trim(int cur)
{
	wchar_t path[WIN_PATH_CAP];
	wchar_t fname[WIN_PATH_CAP];
	double st, ed;

	if (cur < 0 || cur >= g_app.track_count ||
	    g_app.ab_a_ms < 0 || g_app.ab_b_ms <= g_app.ab_a_ms + 500) {
		set_status(L"请先设定有效的 A 点与 B 点后再一键裁剪");
		return;
	}
	win_swprintf(path, WIN_PATH_CAP, L"%ls", g_app.tracks[cur].path);
	win_swprintf(fname, WIN_PATH_CAP, L"%ls", g_app.tracks[cur].fname);
	st = (double)g_app.ab_a_ms / 1000.0;
	ed = (double)g_app.ab_b_ms / 1000.0;
	win_player_stop();
	clear_playback_state();
	g_app.ab_a_ms = -1;
	g_app.ab_b_ms = -1;
	sync_anim_timer();
	if (!win_audio_fx_trim_async(g_app.hwnd, path, fname, st, ed))
		set_status(L"无法启动无损裁剪线程");
	else
		set_status(L"正在按 A-B 区间无损裁剪音频…");
}

static void do_export_lyrics_poster(int cur)
{
	wchar_t def_name[WIN_PATH_CAP];
	wchar_t dst[WIN_PATH_CAP] = { 0 };
	const wchar_t *lines[4] = { 0 };
	int lcnt = 0;

	if (cur < 0 || cur >= g_app.track_count)
		return;
	if (g_app.lyrics.count > 0) {
		int ai = win_lyrics_active_index(&g_app.lyrics,
						 g_app.last_pos / 1000000LL);
		int start = ai > 0 ? ai - 1 : 0;
		int i;

		for (i = start; i < g_app.lyrics.count && lcnt < 4; ++i)
			lines[lcnt++] = g_app.lyrics.lines[i].text;
	}
	if (lcnt == 0) {
		lines[0] = g_app.tracks[cur].title;
		lcnt = 1;
	}
	win_swprintf(def_name, WIN_PATH_CAP, L"%ls-歌词卡片.png",
		     g_app.tracks[cur].title);
	if (!win_pick_save_png(g_app.hwnd, def_name, dst, WIN_PATH_CAP))
		return;
	if (win_poster_export_lyrics(dst, g_app.tracks[cur].title,
				     g_app.cover_path, lines, lcnt,
				     &g_app.pal_np))
		set_status(L"已导出 M3 莫奈歌词分享卡片 PNG");
	else
		set_status(L"导出歌词分享卡片 PNG 失败");
}

static void do_edit_current_lyrics(int cur)
{
	wchar_t *raw;
	wchar_t *edited = NULL;

	if (cur < 0 || cur >= g_app.track_count)
		return;
	raw = win_lyrics_read_raw(g_app.tracks[cur].path,
				  g_app.tracks[cur].fname);
	if (win_open_lyrics_editor(g_app.hwnd, &g_app.gfx, &g_app.cfg,
				   g_app.tracks[cur].title, raw ? raw : L"",
				   &edited)) {
		if (edited && win_lyrics_save_raw(g_app.tracks[cur].fname,
						  edited)) {
			win_lyrics_free(&g_app.lyrics);
			if (win_lyrics_load(g_app.tracks[cur].path,
					    g_app.tracks[cur].fname,
					    &g_app.lyrics))
				g_app.np_show_lyrics = true;
			sync_float_lyrics_now();
			set_status(L"已保存应用内编辑的同步歌词");
		} else {
			set_status(L"保存歌词失败");
		}
		free(edited);
	}
	free(raw);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void clear_batch_lrc_queue(void)
{
	free(g_app.batch_lrc_fnames);
	g_app.batch_lrc_fnames = NULL;
	g_app.batch_lrc_count = 0;
	g_app.batch_lrc_cursor = 0;
}

static void start_next_batch_lyrics(void)
{
	while (g_app.batch_lrc_cursor < g_app.batch_lrc_count) {
		int ti = find_track_by_fname(
			g_app.batch_lrc_fnames[g_app.batch_lrc_cursor++]);

		if (ti >= 0) {
			wchar_t msg[128];

			win_swprintf(msg, 128, L"批量匹配歌词 (%d/%d)…",
				     g_app.batch_lrc_cursor,
				     g_app.batch_lrc_count);
			set_status(msg);
			do_fetch_online_lyrics(ti);
			return;
		}
	}
	clear_batch_lrc_queue();
}

static void execute_batch_action(int btn_idx)
{
	int sel_cnt = count_multi_sel();
	int i;

	if (btn_idx == 0) {
		/* 全选 / 全不选当前可见项 */
		bool all_on = true;

		ensure_multi_sel_cap();
		for (i = 0; i < g_app.vis_count; ++i) {
			int ti = g_app.vis_indices[i];

			if (ti >= 0 && ti < g_app.multi_cap &&
			    !g_app.multi_sel[ti]) {
				all_on = false;
				break;
			}
		}
		for (i = 0; i < g_app.vis_count; ++i) {
			int ti = g_app.vis_indices[i];

			if (ti >= 0 && ti < g_app.multi_cap)
				g_app.multi_sel[ti] = !all_on;
		}
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	if (btn_idx == 5) {
		/* 退出多选 */
		g_app.multi_mode = false;
		clear_multi_sel();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	if (sel_cnt <= 0) {
		set_status(L"请先勾选至少一首曲目");
		return;
	}
	if (btn_idx == 1) {
		/* 批量加入歌单（或新建歌单） */
		wchar_t pl_name[128] = { 0 };
		int pl_idx = -1;
		int added = 0;
		wchar_t msg[128];

		if (g_app.playlists.count > 0)
			win_swprintf(pl_name, 128, L"%ls",
				     g_app.playlists.items[0].name);
		if (!win_open_name_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
					  L"批量加入歌单（输入已有歌单名或新名称）",
					  pl_name, pl_name, 128))
			return;
		for (i = 0; i < g_app.playlists.count; ++i) {
			if (_wcsicmp(g_app.playlists.items[i].name,
				     pl_name) == 0) {
				pl_idx = i;
				break;
			}
		}
		if (pl_idx < 0)
			pl_idx = win_playlists_create(&g_app.playlists,
						      pl_name);
		if (pl_idx < 0)
			return;
		for (i = 0; i < g_app.track_count && i < g_app.multi_cap; ++i) {
			if (g_app.multi_sel[i] &&
			    win_playlists_add_track(&g_app.playlists, pl_idx,
						    g_app.tracks[i].fname) == 1)
				++added;
		}
		if (g_app.q_scope == Q_SCOPE_PLAYLIST)
			sync_queue_tracks();
		win_swprintf(msg, 128, L"已将 %d 首曲目加入歌单“%ls”",
			     added, g_app.playlists.items[pl_idx].name);
		set_status(msg);
	} else if (btn_idx == 2) {
		/* 批量设标签 */
		wchar_t tags[WIN_META_MAX_TAGS_TEXT] = { 0 };
		wchar_t msg[128];
		int cnt = 0;

		if (!win_open_name_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
					  L"批量设置标签（逗号分隔，空串则清除）",
					  L"", tags, WIN_META_MAX_TAGS_TEXT))
			return;
		for (i = 0; i < g_app.track_count && i < g_app.multi_cap; ++i) {
			if (g_app.multi_sel[i]) {
				win_meta_set_tags(g_app.tracks[i].fname, tags);
				++cnt;
			}
		}
		rebuild_visible_tracks();
		win_swprintf(msg, 128, L"已批量更新 %d 首曲目标签", cnt);
		set_status(msg);
	} else if (btn_idx == 3) {
		/* 批量在线匹配歌词 */
		if (g_app.fetching_lyrics) {
			set_status(L"正在匹配歌词，请稍候…");
			return;
		}
		clear_batch_lrc_queue();
		g_app.batch_lrc_fnames = calloc(
			(size_t)sel_cnt, sizeof(*g_app.batch_lrc_fnames));
		if (!g_app.batch_lrc_fnames)
			return;
		for (i = 0; i < g_app.track_count && i < g_app.multi_cap; ++i) {
			if (g_app.multi_sel[i] &&
			    g_app.batch_lrc_count < sel_cnt) {
				win_swprintf(
					g_app.batch_lrc_fnames[
						g_app.batch_lrc_count++],
					WIN_PATH_CAP, L"%ls",
					g_app.tracks[i].fname);
			}
		}
		start_next_batch_lyrics();
	} else if (btn_idx == 4) {
		/* 批量删除 */
		wchar_t label[96];
		wchar_t msg[96];
		int deleted = 0;

		win_swprintf(label, 96, L"所选 %d 首曲目", sel_cnt);
		if (!win_open_delete_dialog(g_app.hwnd, &g_app.gfx, &g_app.cfg,
					    label))
			return;
		for (i = g_app.track_count - 1; i >= 0; --i) {
			if (i >= g_app.multi_cap || !g_app.multi_sel[i])
				continue;
			if (g_app.playing[0] &&
			    _wcsicmp(g_app.playing, g_app.tracks[i].path) == 0) {
				win_player_stop();
				clear_playback_state();
				sync_anim_timer();
			}
			if (DeleteFileW(g_app.tracks[i].path)) {
				win_audio_opt_remove_record(
					g_app.tracks[i].fname);
				win_audio_fx_on_delete(g_app.tracks[i].fname);
				win_meta_on_delete(g_app.tracks[i].fname);
				win_covers_on_delete(g_app.tracks[i].fname);
				win_lyrics_on_delete(g_app.tracks[i].fname);
				win_playlists_on_track_delete(
					&g_app.playlists,
					g_app.tracks[i].fname);
				win_favorites_on_track_delete(
					&g_app.favorites,
					g_app.tracks[i].fname);
				win_queue_on_delete(&g_app.queue,
						    g_app.tracks[i].path);
				++deleted;
			}
		}
		g_app.multi_mode = false;
		clear_multi_sel();
		clear_thumb_cache();
		scan_library();
		save_current_track_order();
		win_swprintf(msg, 96, L"已批量删除 %d 首曲目", deleted);
		set_status(msg);
	}
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void open_settings_window(void)
{
	struct win_settings_info info;
	struct win_settings_callbacks cbs = { 0 };

	build_settings_info(&info);
	cbs.on_changed = on_settings_changed;
	cbs.on_keep_screen_changed = on_keep_screen_changed;
	cbs.on_sleep_timer_select = on_sleep_timer_select;
	cbs.on_optimize_changed = on_optimize_changed;
	cbs.on_bitrate_changed = on_bitrate_changed;
	cbs.on_tray_changed = on_tray_changed;
	cbs.on_hotkeys_changed = on_hotkeys_changed;
	cbs.on_replay_gain_changed = on_replay_gain_changed_cb;
	cbs.on_eq_changed = on_eq_changed_cb;
	cbs.on_audio_reactive_changed = on_audio_reactive_changed_cb;
	cbs.on_crossfade_changed = on_crossfade_changed_cb;
	cbs.on_desktop_lyrics_changed = on_desktop_lyrics_changed_cb;
	cbs.on_desktop_lyrics_lock_changed = on_desktop_lyrics_lock_changed_cb;
	cbs.on_toggle_mini_mode = on_toggle_mini_cb;
	cbs.on_open_stats = on_open_stats_cb;
	cbs.on_export_stats_poster = on_export_stats_poster_cb;
	cbs.on_open_lan_sync = on_open_lan_sync_cb;
	cbs.on_export_backup = on_export_backup_cb;
	cbs.on_import_backup = on_import_backup_cb;
	cbs.on_check_update = on_check_update_cb;
	cbs.on_import_local_audio = on_import_local_cb;
	cbs.on_import_local_folder = on_import_local_folder_cb;
	cbs.on_clear_temp_cache = on_clear_temp_cache_cb;
	cbs.on_import_cookies = on_import_cookies_cb;
	cbs.on_clear_cookies = on_clear_cookies_cb;
	cbs.on_update_ytdl = on_update_ytdl_cb;
	win_settings_open(g_app.hwnd, &g_app.gfx, &g_app.cfg, &info, &cbs);
}

/* ---------- 布局计算（列表视图 & 全屏播放页） ---------- */

static void compute_common_titlebar_layout(float w)
{
	float cap_sz = 30.0f;
	float cap_gap = 6.0f;
	float cap_y = (TITLEBAR_H - cap_sz) * 0.5f;
	float imp_w = 84.0f;
	float btn_h = 34.0f;
	float btn_y = (TITLEBAR_H - btn_h) * 0.5f;

	g_app.rc_titlebar = win_d2d_rect(0.0f, 0.0f, w, TITLEBAR_H);
	g_app.rc_brand_icon = win_d2d_rect(16.0f, (TITLEBAR_H - 28.0f) * 0.5f,
					   28.0f, 28.0f);
	g_app.rc_brand_text = win_d2d_rect(52.0f, 0.0f, 160.0f, TITLEBAR_H);
	g_app.rc_np_back = win_d2d_rect(14.0f, btn_y, 108.0f, btn_h);

	g_app.rc_close = win_d2d_rect(w - 14.0f - cap_sz, cap_y,
				      cap_sz, cap_sz);
	g_app.rc_max = win_d2d_rect(g_app.rc_close.left - cap_gap - cap_sz,
				    cap_y, cap_sz, cap_sz);
	g_app.rc_min = win_d2d_rect(g_app.rc_max.left - cap_gap - cap_sz,
				    cap_y, cap_sz, cap_sz);
	g_app.rc_import = win_d2d_rect(g_app.rc_min.left - 12.0f - imp_w,
				       btn_y, imp_w, btn_h);
	g_app.rc_pin = win_d2d_rect(g_app.rc_import.left - 8.0f - cap_sz,
				    cap_y, cap_sz, cap_sz);
}

static void compute_now_playing_layout(float w, float h)
{
	float pad = 22.0f;
	float deck_h = g_app.importing ? 216.0f : 190.0f;
	float hero_top = TITLEBAR_H + 14.0f;
	float hero_bot = h - pad - deck_h - 14.0f;
	float hero_h = hero_bot - hero_top;
	float hero_w = w - pad * 2.0f;
	float cover_d;
	float ring_pad = 18.0f;
	float y;
	float menu_w = 172.0f;
	float menu_h = MENU_ITEM_H * 4.0f + MENU_PAD * 2.0f;
	float menu_x;
	float vol_w;
	bool show_lyr = g_app.lyrics.count > 0 && g_app.np_show_lyrics &&
			w >= 700.0f;

	g_app.np_split_mode = show_lyr;
	g_app.rc_np_deck = win_d2d_rect(pad, h - pad - deck_h,
					w - pad * 2.0f, deck_h);

	if (show_lyr) {
		float left_w = hero_w * 0.44f;
		float max_d = hero_h - ring_pad * 2.0f - 20.0f;

		if (max_d > left_w - ring_pad * 2.0f - 24.0f)
			max_d = left_w - ring_pad * 2.0f - 24.0f;
		cover_d = max_d;
		if (cover_d > 260.0f)
			cover_d = 260.0f;
		if (cover_d < 140.0f)
			cover_d = 140.0f;
		g_app.np_ring_cx = pad + left_w * 0.5f;
		g_app.np_ring_cy = hero_top + hero_h * 0.5f;
		g_app.rc_np_lyrics = win_d2d_rect(
			pad + left_w + 16.0f, hero_top + 8.0f,
			hero_w - left_w - 16.0f, hero_h - 46.0f);
		{
			float lcx = (g_app.rc_np_lyrics.left +
				     g_app.rc_np_lyrics.right) * 0.5f;
			float by = g_app.rc_np_lyrics.bottom + 6.0f;

			g_app.rc_np_lrc_reset = win_d2d_rect(
				lcx - 42.0f, by, 84.0f, 24.0f);
			g_app.rc_np_lrc_minus = win_d2d_rect(
				g_app.rc_np_lrc_reset.left - 60.0f, by,
				54.0f, 24.0f);
			g_app.rc_np_lrc_plus = win_d2d_rect(
				g_app.rc_np_lrc_reset.right + 6.0f, by,
				54.0f, 24.0f);
		}
	} else {
		float max_d = hero_h - ring_pad * 2.0f - 16.0f;

		if (max_d > hero_w * 0.56f)
			max_d = hero_w * 0.56f;
		cover_d = max_d;
		if (cover_d > 280.0f)
			cover_d = 280.0f;
		if (cover_d < 150.0f)
			cover_d = 150.0f;
		g_app.np_ring_cx = w * 0.5f;
		g_app.np_ring_cy = hero_top + hero_h * 0.5f;
		g_app.rc_np_lyrics = win_d2d_rect(0.0f, 0.0f, 0.0f, 0.0f);
		g_app.rc_np_lrc_minus = win_d2d_rect(0.0f, 0.0f, 0.0f, 0.0f);
		g_app.rc_np_lrc_reset = win_d2d_rect(0.0f, 0.0f, 0.0f, 0.0f);
		g_app.rc_np_lrc_plus = win_d2d_rect(0.0f, 0.0f, 0.0f, 0.0f);
	}
	g_app.np_ring_r = cover_d * 0.5f + ring_pad;
	g_app.rc_np_cover = win_d2d_rect(
		g_app.np_ring_cx - cover_d * 0.5f,
		g_app.np_ring_cy - cover_d * 0.5f, cover_d, cover_d);

	/* 播放页底部控制台：右侧收藏心形 + 桌面词 + 倍速 + 歌词胶囊 */
	y = g_app.rc_np_deck.top + 14.0f;
	{
		float rx = g_app.rc_np_deck.right - 18.0f;
		float bw_lyr = 82.0f;
		float bw_spd = 82.0f;
		float bw_flrc = 64.0f;
		float bw_fav = 34.0f;
		float sm_h = SPEED_MENU_COUNT * SPEED_MENU_ITEM_H +
			     MENU_PAD * 2.0f;
		float sm_x;

		g_app.rc_np_btn_lyrics = win_d2d_rect(rx - bw_lyr, y,
						      bw_lyr, 30.0f);
		g_app.rc_np_btn_speed = win_d2d_rect(
			g_app.rc_np_btn_lyrics.left - 6.0f - bw_spd, y,
			bw_spd, 30.0f);
		g_app.rc_np_btn_flrc = win_d2d_rect(
			g_app.rc_np_btn_speed.left - 6.0f - bw_flrc, y,
			bw_flrc, 30.0f);
		g_app.rc_np_btn_fav = win_d2d_rect(
			g_app.rc_np_btn_flrc.left - 6.0f - bw_fav, y - 2.0f,
			bw_fav, 34.0f);
		sm_x = g_app.rc_np_btn_speed.right - SPEED_MENU_W;
		if (sm_x < pad)
			sm_x = pad;
		g_app.rc_speed_menu = win_d2d_rect(
			sm_x, g_app.rc_np_btn_speed.top - 8.0f - sm_h,
			SPEED_MENU_W, sm_h);
		g_app.rc_title = win_d2d_rect(
			g_app.rc_np_deck.left + 20.0f, y - 2.0f,
			g_app.rc_np_btn_fav.left -
			(g_app.rc_np_deck.left + 28.0f),
			34.0f);
	}
	y += 38.0f;
	g_app.rc_time = win_d2d_rect(g_app.rc_np_deck.right - 20.0f - 108.0f,
				     y + 1.0f, 108.0f, 24.0f);
	g_app.rc_seek = win_d2d_rect(g_app.rc_np_deck.left + 18.0f, y,
				     g_app.rc_time.left -
				     (g_app.rc_np_deck.left + 30.0f), 26.0f);
	y += 34.0f;

	/* 居中主播放键 + 左侧模式 + 右侧音量与设置 */
	{
		float cx = (g_app.rc_np_deck.left + g_app.rc_np_deck.right) *
			   0.5f;

		g_app.rc_play = win_d2d_rect(cx - 26.0f, y, 52.0f, 52.0f);
		g_app.rc_prev = win_d2d_rect(g_app.rc_play.left - 14.0f - 40.0f,
					     y + 6.0f, 40.0f, 40.0f);
		g_app.rc_next = win_d2d_rect(g_app.rc_play.right + 14.0f,
					     y + 6.0f, 40.0f, 40.0f);
		g_app.rc_mode = win_d2d_rect(g_app.rc_np_deck.left + 20.0f,
					     y + 7.0f, 132.0f, 38.0f);
		g_app.rc_settings = win_d2d_rect(
			g_app.rc_np_deck.right - 20.0f - 88.0f, y + 7.0f,
			88.0f, 38.0f);
		vol_w = g_app.rc_settings.left - g_app.rc_next.right - 58.0f;
		if (vol_w > 110.0f)
			vol_w = 110.0f;
		if (vol_w >= 46.0f) {
			g_app.rc_vol_slider = win_d2d_rect(
				g_app.rc_settings.left - 14.0f - vol_w,
				y + 13.0f, vol_w, 26.0f);
			g_app.rc_vol_mute = win_d2d_rect(
				g_app.rc_vol_slider.left - 34.0f, y + 10.0f,
				32.0f, 32.0f);
		} else {
			g_app.rc_vol_slider = win_d2d_rect(0, 0, 0, 0);
			g_app.rc_vol_mute = win_d2d_rect(
				g_app.rc_settings.left - 42.0f, y + 10.0f,
				32.0f, 32.0f);
		}
	}

	if (g_app.importing) {
		g_app.rc_prog = win_d2d_rect(g_app.rc_np_deck.left + 20.0f,
					     g_app.rc_np_deck.bottom - 30.0f,
					     (g_app.rc_np_deck.right -
					      g_app.rc_np_deck.left) - 40.0f,
					     20.0f);
	}
	/* 播放页底部 v1.5.0 工具胶囊行（设A / 设B / 裁剪AB / 歌词海报 / 编辑歌词） */
	{
		float ty = g_app.rc_play.bottom + 10.0f;
		float gap = 8.0f;
		float w_a = 64.0f, w_b = 64.0f, w_tr = 74.0f,
		      w_po = 82.0f, w_ed = 82.0f;
		float tot = w_a + w_b + w_tr + w_po + w_ed + gap * 4.0f;
		float sx = (g_app.rc_np_deck.left + g_app.rc_np_deck.right -
			    tot) * 0.5f;

		g_app.rc_np_ab_a = win_d2d_rect(sx, ty, w_a, 26.0f);
		sx += w_a + gap;
		g_app.rc_np_ab_b = win_d2d_rect(sx, ty, w_b, 26.0f);
		sx += w_b + gap;
		g_app.rc_np_ab_trim = win_d2d_rect(sx, ty, w_tr, 26.0f);
		sx += w_tr + gap;
		g_app.rc_np_poster = win_d2d_rect(sx, ty, w_po, 26.0f);
		sx += w_po + gap;
		g_app.rc_np_edit_lrc = win_d2d_rect(sx, ty, w_ed, 26.0f);
	}
	menu_x = g_app.rc_mode.left;
	if (menu_x + menu_w > w - pad)
		menu_x = w - pad - menu_w;
	g_app.rc_mode_menu = win_d2d_rect(menu_x,
					  g_app.rc_mode.top - 8.0f - menu_h,
					  menu_w, menu_h);
}

static void compute_normal_layout(float w, float h)
{
	float pad = 16.0f;
	float gap = 12.0f;
	float bottom_h = g_app.importing ? 196.0f : 168.0f;
	float y;
	float view_h;
	float content_h;
	float menu_w = 172.0f;
	float menu_h = MENU_ITEM_H * 4.0f + MENU_PAD * 2.0f;
	float menu_x;
	float vol_w;

	g_app.rc_bottom = win_d2d_rect(pad, h - pad - bottom_h,
				       w - pad * 2.0f, bottom_h);
	g_app.rc_list_panel = win_d2d_rect(
		pad, TITLEBAR_H + pad * 0.75f, w - pad * 2.0f,
		g_app.rc_bottom.top - gap - (TITLEBAR_H + pad * 0.75f));

	g_app.rc_search_box = win_d2d_rect(0, 0, 0, 0);
	g_app.rc_search_clear = win_d2d_rect(0, 0, 0, 0);
	g_app.rc_lib_smart = win_d2d_rect(0, 0, 0, 0);
	g_app.rc_lib_multi = win_d2d_rect(0, 0, 0, 0);
	g_app.rc_batch_bar = win_d2d_rect(0, 0, 0, 0);
	g_app.rc_pl_add_btn = win_d2d_rect(0, 0, 0, 0);
	g_app.rc_pl_header = win_d2d_rect(0, 0, 0, 0);
	g_app.rc_fav_play_all = win_d2d_rect(0, 0, 0, 0);

	if (g_app.view == VIEW_HOME) {
		/* 首页三大封面入口卡片（歌单 / 收藏 / 曲库）居中大气排布 */
		float area_t = TITLEBAR_H + 22.0f;
		float area_w = w - (pad + 18.0f) * 2.0f;
		float area_h = (g_app.rc_bottom.top - 18.0f) - area_t;
		float cgap = 22.0f;
		float cw = (area_w - cgap * 2.0f) / 3.0f;
		float ch;
		float total_w;
		float sx;
		float sy;
		int i;

		if (cw > 290.0f)
			cw = 290.0f;
		ch = cw * 1.12f;
		if (ch > area_h - 12.0f) {
			ch = area_h - 12.0f;
			cw = ch / 1.12f;
		}
		if (cw < 150.0f)
			cw = 150.0f;
		if (ch < 170.0f)
			ch = 170.0f;
		total_w = cw * 3.0f + cgap * 2.0f;
		sx = (w - total_w) * 0.5f;
		sy = area_t + (area_h - ch) * 0.5f;
		for (i = 0; i < HOME_CARD_COUNT; ++i) {
			float cx = sx + (float)i * (cw + cgap);

			g_app.rc_home_cards[i] = win_d2d_rect(cx, sy, cw, ch);
			g_app.rc_home_more[i] = win_d2d_rect(
				cx + cw - 12.0f - 32.0f, sy + 12.0f,
				32.0f, 32.0f);
		}
		g_app.rc_list_inner = win_d2d_rect(0, 0, 0, 0);
		g_app.max_scroll = 0.0f;
		g_app.scroll_y = 0.0f;
		g_app.scroll_target_y = 0.0f;
	} else if (g_app.view == VIEW_PLAYLISTS) {
		float pl_w = g_app.rc_list_panel.right -
			     g_app.rc_list_panel.left;
		float pl_h = g_app.rc_list_panel.bottom -
			     g_app.rc_list_panel.top;

		g_app.rc_pl_header = win_d2d_rect(
			g_app.rc_list_panel.left + 16.0f,
			g_app.rc_list_panel.top + 12.0f,
			pl_w - 32.0f, 40.0f);
		if (g_app.playlists.count == 0) {
			g_app.rc_pl_add_btn = win_d2d_rect(
				g_app.rc_list_panel.left +
				(pl_w - 176.0f) * 0.5f,
				g_app.rc_list_panel.top +
				(pl_h - 44.0f) * 0.5f - 10.0f,
				176.0f, 44.0f);
			g_app.rc_list_inner = win_d2d_rect(0, 0, 0, 0);
			g_app.pl_max_scroll = 0.0f;
			g_app.pl_scroll_y = 0.0f;
			g_app.pl_scroll_target_y = 0.0f;
		} else {
			g_app.rc_pl_add_btn = win_d2d_rect(
				g_app.rc_pl_header.right - 132.0f,
				g_app.rc_pl_header.top + 3.0f,
				132.0f, 34.0f);
			g_app.rc_list_inner = win_d2d_rect(
				g_app.rc_list_panel.left + 12.0f,
				g_app.rc_pl_header.bottom + 8.0f,
				pl_w - 24.0f,
				(g_app.rc_list_panel.bottom - 12.0f) -
				(g_app.rc_pl_header.bottom + 8.0f));
			view_h = g_app.rc_list_inner.bottom -
				 g_app.rc_list_inner.top;
			content_h = (float)g_app.playlists.count *
				    (PL_ROW_H + PL_ROW_GAP);
			g_app.pl_max_scroll = content_h > view_h
					      ? content_h - view_h : 0.0f;
			if (g_app.pl_scroll_target_y > g_app.pl_max_scroll)
				g_app.pl_scroll_target_y = g_app.pl_max_scroll;
			if (g_app.pl_scroll_y > g_app.pl_max_scroll)
				g_app.pl_scroll_y = g_app.pl_max_scroll;
		}
	} else if (g_app.view == VIEW_PLAYLIST_DETAIL) {
		float pl_w = g_app.rc_list_panel.right -
			     g_app.rc_list_panel.left;

		g_app.rc_pl_header = win_d2d_rect(
			g_app.rc_list_panel.left + 14.0f,
			g_app.rc_list_panel.top + 12.0f,
			pl_w - 28.0f, 74.0f);
		g_app.rc_pl_hdr_cover = win_d2d_rect(
			g_app.rc_pl_header.left + 4.0f,
			g_app.rc_pl_header.top + 6.0f, 62.0f, 62.0f);
		g_app.rc_pl_hdr_more = win_d2d_rect(
			g_app.rc_pl_header.right - 34.0f,
			g_app.rc_pl_header.top + 20.0f, 34.0f, 34.0f);
		g_app.rc_pl_hdr_add = win_d2d_rect(
			g_app.rc_pl_hdr_more.left - 8.0f - 104.0f,
			g_app.rc_pl_header.top + 20.0f, 104.0f, 34.0f);
		g_app.rc_pl_hdr_play = win_d2d_rect(
			g_app.rc_pl_hdr_add.left - 8.0f - 96.0f,
			g_app.rc_pl_header.top + 20.0f, 96.0f, 34.0f);
		g_app.rc_list_inner = win_d2d_rect(
			g_app.rc_list_panel.left + 10.0f,
			g_app.rc_pl_header.bottom + 8.0f,
			pl_w - 20.0f,
			(g_app.rc_list_panel.bottom - 10.0f) -
			(g_app.rc_pl_header.bottom + 8.0f));
		view_h = g_app.rc_list_inner.bottom - g_app.rc_list_inner.top;
		content_h = (float)g_app.vis_count * (ROW_H + ROW_GAP);
		g_app.max_scroll = content_h > view_h
				   ? content_h - view_h : 0.0f;
		if (g_app.scroll_target_y > g_app.max_scroll)
			g_app.scroll_target_y = g_app.max_scroll;
		if (g_app.scroll_y > g_app.max_scroll)
			g_app.scroll_y = g_app.max_scroll;
	} else if (g_app.view == VIEW_FAVORITES) {
		float pl_w = g_app.rc_list_panel.right -
			     g_app.rc_list_panel.left;

		g_app.rc_pl_header = win_d2d_rect(
			g_app.rc_list_panel.left + 16.0f,
			g_app.rc_list_panel.top + 12.0f,
			pl_w - 32.0f, 44.0f);
		g_app.rc_fav_play_all = win_d2d_rect(
			g_app.rc_pl_header.right - 96.0f,
			g_app.rc_pl_header.top + 5.0f, 96.0f, 34.0f);
		g_app.rc_search_box = win_d2d_rect(
			g_app.rc_list_panel.left + 12.0f,
			g_app.rc_pl_header.bottom + 8.0f,
			pl_w - 24.0f, SEARCH_H);
		g_app.rc_search_clear = win_d2d_rect(
			g_app.rc_search_box.right - 30.0f,
			g_app.rc_search_box.top + 3.0f, 28.0f, 28.0f);
		g_app.rc_list_inner = win_d2d_rect(
			g_app.rc_list_panel.left + 10.0f,
			g_app.rc_search_box.bottom + 8.0f,
			pl_w - 20.0f,
			(g_app.rc_list_panel.bottom - 10.0f) -
			(g_app.rc_search_box.bottom + 8.0f));
		view_h = g_app.rc_list_inner.bottom - g_app.rc_list_inner.top;
		content_h = (float)g_app.vis_count * (ROW_H + ROW_GAP);
		g_app.max_scroll = content_h > view_h
				   ? content_h - view_h : 0.0f;
		if (g_app.scroll_target_y > g_app.max_scroll)
			g_app.scroll_target_y = g_app.max_scroll;
		if (g_app.scroll_y > g_app.max_scroll)
			g_app.scroll_y = g_app.max_scroll;
	} else {
		/* VIEW_LIBRARY：全量曲库 + 搜索栏 + 智能动态合集 + 批量多选 */
		float pl_w = g_app.rc_list_panel.right -
			     g_app.rc_list_panel.left;
		float top_y = g_app.rc_list_panel.top + 10.0f;
		float multi_w = 66.0f;
		float smart_w = 96.0f;
		float list_top;

		g_app.rc_lib_multi = win_d2d_rect(
			g_app.rc_list_panel.right - 12.0f - multi_w, top_y,
			multi_w, SEARCH_H);
		g_app.rc_lib_smart = win_d2d_rect(
			g_app.rc_lib_multi.left - 8.0f - smart_w, top_y,
			smart_w, SEARCH_H);
		g_app.rc_search_box = win_d2d_rect(
			g_app.rc_list_panel.left + 12.0f, top_y,
			g_app.rc_lib_smart.left -
			(g_app.rc_list_panel.left + 20.0f),
			SEARCH_H);
		g_app.rc_search_clear = win_d2d_rect(
			g_app.rc_search_box.right - 30.0f,
			g_app.rc_search_box.top + 3.0f, 28.0f, 28.0f);
		list_top = g_app.rc_search_box.bottom + 8.0f;
		if (g_app.multi_mode) {
			float bx = g_app.rc_list_panel.left + 12.0f;
			float bw_all = pl_w - 24.0f;
			float bgap = 6.0f;
			float bw = (bw_all - bgap * 5.0f) / 6.0f;
			int bi;

			if (bw > 96.0f)
				bw = 96.0f;
			g_app.rc_batch_bar = win_d2d_rect(bx, list_top,
							  bw_all, 32.0f);
			for (bi = 0; bi < 6; ++bi) {
				g_app.rc_batch_btns[bi] = win_d2d_rect(
					bx + (float)bi * (bw + bgap),
					list_top + 2.0f, bw, 28.0f);
			}
			list_top = g_app.rc_batch_bar.bottom + 6.0f;
		}
		g_app.rc_list_inner = win_d2d_rect(
			g_app.rc_list_panel.left + 10.0f, list_top,
			pl_w - 20.0f,
			(g_app.rc_list_panel.bottom - 10.0f) - list_top);
		view_h = g_app.rc_list_inner.bottom - g_app.rc_list_inner.top;
		content_h = (float)g_app.vis_count * (ROW_H + ROW_GAP);
		g_app.max_scroll = content_h > view_h
				   ? content_h - view_h : 0.0f;
		if (g_app.scroll_target_y > g_app.max_scroll)
			g_app.scroll_target_y = g_app.max_scroll;
		if (g_app.scroll_y > g_app.max_scroll)
			g_app.scroll_y = g_app.max_scroll;
	}

	/* 歌单“+ 添加歌曲”多选浮层布局 */
	if (g_app.picker_open) {
		float pw = w * 0.56f;
		float ph = h * 0.72f;
		float px;
		float py;

		if (pw < 420.0f)
			pw = 420.0f;
		if (pw > 560.0f)
			pw = 560.0f;
		if (pw > w - 40.0f)
			pw = w - 40.0f;
		if (ph < 340.0f)
			ph = 340.0f;
		if (ph > h - 80.0f)
			ph = h - 80.0f;
		px = (w - pw) * 0.5f;
		py = (h - ph) * 0.5f;
		g_app.rc_picker_panel = win_d2d_rect(px, py, pw, ph);
		g_app.rc_picker_close = win_d2d_rect(
			px + pw - 16.0f - 76.0f, py + 14.0f, 76.0f, 34.0f);
		g_app.rc_picker_search = win_d2d_rect(
			px + 16.0f, py + 58.0f, pw - 32.0f, SEARCH_H);
		g_app.rc_picker_search_clear = win_d2d_rect(
			g_app.rc_picker_search.right - 30.0f,
			g_app.rc_picker_search.top + 3.0f, 28.0f, 28.0f);
		g_app.rc_picker_list = win_d2d_rect(
			px + 12.0f, g_app.rc_picker_search.bottom + 10.0f,
			pw - 24.0f,
			(py + ph - 14.0f) -
			(g_app.rc_picker_search.bottom + 10.0f));
		view_h = g_app.rc_picker_list.bottom - g_app.rc_picker_list.top;
		content_h = (float)g_app.picker_count * (PICKER_ROW_H + 4.0f);
		g_app.picker_max_scroll = content_h > view_h
					  ? content_h - view_h : 0.0f;
		if (g_app.picker_scroll_target_y > g_app.picker_max_scroll)
			g_app.picker_scroll_target_y = g_app.picker_max_scroll;
		if (g_app.picker_scroll_y > g_app.picker_max_scroll)
			g_app.picker_scroll_y = g_app.picker_max_scroll;
	}

	/* 底部栏：左侧圆形封面头像 + 曲名 + 时间 */
	y = g_app.rc_bottom.top + 12.0f;
	g_app.rc_bottom_cover = win_d2d_rect(g_app.rc_bottom.left + 16.0f,
					     y, 38.0f, 38.0f);
	g_app.rc_time = win_d2d_rect(g_app.rc_bottom.right - 18.0f - 108.0f,
				     y + 7.0f, 108.0f, 24.0f);
	g_app.rc_title = win_d2d_rect(
		g_app.rc_bottom_cover.right + 12.0f, y + 6.0f,
		g_app.rc_time.left - (g_app.rc_bottom_cover.right + 22.0f),
		26.0f);
	y += 42.0f;

	g_app.rc_seek = win_d2d_rect(g_app.rc_bottom.left + 16.0f, y,
				     w - pad * 2.0f - 32.0f, 24.0f);
	y += 30.0f;

	g_app.rc_prev = win_d2d_rect(g_app.rc_bottom.left + 18.0f, y + 3.0f,
				     38.0f, 38.0f);
	g_app.rc_play = win_d2d_rect(g_app.rc_prev.right + 10.0f, y,
				     44.0f, 44.0f);
	g_app.rc_next = win_d2d_rect(g_app.rc_play.right + 10.0f, y + 3.0f,
				     38.0f, 38.0f);
	g_app.rc_mode = win_d2d_rect(g_app.rc_next.right + 14.0f, y + 3.0f,
				     130.0f, 38.0f);
	g_app.rc_settings = win_d2d_rect(g_app.rc_bottom.right - 18.0f - 90.0f,
					 y + 3.0f, 90.0f, 38.0f);
	vol_w = g_app.rc_settings.left - g_app.rc_mode.right - 56.0f;
	if (vol_w > 110.0f)
		vol_w = 110.0f;
	if (vol_w >= 46.0f) {
		g_app.rc_vol_slider = win_d2d_rect(
			g_app.rc_settings.left - 12.0f - vol_w, y + 9.0f,
			vol_w, 26.0f);
		g_app.rc_vol_mute = win_d2d_rect(
			g_app.rc_vol_slider.left - 34.0f, y + 6.0f,
			32.0f, 32.0f);
	} else {
		g_app.rc_vol_slider = win_d2d_rect(0, 0, 0, 0);
		g_app.rc_vol_mute = win_d2d_rect(
			g_app.rc_settings.left - 42.0f, y + 6.0f,
			32.0f, 32.0f);
	}

	y += 52.0f;
	if (g_app.importing) {
		g_app.rc_prog = win_d2d_rect(g_app.rc_bottom.left + 18.0f, y,
					     w - pad * 2.0f - 36.0f, 22.0f);
		y += 28.0f;
	}
	{
		bool has_badge = fabs(g_app.cfg.playback_speed - 1.0) > 0.01 ||
				 g_app.sleep_remaining_sec > 0 ||
				 g_app.sleep_after_current;
		float badge_w = has_badge ? 170.0f : 0.0f;

		g_app.rc_status_badge = win_d2d_rect(
			g_app.rc_bottom.right - 18.0f - badge_w, y,
			badge_w, 22.0f);
		g_app.rc_status = win_d2d_rect(
			g_app.rc_bottom.left + 18.0f, y,
			(g_app.rc_status_badge.left -
			 (g_app.rc_bottom.left + 18.0f)) -
			(has_badge ? 8.0f : 0.0f), 22.0f);
	}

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

static void close_all_popups(void)
{
	g_app.mode_menu_open = false;
	g_app.speed_menu_open = false;
	g_app.track_menu_open = false;
	g_app.pl_submenu_open = false;
	g_app.pl_ctx_open = false;
	g_app.home_ctx_open = false;
}

static void open_track_menu(int real_idx, int vis_idx, float ax, float ay)
{
	float mh = TRACK_MENU_ITEMS * TRACK_MENU_ITEM_H + TRACK_MENU_PAD * 2.0f;
	float mx = ax;
	float my = ay;

	if (real_idx < 0 || real_idx >= g_app.track_count)
		return;
	if (mx + TRACK_MENU_W > g_app.win_w - 12.0f)
		mx = g_app.win_w - 12.0f - TRACK_MENU_W;
	if (mx < 12.0f)
		mx = 12.0f;
	if (my + mh > g_app.win_h - 12.0f)
		my = g_app.win_h - 12.0f - mh;
	if (my < TITLEBAR_H + 8.0f)
		my = TITLEBAR_H + 8.0f;

	close_all_popups();
	g_app.track_menu_open = true;
	g_app.track_menu_idx = real_idx;
	g_app.track_menu_vis = vis_idx;
	g_app.popup_anim = 0.0f;
	g_app.rc_track_menu = win_d2d_rect(mx, my, TRACK_MENU_W, mh);
	sync_anim_timer();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void open_pl_ctx_menu(int pl_idx, float ax, float ay)
{
	float mh = PL_CTX_ITEMS * TRACK_MENU_ITEM_H + TRACK_MENU_PAD * 2.0f;
	float mx = ax;
	float my = ay;

	if (pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	if (mx + PL_CTX_MENU_W > g_app.win_w - 12.0f)
		mx = g_app.win_w - 12.0f - PL_CTX_MENU_W;
	if (mx < 12.0f)
		mx = 12.0f;
	if (my + mh > g_app.win_h - 12.0f)
		my = g_app.win_h - 12.0f - mh;
	if (my < TITLEBAR_H + 8.0f)
		my = TITLEBAR_H + 8.0f;

	close_all_popups();
	g_app.pl_ctx_open = true;
	g_app.pl_ctx_idx = pl_idx;
	g_app.popup_anim = 0.0f;
	g_app.rc_pl_ctx = win_d2d_rect(mx, my, PL_CTX_MENU_W, mh);
	sync_anim_timer();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void open_home_ctx_menu(int card, float ax, float ay)
{
	float mh = HOME_CTX_ITEMS * TRACK_MENU_ITEM_H + TRACK_MENU_PAD * 2.0f;
	float mx = ax;
	float my = ay;

	if (card < 0 || card >= HOME_CARD_COUNT)
		return;
	if (mx + HOME_CTX_MENU_W > g_app.win_w - 12.0f)
		mx = g_app.win_w - 12.0f - HOME_CTX_MENU_W;
	if (mx < 12.0f)
		mx = 12.0f;
	if (my + mh > g_app.win_h - 12.0f)
		my = g_app.win_h - 12.0f - mh;
	if (my < TITLEBAR_H + 8.0f)
		my = TITLEBAR_H + 8.0f;

	close_all_popups();
	g_app.home_ctx_open = true;
	g_app.home_ctx_card = card;
	g_app.popup_anim = 0.0f;
	g_app.rc_home_ctx = win_d2d_rect(mx, my, HOME_CTX_MENU_W, mh);
	sync_anim_timer();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void open_pl_submenu(void)
{
	int rows = g_app.playlists.count + 1;
	float sh = (float)rows * TRACK_MENU_ITEM_H + TRACK_MENU_PAD * 2.0f;
	float sx = g_app.rc_track_menu.left - PL_SUBMENU_W - 6.0f;
	float sy = g_app.rc_track_menu.top;

	if (sx < 12.0f)
		sx = g_app.rc_track_menu.right + 6.0f;
	if (sx + PL_SUBMENU_W > g_app.win_w - 12.0f)
		sx = g_app.win_w - 12.0f - PL_SUBMENU_W;
	if (sy + sh > g_app.win_h - 12.0f)
		sy = g_app.win_h - 12.0f - sh;
	if (sy < TITLEBAR_H + 8.0f)
		sy = TITLEBAR_H + 8.0f;
	g_app.pl_submenu_open = true;
	g_app.rc_pl_submenu = win_d2d_rect(sx, sy, PL_SUBMENU_W, sh);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

/* ---------- 渲染目标与绘制 ---------- */

static void discard_rt(void)
{
	clear_thumb_cache();
	if (g_app.blur_bmp) {
		ID2D1Bitmap_Release(g_app.blur_bmp);
		g_app.blur_bmp = NULL;
	}
	if (g_app.cover_bmp) {
		ID2D1Bitmap_Release(g_app.cover_bmp);
		g_app.cover_bmp = NULL;
	}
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
	if (!g_app.wp_bmp && g_app.cfg.wallpaper[0])
		request_wallpaper_async();
	if (!g_app.cover_bmp && g_app.playing[0]) {
		int cur = find_track(g_app.playing);

		if (cur >= 0)
			win_cover_request_async(g_app.hwnd, g_app.cover_req_id,
						g_app.tracks[cur].path,
						g_app.tracks[cur].fname);
	}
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

static void paint_titlebar(bool for_now_playing)
{
	bool maxd = IsZoomed(g_app.hwnd) != FALSE;
	bool imp_prs = g_app.press_kind == HIT_IMPORT;
	D2D1_RECT_F imp_rc = imp_prs ? win_rect_scale(g_app.rc_import, 0.97f)
				     : g_app.rc_import;
	D2D1_RECT_F imp_ic = win_d2d_rect(imp_rc.left + 12.0f, imp_rc.top,
					  18.0f, imp_rc.bottom - imp_rc.top);
	D2D1_RECT_F imp_tx = imp_rc;
	D2D1_COLOR_F tb_bg = g_app.pal.panel_titlebar;
	D2D1_COLOR_F line_col = g_app.pal.outline_variant;
	D2D1_POINT_2F l0 = { 0.0f, TITLEBAR_H - 0.5f };
	D2D1_POINT_2F l1 = { g_app.win_w, TITLEBAR_H - 0.5f };

	if (for_now_playing)
		tb_bg.a *= 0.65f;
	ID2D1SolidColorBrush_SetColor(g_app.br, &tb_bg);
	ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &g_app.rc_titlebar,
					    (ID2D1Brush *)g_app.br);
	line_col.a = for_now_playing ? 0.18f : 0.35f;
	ID2D1SolidColorBrush_SetColor(g_app.br, &line_col);
	ID2D1HwndRenderTarget_DrawLine(g_app.rt, l0, l1, (ID2D1Brush *)g_app.br,
				       1.0f, NULL);

	if (for_now_playing || g_app.view != VIEW_HOME) {
		bool bhov = g_app.hover_kind == HIT_NP_BACK;
		D2D1_RECT_F bic = win_d2d_rect(g_app.rc_np_back.left + 8.0f,
					       g_app.rc_np_back.top, 22.0f,
					       34.0f);
		D2D1_RECT_F btx = g_app.rc_np_back;
		const wchar_t *blbl = L"返回首页";

		if (for_now_playing)
			blbl = L"返回";
		else if (g_app.view == VIEW_PLAYLIST_DETAIL)
			blbl = L"返回歌单";

		if (bhov)
			win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_np_back,
					   g_app.pal.state_hover);
		win_draw_icon_back(g_app.rt, &g_app.gfx, g_app.br, bic,
				   g_app.pal.on_surface);
		btx.left += 32.0f;
		win_draw_text_over_wp(g_app.rt, g_app.br, g_app.gfx.fmt_label,
				      blbl, btx, g_app.pal.on_surface,
				      DWRITE_TEXT_ALIGNMENT_LEADING,
				      g_app.wp_bmp != NULL,
				      g_app.cfg.mode == WIN_THEME_DARK);
	} else {
		win_draw_circle_fill(g_app.rt, g_app.br, g_app.rc_brand_icon,
				     g_app.pal.primary_container);
		win_draw_icon_note(g_app.rt, &g_app.gfx, g_app.br,
				   g_app.rc_brand_icon,
				   g_app.pal.on_primary_container);
		win_draw_text_over_wp(g_app.rt, g_app.br, g_app.gfx.fmt_header,
				      L"LumiGTK", g_app.rc_brand_text,
				      g_app.pal.on_surface,
				      DWRITE_TEXT_ALIGNMENT_LEADING,
				      g_app.wp_bmp != NULL,
				      g_app.cfg.mode == WIN_THEME_DARK);
	}

	/* 窗口置顶圆形按钮 */
	{
		bool phov = g_app.hover_kind == HIT_PIN;
		D2D1_COLOR_F pfg = g_app.cfg.always_on_top
				   ? g_app.pal.on_primary_container
				   : g_app.pal.on_surface_variant;

		if (g_app.cfg.always_on_top)
			win_draw_circle_fill(g_app.rt, g_app.br, g_app.rc_pin,
					     g_app.pal.primary_container);
		else if (phov)
			win_draw_circle_fill(g_app.rt, g_app.br, g_app.rc_pin,
					     g_app.pal.state_hover);
		win_draw_icon_pin(g_app.rt, &g_app.gfx, g_app.br, g_app.rc_pin,
				  g_app.cfg.always_on_top, pfg);
	}

	{
		D2D1_COLOR_F imp_bg = g_app.importing ? g_app.pal.error
						      : g_app.pal.primary;
		D2D1_COLOR_F imp_fg = g_app.importing ? g_app.pal.on_error
						      : g_app.pal.on_primary;

		win_draw_pill_fill(g_app.rt, g_app.br, imp_rc, imp_bg);
		if (imp_prs)
			win_draw_pill_fill(g_app.rt, g_app.br, imp_rc,
					   g_app.pal.state_primary_press);
		else if (g_app.hover_kind == HIT_IMPORT)
			win_draw_pill_fill(g_app.rt, g_app.br, imp_rc,
					   g_app.pal.state_primary_hover);
		paint_ripples_for_rect(g_app.rc_import);
		win_draw_icon_import(g_app.rt, &g_app.gfx, g_app.br, imp_ic,
				     imp_fg);
		imp_tx.left += 24.0f;
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label,
			      g_app.importing ? L"取消" : L"导入",
			      imp_tx, imp_fg, DWRITE_TEXT_ALIGNMENT_CENTER);
	}

	paint_caption_circle(g_app.rc_min, HIT_MIN, WIN_CAP_MIN, maxd);
	paint_caption_circle(g_app.rc_max, HIT_MAX, WIN_CAP_MAX, maxd);
	paint_caption_circle(g_app.rc_close, HIT_CLOSE, WIN_CAP_CLOSE, maxd);
}

static void paint_volume_control(void)
{
	bool mhov = g_app.hover_kind == HIT_VOL_MUTE;
	float vol = (float)g_app.cfg.volume;
	bool muted = g_app.cfg.muted;

	if (mhov)
		win_draw_circle_fill(g_app.rt, g_app.br, g_app.rc_vol_mute,
				     g_app.pal.state_hover);
	win_draw_icon_volume(g_app.rt, &g_app.gfx, g_app.br, g_app.rc_vol_mute,
			     vol, muted, g_app.pal.on_surface_variant);

	if (g_app.rc_vol_slider.right > g_app.rc_vol_slider.left + 10.0f) {
		double frac = muted ? 0.0 : g_app.cfg.volume;

		win_draw_wavy_scrubber(
			g_app.rt, &g_app.gfx, g_app.br, g_app.rc_vol_slider,
			frac, 0.0f, 0.0f,
			g_app.hover_kind == HIT_VOL_SLIDER ||
			g_app.vol_dragging, &g_app.pal);
	}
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

static void paint_shared_controls(void)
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
	tx.left += 35.0f;
	tx.right -= 24.0f;
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label,
		      mode_names[g_app.cfg.play_mode & 3], tx, mode_fg,
		      DWRITE_TEXT_ALIGNMENT_LEADING);
	ic = win_d2d_rect(mode_rc.right - 24.0f, mode_rc.top, 18.0f, 38.0f);
	win_draw_icon_chevron(g_app.rt, &g_app.gfx, g_app.br, ic, mode_fg,
			      g_app.mode_menu_open);

	paint_volume_control();

	win_draw_pill_fill(g_app.rt, g_app.br, set_rc,
			   g_app.pal.secondary_container);
	if (set_prs)
		win_draw_pill_fill(g_app.rt, g_app.br, set_rc,
				   g_app.pal.state_pressed);
	else if (g_app.hover_kind == HIT_SETTINGS)
		win_draw_pill_fill(g_app.rt, g_app.br, set_rc,
				   g_app.pal.state_hover);
	paint_ripples_for_rect(g_app.rc_settings);
	ic = win_d2d_rect(set_rc.left + 12.0f, set_rc.top, 18.0f, 38.0f);
	win_draw_icon_gear(g_app.rt, &g_app.gfx, g_app.br, ic,
			   g_app.pal.on_secondary_container);
	tx = set_rc;
	tx.left += 30.0f;
	tx.right -= 8.0f;
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label, L"设置", tx,
		      g_app.pal.on_secondary_container,
		      DWRITE_TEXT_ALIGNMENT_CENTER);
}

/* ---------- 列表页绘制 ---------- */

static void paint_search_bar(void)
{
	D2D1_COLOR_F sbg = g_app.pal.surface_highest;
	D2D1_COLOR_F sbdr = g_app.search_focused ? g_app.pal.primary
						 : g_app.pal.outline_variant;
	D2D1_RECT_F ic = win_d2d_rect(g_app.rc_search_box.left + 10.0f,
				      g_app.rc_search_box.top, 20.0f, SEARCH_H);
	D2D1_RECT_F tx = g_app.rc_search_box;
	wchar_t disp[160];

	sbg.a = 0.72f;
	win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_search_box, sbg);
	win_draw_pill_stroke(g_app.rt, g_app.br, g_app.rc_search_box,
			     g_app.search_focused ? 1.6f : 1.0f, sbdr);
	win_draw_icon_search(g_app.rt, &g_app.gfx, g_app.br, ic,
			     g_app.search_focused
				? g_app.pal.primary
				: g_app.pal.on_surface_variant);
	tx.left += 34.0f;
	tx.right -= 34.0f;
	if (g_app.search_query[0]) {
		win_swprintf(disp, 160, L"%ls%ls", g_app.search_query,
			   g_app.search_focused ? L"|" : L"");
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_regular, disp,
			      tx, g_app.pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
		if (g_app.hover_kind == HIT_SEARCH_CLEAR)
			win_draw_circle_fill(g_app.rt, g_app.br,
					     g_app.rc_search_clear,
					     g_app.pal.state_hover);
		win_draw_icon_win_btn(g_app.rt, &g_app.gfx, g_app.br,
				      g_app.rc_search_clear, WIN_CAP_CLOSE,
				      false, g_app.pal.on_surface_variant);
	} else {
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small,
			      g_app.search_focused
				? L"输入曲名关键字搜索…|"
				: L"搜索曲库 (Ctrl+F)…",
			      tx, g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
	}
}

static void paint_track_row(int vis_i, int real_i, int cur, float ry, float rw)
{
	D2D1_RECT_F rc = win_d2d_rect(g_app.rc_list_inner.left, ry, rw, ROW_H);
	D2D1_RECT_F av_rc = win_d2d_rect(rc.left + 8.0f,
					 rc.top + (ROW_H - 32.0f) * 0.5f,
					 32.0f, 32.0f);
	D2D1_RECT_F more_rc = row_more_rect(ry, rw);
	D2D1_RECT_F trc = rc;
	D2D1_COLOR_F fg = g_app.pal.on_surface;
	D2D1_COLOR_F more_fg = g_app.pal.on_surface_variant;
	IDWriteTextFormat *fmt = g_app.gfx.fmt_regular;
	struct thumb_slot *th;
	bool dragging_me = g_app.drag_active && g_app.drag_cand_vis == vis_i;
	bool more_hov = g_app.hover_kind == HIT_ROW_MORE &&
			g_app.hover_idx == vis_i;
	bool row_hov = (g_app.hover_kind == HIT_ROW ||
			g_app.hover_kind == HIT_ROW_MORE) &&
		       g_app.hover_idx == vis_i;
	bool in_multi = g_app.view == VIEW_LIBRARY && g_app.multi_mode;
	bool is_checked = in_multi && g_app.multi_sel &&
			  real_i >= 0 && real_i < g_app.multi_cap &&
			  g_app.multi_sel[real_i];

	if (is_checked) {
		D2D1_COLOR_F mbg = g_app.pal.primary_container;

		mbg.a = 0.78f;
		win_draw_pill_fill(g_app.rt, g_app.br, rc, mbg);
		fg = g_app.pal.on_primary_container;
		more_fg = fg;
		fmt = g_app.gfx.fmt_label;
	} else if (dragging_me) {
		D2D1_COLOR_F dbg = g_app.pal.primary_container;

		dbg.a = 0.72f;
		win_draw_pill_fill(g_app.rt, g_app.br, rc, dbg);
		fg = g_app.pal.on_primary_container;
		more_fg = fg;
		fmt = g_app.gfx.fmt_label;
	} else if (real_i == cur) {
		D2D1_COLOR_F sel = g_app.pal.secondary_container;

		sel.a = 0.88f;
		win_draw_pill_fill(g_app.rt, g_app.br, rc, sel);
		fg = g_app.pal.on_secondary_container;
		more_fg = fg;
		fmt = g_app.gfx.fmt_label;
	} else {
		if (g_app.press_kind == HIT_ROW && g_app.press_idx == vis_i)
			win_draw_pill_fill(g_app.rt, g_app.br, rc,
					   g_app.pal.state_pressed);
		else if (row_hov)
			win_draw_pill_fill(g_app.rt, g_app.br, rc,
					   g_app.pal.state_hover);
	}
	paint_ripples_for_rect(rc);

	/* 每首曲目名称前显示对应圆形封面头像（异步缓存，零 UI 线程解码） */
	th = get_thumb_for_track_idx(real_i);
	win_draw_circular_bitmap(g_app.rt, &g_app.gfx, g_app.br,
				 th ? th->bmp : NULL, th ? th->w : 0,
				 th ? th->h : 0, av_rc, 0.0f, &g_app.pal);
	if (real_i == cur)
		win_draw_circle_stroke(g_app.rt, g_app.br,
				       win_rect_scale(av_rc, 1.09f), 2.0f,
				       g_app.pal.primary);

	trc.left = av_rc.right + 12.0f;
	trc.right = more_rc.left - 8.0f;
	win_draw_text_over_wp(g_app.rt, g_app.br, fmt,
			      g_app.tracks[real_i].title, trc, fg,
			      DWRITE_TEXT_ALIGNMENT_LEADING,
			      g_app.wp_bmp != NULL && real_i != cur &&
			      !dragging_me,
			      g_app.cfg.mode == WIN_THEME_DARK);

	if (in_multi) {
		D2D1_RECT_F chk = win_d2d_rect(
			more_rc.left + 4.0f, more_rc.top + 4.0f, 22.0f, 22.0f);

		if (is_checked) {
			win_draw_round_fill(g_app.rt, g_app.br, chk, 6.0f,
					    g_app.pal.primary);
			win_draw_icon_check(g_app.rt, &g_app.gfx, g_app.br,
					    chk, g_app.pal.on_primary);
		} else {
			win_draw_round_stroke(g_app.rt, g_app.br, chk, 6.0f,
					      1.6f, g_app.pal.outline);
		}
		return;
	}
	if (more_hov)
		win_draw_circle_fill(g_app.rt, g_app.br, more_rc,
				     g_app.pal.state_pressed);
	else if (g_app.track_menu_open && g_app.track_menu_idx == real_i)
		win_draw_circle_fill(g_app.rt, g_app.br, more_rc,
				     g_app.pal.state_hover);
	if (!row_hov && real_i != cur &&
	    !(g_app.track_menu_open && g_app.track_menu_idx == real_i))
		more_fg.a = 0.55f;
	win_draw_icon_more(g_app.rt, g_app.br, more_rc, more_fg);
}

static void paint_drag_insertion_line(float y0, float row_w)
{
	float rw;
	float line_y;
	D2D1_POINT_2F p0;
	D2D1_POINT_2F p1;

	if (!g_app.drag_active || g_app.drag_target_vis < 0 ||
	    g_app.drag_target_vis == g_app.drag_cand_vis)
		return;
	rw = row_w - (g_app.max_scroll > 0.0f ? 10.0f : 0.0f);
	line_y = y0 + (float)g_app.drag_target_vis * (ROW_H + ROW_GAP) -
		 ROW_GAP * 0.5f;
	if (g_app.drag_target_vis > g_app.drag_cand_vis)
		line_y += ROW_H + ROW_GAP;
	p0.x = g_app.rc_list_inner.left + 8.0f;
	p0.y = line_y;
	p1.x = g_app.rc_list_inner.left + rw - 8.0f;
	p1.y = line_y;
	ID2D1SolidColorBrush_SetColor(g_app.br, &g_app.pal.primary);
	ID2D1HwndRenderTarget_DrawLine(g_app.rt, p0, p1, (ID2D1Brush *)g_app.br,
				       2.6f, g_app.gfx.stroke_round);
}

static void paint_list_scrollbar(float scroll_y, float max_scroll)
{
	float vh;
	float total;
	float th;
	float ty;
	D2D1_COLOR_F sb;

	if (max_scroll <= 0.0f)
		return;
	vh = g_app.rc_list_inner.bottom - g_app.rc_list_inner.top;
	total = vh + max_scroll;
	th = vh * (vh / total);
	if (th < 28.0f)
		th = 28.0f;
	ty = g_app.rc_list_inner.top + (scroll_y / max_scroll) * (vh - th);
	sb = g_app.pal.outline;
	sb.a = 0.45f;
	win_draw_round_fill(
		g_app.rt, g_app.br,
		win_d2d_rect(g_app.rc_list_inner.right - 4.0f, ty, 4.0f, th),
		2.0f, sb);
}

static void paint_home_page(void)
{
	static const wchar_t *const titles[HOME_CARD_COUNT] = {
		L"歌单", L"收藏", L"曲库",
	};
	wchar_t sub[64];
	int i;

	for (i = 0; i < HOME_CARD_COUNT; ++i) {
		D2D1_RECT_F rc = g_app.rc_home_cards[i];
		D2D1_RECT_F mrc = g_app.rc_home_more[i];
		bool hov_more = g_app.hover_kind == HIT_HOME_CARD_MORE &&
				g_app.hover_idx == i;
		bool hov = (g_app.hover_kind == HIT_HOME_CARD || hov_more) &&
			   g_app.hover_idx == i;
		bool prs = g_app.press_kind == HIT_HOME_CARD &&
			   g_app.press_idx == i;
		D2D1_RECT_F dr = prs ? win_rect_scale(rc, 0.97f)
				     : (hov ? win_rect_scale(rc, 1.02f) : rc);
		D2D1_RECT_F cover_rc = win_d2d_rect(
			dr.left + 12.0f, dr.top + 12.0f,
			(dr.right - dr.left) - 24.0f,
			(dr.bottom - dr.top) - 78.0f);
		D2D1_RECT_F t_rc = win_d2d_rect(
			dr.left + 16.0f, cover_rc.bottom + 10.0f,
			(dr.right - dr.left) - 32.0f, 28.0f);
		D2D1_RECT_F s_rc = win_d2d_rect(
			dr.left + 16.0f, t_rc.bottom + 2.0f,
			(dr.right - dr.left) - 32.0f, 20.0f);
		D2D1_COLOR_F cbg = g_app.pal.panel_list;
		D2D1_COLOR_F bdr = hov ? g_app.pal.primary
				       : g_app.pal.outline_variant;
		struct thumb_slot *th = get_thumb_for_home_card(
			(enum win_home_card)i);

		cbg.a = hov ? 0.88f : 0.78f;
		bdr.a = hov ? 0.92f : 0.44f;
		win_draw_soft_shadow(g_app.rt, g_app.br, dr, 24.0f,
				     g_app.cfg.mode == WIN_THEME_DARK);
		win_draw_round_fill(g_app.rt, g_app.br, dr, 24.0f, cbg);
		win_draw_round_stroke(g_app.rt, g_app.br, dr, 24.0f,
				      hov ? 1.8f : 1.0f, bdr);

		if (th && th->bmp) {
			win_draw_rounded_bitmap(g_app.rt, &g_app.gfx, th->bmp,
						th->w, th->h, cover_rc,
						18.0f, 1.0f);
		} else {
			D2D1_COLOR_F tbg =
				i == HOME_CARD_PLAYLISTS
					? g_app.pal.secondary_container
					: (i == HOME_CARD_FAVORITES
						? g_app.pal.tertiary_container
						: g_app.pal.primary_container);
			D2D1_COLOR_F tfg =
				i == HOME_CARD_PLAYLISTS
					? g_app.pal.on_secondary_container
					: (i == HOME_CARD_FAVORITES
						? g_app.pal.on_tertiary_container
						: g_app.pal.on_primary_container);
			float isz = 64.0f;
			D2D1_RECT_F ic = win_d2d_rect(
				(cover_rc.left + cover_rc.right - isz) * 0.5f,
				(cover_rc.top + cover_rc.bottom - isz) * 0.5f,
				isz, isz);

			win_draw_round_fill(g_app.rt, g_app.br, cover_rc,
					    18.0f, tbg);
			if (i == HOME_CARD_PLAYLISTS)
				win_draw_icon_playlist_big(
					g_app.rt, &g_app.gfx, g_app.br, ic,
					tfg);
			else if (i == HOME_CARD_FAVORITES)
				win_draw_icon_heart(g_app.rt, &g_app.gfx,
						    g_app.br, ic, true, tfg);
			else
				win_draw_icon_library_big(
					g_app.rt, &g_app.gfx, g_app.br, ic,
					tfg);
		}

		if (i == HOME_CARD_PLAYLISTS)
			win_swprintf(sub, 64, L"共 %d 个歌单",
				   g_app.playlists.count);
		else if (i == HOME_CARD_FAVORITES)
			win_swprintf(sub, 64, L"共 %d 首收藏",
				   g_app.favorites.count);
		else
			win_swprintf(sub, 64, L"共 %d 首曲目",
				   g_app.track_count);
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_headline,
			      titles[i], t_rc, g_app.pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small,
			      sub, s_rc, g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_LEADING);

		/* 卡片右上角三点按钮（更换/恢复入口大封面） */
		if (hov || (g_app.home_ctx_open && g_app.home_ctx_card == i)) {
			D2D1_COLOR_F mbg = { 0.0f, 0.0f, 0.0f,
					     hov_more ? 0.62f : 0.42f };
			D2D1_COLOR_F mfg = { 1.0f, 1.0f, 1.0f, 0.95f };

			win_draw_circle_fill(g_app.rt, g_app.br, mrc, mbg);
			win_draw_icon_more(g_app.rt, g_app.br, mrc, mfg);
		}
	}
}

static void playlist_card_rects(int idx, float ry, float rw,
				D2D1_RECT_F *rc_card, D2D1_RECT_F *rc_cov,
				D2D1_RECT_F *rc_more)
{
	D2D1_RECT_F c = win_d2d_rect(g_app.rc_list_inner.left, ry,
				     rw, PL_ROW_H);

	(void)idx;
	*rc_card = c;
	*rc_cov = win_d2d_rect(c.left + 12.0f, c.top + (PL_ROW_H - 50.0f) * 0.5f,
			       50.0f, 50.0f);
	*rc_more = win_d2d_rect(c.right - 12.0f - 34.0f,
				c.top + (PL_ROW_H - 34.0f) * 0.5f,
				34.0f, 34.0f);
}

static void paint_playlists_page(void)
{
	wchar_t buf[160];
	int i;

	if (g_app.view == VIEW_PLAYLISTS) {
		/* 歌单总览页 */
		if (g_app.playlists.count == 0) {
			bool hov = g_app.hover_kind == HIT_PL_ADD_NEW;
			bool prs = g_app.press_kind == HIT_PL_ADD_NEW;
			D2D1_RECT_F brc = prs
					  ? win_rect_scale(g_app.rc_pl_add_btn,
							   0.97f)
					  : g_app.rc_pl_add_btn;

			win_draw_pill_fill(g_app.rt, g_app.br, brc,
					   g_app.pal.primary);
			if (prs)
				win_draw_pill_fill(g_app.rt, g_app.br, brc,
						   g_app.pal.state_primary_press);
			else if (hov)
				win_draw_pill_fill(g_app.rt, g_app.br, brc,
						   g_app.pal.state_primary_hover);
			win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label,
				      L"+ 添加新歌单", brc,
				      g_app.pal.on_primary,
				      DWRITE_TEXT_ALIGNMENT_CENTER);
			return;
		}

		/* 顶部标题 + 添加新歌单按钮 */
		win_swprintf(buf, 160, L"我的歌单（%d）", g_app.playlists.count);
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_title, buf,
			      g_app.rc_pl_header, g_app.pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
		{
			bool hov = g_app.hover_kind == HIT_PL_ADD_NEW;
			bool prs = g_app.press_kind == HIT_PL_ADD_NEW;
			D2D1_RECT_F brc = prs
					  ? win_rect_scale(g_app.rc_pl_add_btn,
							   0.97f)
					  : g_app.rc_pl_add_btn;

			win_draw_pill_fill(g_app.rt, g_app.br, brc,
					   g_app.pal.primary);
			if (prs)
				win_draw_pill_fill(g_app.rt, g_app.br, brc,
						   g_app.pal.state_primary_press);
			else if (hov)
				win_draw_pill_fill(g_app.rt, g_app.br, brc,
						   g_app.pal.state_primary_hover);
			win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label,
				      L"+ 添加新歌单", brc,
				      g_app.pal.on_primary,
				      DWRITE_TEXT_ALIGNMENT_CENTER);
		}

		ID2D1HwndRenderTarget_PushAxisAlignedClip(
			g_app.rt, &g_app.rc_list_inner,
			D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
		for (i = 0; i < g_app.playlists.count; ++i) {
			float y0 = g_app.rc_list_inner.top - g_app.pl_scroll_y;
			float ry = y0 + (float)i * (PL_ROW_H + PL_ROW_GAP);
			float rw = (g_app.rc_list_inner.right -
				    g_app.rc_list_inner.left) -
				   (g_app.pl_max_scroll > 0.0f ? 10.0f : 0.0f);
			D2D1_RECT_F rc_c, rc_cov, rc_more, t_name, t_sub;
			D2D1_COLOR_F mfg = g_app.pal.on_surface_variant;
			struct thumb_slot *th;
			bool more_hov = g_app.hover_kind == HIT_PL_CARD_MORE &&
					g_app.hover_idx == i;
			bool hov_card = g_app.hover_idx == i &&
					(g_app.hover_kind == HIT_PL_CARD ||
					 g_app.hover_kind == HIT_PL_CARD_COVER ||
					 more_hov);

			if (ry + PL_ROW_H < g_app.rc_list_inner.top)
				continue;
			if (ry > g_app.rc_list_inner.bottom)
				break;
			playlist_card_rects(i, ry, rw, &rc_c, &rc_cov,
					    &rc_more);
			if (g_app.press_kind == HIT_PL_CARD &&
			    g_app.press_idx == i)
				win_draw_round_fill(g_app.rt, g_app.br, rc_c,
						    16.0f,
						    g_app.pal.state_pressed);
			else if (hov_card)
				win_draw_round_fill(g_app.rt, g_app.br, rc_c,
						    16.0f,
						    g_app.pal.state_hover);

			th = get_thumb_for_playlist(&g_app.playlists.items[i]);
			win_draw_circular_bitmap(
				g_app.rt, &g_app.gfx, g_app.br,
				th ? th->bmp : NULL, th ? th->w : 0,
				th ? th->h : 0, rc_cov, 0.0f, &g_app.pal);
			if (g_app.hover_kind == HIT_PL_CARD_COVER &&
			    g_app.hover_idx == i)
				win_draw_circle_stroke(
					g_app.rt, g_app.br,
					win_rect_scale(rc_cov, 1.08f), 2.0f,
					g_app.pal.primary);

			t_name = win_d2d_rect(rc_cov.right + 14.0f,
					      rc_c.top + 12.0f,
					      rc_more.left -
					      (rc_cov.right + 22.0f), 24.0f);
			t_sub = win_d2d_rect(t_name.left, rc_c.top + 38.0f,
					     t_name.right - t_name.left, 20.0f);
			win_draw_text_over_wp(g_app.rt, g_app.br,
					      g_app.gfx.fmt_title,
					      g_app.playlists.items[i].name,
					      t_name, g_app.pal.on_surface,
					      DWRITE_TEXT_ALIGNMENT_LEADING,
					      g_app.wp_bmp != NULL,
					      g_app.cfg.mode == WIN_THEME_DARK);
			win_swprintf(buf, 160, L"%d 首曲目",
				   g_app.playlists.items[i].track_count);
			win_draw_text_over_wp(g_app.rt, g_app.br,
					      g_app.gfx.fmt_label, buf, t_sub,
					      g_app.pal.on_surface_variant,
					      DWRITE_TEXT_ALIGNMENT_LEADING,
					      g_app.wp_bmp != NULL,
					      g_app.cfg.mode == WIN_THEME_DARK);

			if (more_hov)
				win_draw_circle_fill(g_app.rt, g_app.br,
						     rc_more,
						     g_app.pal.state_pressed);
			else if (g_app.pl_ctx_open && g_app.pl_ctx_idx == i)
				win_draw_circle_fill(g_app.rt, g_app.br,
						     rc_more,
						     g_app.pal.state_hover);
			if (!hov_card &&
			    !(g_app.pl_ctx_open && g_app.pl_ctx_idx == i))
				mfg.a = 0.62f;
			win_draw_icon_more(g_app.rt, g_app.br, rc_more, mfg);
		}
		paint_list_scrollbar(g_app.pl_scroll_y, g_app.pl_max_scroll);
		ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
		return;
	}

	/* 歌单详情页 */
	if (g_app.active_playlist_idx >= 0 &&
	    g_app.active_playlist_idx < g_app.playlists.count) {
		const struct win_playlist *pl =
			&g_app.playlists.items[g_app.active_playlist_idx];
		struct thumb_slot *th = get_thumb_for_playlist(pl);
		D2D1_RECT_F t_name = win_d2d_rect(
			g_app.rc_pl_hdr_cover.right + 16.0f,
			g_app.rc_pl_header.top + 11.0f,
			g_app.rc_pl_hdr_play.left -
			(g_app.rc_pl_hdr_cover.right + 24.0f), 28.0f);
		D2D1_RECT_F t_sub = win_d2d_rect(
			t_name.left, g_app.rc_pl_header.top + 43.0f,
			t_name.right - t_name.left, 20.0f);
		int cur = find_track(g_app.playing);
		float y0 = g_app.rc_list_inner.top - g_app.scroll_y;
		float row_w = g_app.rc_list_inner.right -
			      g_app.rc_list_inner.left;

		win_draw_circular_bitmap(
			g_app.rt, &g_app.gfx, g_app.br,
			th ? th->bmp : NULL, th ? th->w : 0, th ? th->h : 0,
			g_app.rc_pl_hdr_cover, 0.0f, &g_app.pal);
		if (g_app.hover_kind == HIT_PL_HDR_COVER)
			win_draw_circle_stroke(
				g_app.rt, g_app.br,
				win_rect_scale(g_app.rc_pl_hdr_cover, 1.08f),
				2.0f, g_app.pal.primary);

		win_draw_text_over_wp(g_app.rt, g_app.br,
				      g_app.gfx.fmt_headline, pl->name, t_name,
				      g_app.pal.on_surface,
				      DWRITE_TEXT_ALIGNMENT_LEADING,
				      g_app.wp_bmp != NULL,
				      g_app.cfg.mode == WIN_THEME_DARK);
		win_swprintf(buf, 160, L"共 %d 首曲目", g_app.vis_count);
		win_draw_text_over_wp(g_app.rt, g_app.br, g_app.gfx.fmt_label,
				      buf, t_sub, g_app.pal.on_surface_variant,
				      DWRITE_TEXT_ALIGNMENT_LEADING,
				      g_app.wp_bmp != NULL,
				      g_app.cfg.mode == WIN_THEME_DARK);

		win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_pl_hdr_play,
				   g_app.pal.primary);
		if (g_app.hover_kind == HIT_PL_HDR_PLAY_ALL)
			win_draw_pill_fill(g_app.rt, g_app.br,
					   g_app.rc_pl_hdr_play,
					   g_app.pal.state_primary_hover);
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label,
			      L"播放全部", g_app.rc_pl_hdr_play,
			      g_app.pal.on_primary,
			      DWRITE_TEXT_ALIGNMENT_CENTER);

		win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_pl_hdr_add,
				   g_app.pal.secondary_container);
		if (g_app.hover_kind == HIT_PL_HDR_ADD_TRACKS)
			win_draw_pill_fill(g_app.rt, g_app.br,
					   g_app.rc_pl_hdr_add,
					   g_app.pal.state_hover);
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label,
			      L"+ 添加歌曲", g_app.rc_pl_hdr_add,
			      g_app.pal.on_secondary_container,
			      DWRITE_TEXT_ALIGNMENT_CENTER);

		if (g_app.hover_kind == HIT_PL_HDR_MORE)
			win_draw_circle_fill(g_app.rt, g_app.br,
					     g_app.rc_pl_hdr_more,
					     g_app.pal.state_hover);
		win_draw_icon_more(g_app.rt, g_app.br, g_app.rc_pl_hdr_more,
				   g_app.pal.on_surface_variant);

		ID2D1HwndRenderTarget_PushAxisAlignedClip(
			g_app.rt, &g_app.rc_list_inner,
			D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
		if (g_app.vis_count == 0) {
			win_draw_text(
				g_app.rt, g_app.br, g_app.gfx.fmt_regular,
				L"该歌单暂无曲目，点击右上角“+ 添加歌曲”即可勾选曲库曲目",
				g_app.rc_list_inner,
				g_app.pal.on_surface_variant,
				DWRITE_TEXT_ALIGNMENT_CENTER);
		}
		for (i = 0; i < g_app.vis_count; ++i) {
			float ry = y0 + (float)i * (ROW_H + ROW_GAP);
			float rw = row_w - (g_app.max_scroll > 0.0f
					    ? 10.0f : 0.0f);

			if (ry + ROW_H < g_app.rc_list_inner.top)
				continue;
			if (ry > g_app.rc_list_inner.bottom)
				break;
			paint_track_row(i, g_app.vis_indices[i], cur, ry, rw);
		}
		paint_drag_insertion_line(y0, row_w);
		paint_list_scrollbar(g_app.scroll_y, g_app.max_scroll);
		ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
	}
}

static void paint_favorites_page(void)
{
	int cur = find_track(g_app.playing);
	float y0 = g_app.rc_list_inner.top - g_app.scroll_y;
	float row_w = g_app.rc_list_inner.right - g_app.rc_list_inner.left;
	D2D1_RECT_F hic = win_d2d_rect(g_app.rc_pl_header.left,
				       g_app.rc_pl_header.top + 6.0f,
				       32.0f, 32.0f);
	D2D1_RECT_F t_rc = win_d2d_rect(
		hic.right + 10.0f, g_app.rc_pl_header.top + 4.0f,
		g_app.rc_fav_play_all.left - (hic.right + 18.0f), 36.0f);
	wchar_t buf[96];
	int i;

	win_draw_icon_heart(g_app.rt, &g_app.gfx, g_app.br, hic, true,
			    g_app.pal.primary);
	win_swprintf(buf, 96, L"我的收藏（%d）", g_app.favorites.count);
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_title, buf, t_rc,
		      g_app.pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);

	win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_fav_play_all,
			   g_app.pal.primary);
	if (g_app.hover_kind == HIT_FAV_PLAY_ALL)
		win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_fav_play_all,
				   g_app.pal.state_primary_hover);
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label, L"播放全部",
		      g_app.rc_fav_play_all, g_app.pal.on_primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	paint_search_bar();

	ID2D1HwndRenderTarget_PushAxisAlignedClip(
		g_app.rt, &g_app.rc_list_inner,
		D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
	if (g_app.favorites.count == 0) {
		win_draw_text(
			g_app.rt, g_app.br, g_app.gfx.fmt_regular,
			L"暂无收藏曲目：在播放页点亮心形或曲目“⋮”菜单即可加入收藏",
			g_app.rc_list_inner, g_app.pal.on_surface_variant,
			DWRITE_TEXT_ALIGNMENT_CENTER);
	} else if (g_app.vis_count == 0) {
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_regular,
			      L"没有匹配当前搜索关键字的收藏曲目",
			      g_app.rc_list_inner,
			      g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}
	for (i = 0; i < g_app.vis_count; ++i) {
		float ry = y0 + (float)i * (ROW_H + ROW_GAP);
		float rw = row_w - (g_app.max_scroll > 0.0f ? 10.0f : 0.0f);

		if (ry + ROW_H < g_app.rc_list_inner.top)
			continue;
		if (ry > g_app.rc_list_inner.bottom)
			break;
		paint_track_row(i, g_app.vis_indices[i], cur, ry, rw);
	}
	if (!g_app.search_query[0])
		paint_drag_insertion_line(y0, row_w);
	paint_list_scrollbar(g_app.scroll_y, g_app.max_scroll);
	ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
}

static void paint_track_list(void)
{
	static const wchar_t *const batch_lbls[6] = {
		L"全选", L"+歌单", L"+标签", L"匹词", L"删除", L"完成",
	};
	int cur = find_track(g_app.playing);
	float y0 = g_app.rc_list_inner.top - g_app.scroll_y;
	float row_w = g_app.rc_list_inner.right - g_app.rc_list_inner.left;
	int i;

	paint_search_bar();
	win_draw_pill_chip(g_app.rt, &g_app.gfx, g_app.br, g_app.rc_lib_smart,
			   smart_filter_labels[g_app.smart_filter % 5],
			   g_app.smart_filter != 0,
			   g_app.hover_kind == HIT_LIB_SMART_CYCLE, &g_app.pal);
	win_draw_pill_chip(g_app.rt, &g_app.gfx, g_app.br, g_app.rc_lib_multi,
			   g_app.multi_mode ? L"多选中" : L"多选",
			   g_app.multi_mode,
			   g_app.hover_kind == HIT_LIB_MULTI_TOGGLE,
			   &g_app.pal);
	if (g_app.multi_mode) {
		int scnt = count_multi_sel();
		wchar_t cnt_lbl[32];

		for (i = 0; i < 6; ++i) {
			const wchar_t *lbl = batch_lbls[i];
			bool hov = g_app.hover_kind == HIT_BATCH_BTN &&
				   g_app.hover_idx == i;
			D2D1_COLOR_F bg = i == 4 ? g_app.pal.error
						 : (i == 5 ? g_app.pal.primary
							   : g_app.pal.secondary_container);
			D2D1_COLOR_F fg = i == 4 ? g_app.pal.on_error
						 : (i == 5 ? g_app.pal.on_primary
							   : g_app.pal.on_secondary_container);

			if (i == 5 && scnt > 0) {
				win_swprintf(cnt_lbl, 32, L"完成(%d)", scnt);
				lbl = cnt_lbl;
			}
			win_draw_pill_fill(g_app.rt, g_app.br,
					   g_app.rc_batch_btns[i], bg);
			if (hov)
				win_draw_pill_fill(g_app.rt, g_app.br,
						   g_app.rc_batch_btns[i],
						   g_app.pal.state_hover);
			win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small,
				      lbl, g_app.rc_batch_btns[i], fg,
				      DWRITE_TEXT_ALIGNMENT_CENTER);
		}
	}

	ID2D1HwndRenderTarget_PushAxisAlignedClip(
		g_app.rt, &g_app.rc_list_inner,
		D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

	if (g_app.track_count == 0) {
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_regular,
			      L"曲库为空：点击右上角“导入”粘贴链接或导入本地音频",
			      g_app.rc_list_inner,
			      g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	} else if (g_app.vis_count == 0) {
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_regular,
			      L"没有匹配当前搜索关键字的曲目",
			      g_app.rc_list_inner,
			      g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}
	for (i = 0; i < g_app.vis_count; ++i) {
		float ry = y0 + (float)i * (ROW_H + ROW_GAP);
		float rw = row_w - (g_app.max_scroll > 0.0f ? 10.0f : 0.0f);

		if (ry + ROW_H < g_app.rc_list_inner.top)
			continue;
		if (ry > g_app.rc_list_inner.bottom)
			break;
		paint_track_row(i, g_app.vis_indices[i], cur, ry, rw);
	}
	if (!g_app.search_query[0])
		paint_drag_insertion_line(y0, row_w);
	paint_list_scrollbar(g_app.scroll_y, g_app.max_scroll);
	ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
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
	wchar_t line_buf[300];
	const wchar_t *status_text = g_app.status;
	D2D1_COLOR_F status_col = g_app.pal.on_surface_variant;
	bool cov_hov = g_app.hover_kind == HIT_BOTTOM_COVER;

	/* 曲名左侧圆形封面头像（点击进入全屏播放页） */
	if (cov_hov)
		win_draw_circle_stroke(
			g_app.rt, g_app.br,
			win_rect_scale(g_app.rc_bottom_cover, 1.14f), 2.0f,
			g_app.pal.primary);
	win_draw_circular_bitmap(g_app.rt, &g_app.gfx, g_app.br,
				 g_app.cover_bmp, g_app.cover_w,
				 g_app.cover_h, g_app.rc_bottom_cover,
				 0.0f, &g_app.pal);

	win_draw_text_over_wp(g_app.rt, g_app.br, g_app.gfx.fmt_title,
			      now_title, g_app.rc_title, g_app.pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_LEADING,
			      g_app.wp_bmp != NULL,
			      g_app.cfg.mode == WIN_THEME_DARK);

	if (g_app.seek_dragging) {
		frac = g_app.seek_drag_frac;
		if (g_app.last_dur > 0)
			show_pos = (int64_t)(frac * (double)g_app.last_dur);
	} else if (g_app.last_dur > 0 && g_app.last_pos > 0) {
		frac = (double)g_app.last_pos / (double)g_app.last_dur;
	}
	format_mmss(a, 16, show_pos);
	format_mmss(b, 16, g_app.last_dur);
	win_swprintf(tbuf, 40, L"%ls / %ls", a, b);
	win_draw_text_over_wp(g_app.rt, g_app.br, g_app.gfx.fmt_mono, tbuf,
			      g_app.rc_time, g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_TRAILING,
			      g_app.wp_bmp != NULL,
			      g_app.cfg.mode == WIN_THEME_DARK);

	if (g_app.wf_ready) {
		double ab_a = (g_app.ab_a_ms >= 0 && g_app.last_dur > 0)
			      ? (double)g_app.ab_a_ms * 1e6 /
				(double)g_app.last_dur
			      : -1.0;
		double ab_b = (g_app.ab_b_ms >= 0 && g_app.last_dur > 0)
			      ? (double)g_app.ab_b_ms * 1e6 /
				(double)g_app.last_dur
			      : -1.0;

		win_draw_waveform_slider(
			g_app.rt, g_app.br, g_app.rc_seek, g_app.wf_bars, 64,
			frac, ab_a, ab_b, g_app.wave_phase, g_app.wave_amp,
			g_app.hover_kind == HIT_SEEK || g_app.seek_dragging,
			&g_app.pal);
	} else {
		win_draw_wavy_scrubber(
			g_app.rt, &g_app.gfx, g_app.br, g_app.rc_seek, frac,
			g_app.wave_phase, g_app.wave_amp,
			g_app.hover_kind == HIT_SEEK || g_app.seek_dragging,
			&g_app.pal);
	}

	paint_shared_controls();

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

	/* 有同步歌词且处于播放态时显示当前歌词行（去掉前缀音符，点击进入全屏播放页） */
	if (cur >= 0 && g_app.lyrics.count > 0 && !g_app.importing) {
		int li = win_lyrics_active_index(&g_app.lyrics,
						 show_pos / 1000000LL);

		if (li >= 0) {
			win_swprintf(line_buf, 300, L"%ls",
				     g_app.lyrics.lines[li].text);
			status_text = line_buf;
			status_col = g_app.pal.primary;
		}
	}
	if (g_app.hover_kind == HIT_STATUS_OPEN_NP && cur >= 0) {
		D2D1_RECT_F hrc = g_app.rc_status;

		hrc.left -= 6.0f;
		win_draw_pill_fill(g_app.rt, g_app.br, hrc,
				   g_app.pal.state_hover);
	}
	win_draw_text_over_wp(
		g_app.rt, g_app.br,
		(status_text == line_buf) ? g_app.gfx.fmt_label
					  : g_app.gfx.fmt_small,
		status_text, g_app.rc_status, status_col,
		DWRITE_TEXT_ALIGNMENT_LEADING,
		g_app.wp_bmp != NULL,
		g_app.cfg.mode == WIN_THEME_DARK);

	if (g_app.sleep_after_current) {
		win_swprintf(badge, 64, L"播完本首停止");
	} else if (fabs(g_app.cfg.playback_speed - 1.0) > 0.01 &&
		   g_app.sleep_remaining_sec > 0) {
		wchar_t sbuf[16];

		format_speed_label(sbuf, 16, g_app.cfg.playback_speed);
		win_swprintf(badge, 64, L"%ls · 定时 %02d:%02d", sbuf,
			   g_app.sleep_remaining_sec / 60,
			   g_app.sleep_remaining_sec % 60);
	} else if (g_app.sleep_remaining_sec > 0) {
		win_swprintf(badge, 64, L"定时 %02d:%02d",
			   g_app.sleep_remaining_sec / 60,
			   g_app.sleep_remaining_sec % 60);
	} else if (fabs(g_app.cfg.playback_speed - 1.0) > 0.01) {
		wchar_t sbuf[16];

		format_speed_label(sbuf, 16, g_app.cfg.playback_speed);
		win_swprintf(badge, 64, L"倍速 %ls", sbuf);
	}
	badge[63] = L'\0';
	if (badge[0])
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small, badge,
			      g_app.rc_status_badge, g_app.pal.primary,
			      DWRITE_TEXT_ALIGNMENT_TRAILING);
}

/* ---------- 全屏沉浸播放页绘制（圆形大封面 + M3 圆形动态波浪环 + 滚动歌词） ---------- */

static void paint_np_action_pill(D2D1_RECT_F rc, enum ui_hit kind,
				 const wchar_t *label, bool active)
{
	bool hov = g_app.hover_kind == kind;
	D2D1_COLOR_F bg = active ? g_app.pal.secondary_container
				 : g_app.pal.surface_highest;
	D2D1_COLOR_F fg = active ? g_app.pal.on_secondary_container
				 : g_app.pal.on_surface_variant;

	bg.a = active ? 0.90f : 0.70f;
	win_draw_pill_fill(g_app.rt, g_app.br, rc, bg);
	if (hov)
		win_draw_pill_fill(g_app.rt, g_app.br, rc,
				   g_app.pal.state_hover);
	win_draw_pill_stroke(g_app.rt, g_app.br, rc, 1.0f,
			     active ? g_app.pal.primary
				    : g_app.pal.outline_variant);
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small, label, rc, fg,
		      DWRITE_TEXT_ALIGNMENT_CENTER);
}

static float current_lyric_step_h(void)
{
	int i;

	for (i = 0; i < g_app.lyrics.count; ++i) {
		if (g_app.lyrics.lines[i].trans[0] != L'\0')
			return LYRIC_LINE_H_BI;
	}
	return LYRIC_LINE_H;
}

static void paint_now_playing_lyrics(int64_t show_pos)
{
	int active_idx;
	float view_h;
	float step_h;
	float target_scroll;
	int i;
	wchar_t off_lbl[32];

	if (!g_app.np_split_mode || g_app.lyrics.count <= 0)
		return;

	step_h = current_lyric_step_h();
	active_idx = win_lyrics_active_index(&g_app.lyrics,
					     show_pos / 1000000LL);
	view_h = g_app.rc_np_lyrics.bottom - g_app.rc_np_lyrics.top;
	target_scroll = (active_idx >= 0 ? (float)active_idx : 0.0f) *
			step_h - view_h * 0.42f;
	if (target_scroll < 0.0f)
		target_scroll = 0.0f;
	/* 用户手动滚轮查阅歌词后 4 秒内暂停自动回中，避免抢滚动条 */
	if (GetTickCount() >= g_app.lyric_manual_until_ms)
		g_app.lyric_target_y = target_scroll;
	if (fabsf(g_app.lyric_scroll_y - g_app.lyric_target_y) > 0.35f)
		sync_anim_timer();

	{
		D2D1_RECT_F clip_rc = {
			g_app.rc_np_lyrics.left + 8.0f,
			g_app.rc_np_lyrics.top + 12.0f,
			g_app.rc_np_lyrics.right - 8.0f,
			g_app.rc_np_lyrics.bottom - 8.0f,
		};

		ID2D1HwndRenderTarget_PushAxisAlignedClip(
			g_app.rt, &clip_rc,
			D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
		for (i = 0; i < g_app.lyrics.count; ++i) {
			float ly = g_app.rc_np_lyrics.top + 20.0f +
				   (float)i * step_h -
				   g_app.lyric_scroll_y;
			D2D1_RECT_F lrc = win_d2d_rect(
				g_app.rc_np_lyrics.left + 20.0f, ly,
				(g_app.rc_np_lyrics.right -
				 g_app.rc_np_lyrics.left) - 40.0f,
				step_h);
			bool is_cur = i == active_idx;
			bool hov = g_app.hover_kind == HIT_NP_LYRIC_LINE &&
				   g_app.hover_idx == i;
			bool has_tr = g_app.lyrics.lines[i].trans[0] != L'\0';
			D2D1_COLOR_F col = is_cur
					   ? g_app.pal.primary
					   : g_app.pal.on_surface_variant;

			if (ly + step_h < clip_rc.top)
				continue;
			if (ly > clip_rc.bottom)
				break;
			if (hov)
				win_draw_round_fill(g_app.rt, g_app.br, lrc,
						    10.0f,
						    g_app.pal.state_hover);
			if (!is_cur)
				col.a = 0.72f;
			if (has_tr) {
				D2D1_RECT_F mrc = win_d2d_rect(
					lrc.left, lrc.top + 2.0f,
					lrc.right - lrc.left, 28.0f);
				D2D1_RECT_F trc = win_d2d_rect(
					lrc.left, lrc.top + 29.0f,
					lrc.right - lrc.left, 20.0f);
				D2D1_COLOR_F tcol = col;

				tcol.a = is_cur ? 0.85f : 0.56f;
				if (is_cur && g_app.lyrics.lines[i].word_count > 0) {
					float sweep = win_lyrics_line_progress(
						&g_app.lyrics, i,
						show_pos / 1000000LL);
					D2D1_COLOR_F dimc = col;
					D2D1_RECT_F sc = mrc;

					dimc.a = 0.48f;
					win_draw_text(
						g_app.rt, g_app.br,
						g_app.gfx.fmt_lyric_active,
						g_app.lyrics.lines[i].text, mrc,
						dimc,
						DWRITE_TEXT_ALIGNMENT_CENTER);
					sc.right = mrc.left +
						   (mrc.right - mrc.left) *
						   sweep;
					ID2D1HwndRenderTarget_PushAxisAlignedClip(
						g_app.rt, &sc,
						D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
					win_draw_text(
						g_app.rt, g_app.br,
						g_app.gfx.fmt_lyric_active,
						g_app.lyrics.lines[i].text, mrc,
						col,
						DWRITE_TEXT_ALIGNMENT_CENTER);
					ID2D1HwndRenderTarget_PopAxisAlignedClip(
						g_app.rt);
				} else {
					win_draw_text(
						g_app.rt, g_app.br,
						is_cur ? g_app.gfx.fmt_lyric_active
						       : g_app.gfx.fmt_lyric_dim,
						g_app.lyrics.lines[i].text, mrc,
						col,
						DWRITE_TEXT_ALIGNMENT_CENTER);
				}
				win_draw_text(g_app.rt, g_app.br,
					      g_app.gfx.fmt_small,
					      g_app.lyrics.lines[i].trans, trc,
					      tcol, DWRITE_TEXT_ALIGNMENT_CENTER);
			} else {
				if (is_cur && g_app.lyrics.lines[i].word_count > 0) {
					float sweep = win_lyrics_line_progress(
						&g_app.lyrics, i,
						show_pos / 1000000LL);
					D2D1_COLOR_F dimc = col;
					D2D1_RECT_F sc = lrc;

					dimc.a = 0.48f;
					win_draw_text(
						g_app.rt, g_app.br,
						g_app.gfx.fmt_lyric_active,
						g_app.lyrics.lines[i].text, lrc,
						dimc,
						DWRITE_TEXT_ALIGNMENT_CENTER);
					sc.right = lrc.left +
						   (lrc.right - lrc.left) *
						   sweep;
					ID2D1HwndRenderTarget_PushAxisAlignedClip(
						g_app.rt, &sc,
						D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
					win_draw_text(
						g_app.rt, g_app.br,
						g_app.gfx.fmt_lyric_active,
						g_app.lyrics.lines[i].text, lrc,
						col,
						DWRITE_TEXT_ALIGNMENT_CENTER);
					ID2D1HwndRenderTarget_PopAxisAlignedClip(
						g_app.rt);
				} else {
					win_draw_text(
						g_app.rt, g_app.br,
						is_cur ? g_app.gfx.fmt_lyric_active
						       : g_app.gfx.fmt_lyric_dim,
						g_app.lyrics.lines[i].text, lrc,
						col,
						DWRITE_TEXT_ALIGNMENT_CENTER);
				}
			}
		}
		ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
	}

	/* 底部快捷歌词偏移微调胶囊（-0.5s / 偏移归零 / +0.5s） */
	win_swprintf(off_lbl, 32, L"偏移 %+.1fs",
		     (double)g_app.lyrics.offset_ms / 1000.0);
	paint_np_action_pill(g_app.rc_np_lrc_minus, HIT_NP_LRC_MINUS,
			     L"-0.5s", false);
	paint_np_action_pill(g_app.rc_np_lrc_reset, HIT_NP_LRC_RESET,
			     off_lbl, g_app.lyrics.offset_ms != 0);
	paint_np_action_pill(g_app.rc_np_lrc_plus, HIT_NP_LRC_PLUS,
			     L"+0.5s", false);
}

static void paint_now_playing_page(void)
{
	int cur = find_track(g_app.playing);
	const wchar_t *now_title = cur >= 0 ? g_app.tracks[cur].title
					    : L"未播放";
	double frac = 0.0;
	int64_t show_pos = g_app.last_pos;
	wchar_t a[16], b[16], tbuf[40];
	D2D1_COLOR_F scrim = g_app.pal.surface;
	D2D1_RECT_F full = win_d2d_rect(0.0f, 0.0f, g_app.win_w, g_app.win_h);

	/* 沉浸背景：完整封面柔焦模糊图或全局壁纸 + 通透可读性遮罩 */
	if (g_app.cfg.now_playing_blur_bg && g_app.blur_bmp) {
		win_draw_cover_bitmap(g_app.rt, g_app.blur_bmp,
				      g_app.blur_w, g_app.blur_h,
				      g_app.win_w, g_app.win_h);
		scrim.a = g_app.cfg.mode == WIN_THEME_DARK ? 0.34f : 0.28f;
		ID2D1SolidColorBrush_SetColor(g_app.br, &scrim);
		ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &full,
						    (ID2D1Brush *)g_app.br);
	} else if (g_app.wp_bmp) {
		win_draw_cover_bitmap(g_app.rt, g_app.wp_bmp,
				      g_app.wp_w, g_app.wp_h,
				      g_app.win_w, g_app.win_h);
		scrim.a = g_app.cfg.mode == WIN_THEME_DARK ? 0.45f : 0.36f;
		ID2D1SolidColorBrush_SetColor(g_app.br, &scrim);
		ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &full,
						    (ID2D1Brush *)g_app.br);
	} else {
		ID2D1SolidColorBrush_SetColor(g_app.br, &g_app.pal.surface);
		ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &full,
						    (ID2D1Brush *)g_app.br);
	}

	if (g_app.seek_dragging || g_app.ring_dragging) {
		frac = g_app.seek_drag_frac;
		if (g_app.last_dur > 0)
			show_pos = (int64_t)(frac * (double)g_app.last_dur);
	} else if (g_app.last_dur > 0 && g_app.last_pos > 0) {
		frac = (double)g_app.last_pos / (double)g_app.last_dur;
	}

	/* 柔和投影 + 大圆形封面 + 外圈 M3 Expressive 动态波浪进度环 */
	{
		D2D1_ELLIPSE glow = {
			{ g_app.np_ring_cx, g_app.np_ring_cy + 4.0f },
			(g_app.rc_np_cover.right - g_app.rc_np_cover.left) *
			0.52f,
			(g_app.rc_np_cover.bottom - g_app.rc_np_cover.top) *
			0.52f,
		};
		D2D1_COLOR_F gc = { 0.0f, 0.0f, 0.0f,
				    g_app.cfg.mode == WIN_THEME_DARK
					? 0.28f : 0.14f };

		ID2D1SolidColorBrush_SetColor(g_app.br, &gc);
		ID2D1HwndRenderTarget_FillEllipse(g_app.rt, &glow,
						  (ID2D1Brush *)g_app.br);
	}

	win_draw_polar_wavy_ring(
		g_app.rt, &g_app.gfx, g_app.br,
		g_app.np_ring_cx, g_app.np_ring_cy, g_app.np_ring_r,
		frac, g_app.wave_phase, g_app.wave_amp,
		g_app.cfg.wavy_ring_enabled,
		g_app.hover_kind == HIT_NP_RING || g_app.ring_dragging,
		&g_app.pal);

	win_draw_circular_bitmap(
		g_app.rt, &g_app.gfx, g_app.br, g_app.cover_bmp,
		g_app.cover_w, g_app.cover_h,
		g_app.rc_np_cover,
		g_app.cfg.cover_vinyl_spin ? g_app.cover_spin_deg : 0.0f,
		&g_app.pal);

	/* 鼠标悬停在大封面上时浮现“点击更换封面”引导胶囊 */
	if (g_app.hover_kind == HIT_NP_COVER && cur >= 0) {
		D2D1_RECT_F tip = win_d2d_rect(
			g_app.np_ring_cx - 56.0f,
			g_app.rc_np_cover.bottom - 42.0f, 112.0f, 28.0f);
		D2D1_COLOR_F tbg = { 0.0f, 0.0f, 0.0f, 0.56f };
		D2D1_COLOR_F tfg = { 1.0f, 1.0f, 1.0f, 0.96f };

		win_draw_pill_fill(g_app.rt, g_app.br, tip, tbg);
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small,
			      L"点击更换封面", tip, tfg,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}

	/* 右侧滚动同步歌词（无外框，居中悬浮；纯音乐时大圆封面自动居中） */
	paint_now_playing_lyrics(show_pos);

	/* 底部沉浸控制区（取消外框模版，直接贴合柔焦背景） */
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_headline, now_title,
		      g_app.rc_title, g_app.pal.on_surface,
		      DWRITE_TEXT_ALIGNMENT_LEADING);

	if (cur >= 0) {
		wchar_t spd_lbl[32];
		wchar_t spd_num[16];
		bool is_fav = win_favorites_contains(&g_app.favorites,
						     g_app.tracks[cur].fname);
		bool fav_hov = g_app.hover_kind == HIT_NP_BTN_FAV;
		D2D1_RECT_F frc = g_app.press_kind == HIT_NP_BTN_FAV
				  ? win_rect_scale(g_app.rc_np_btn_fav, 0.90f)
				  : g_app.rc_np_btn_fav;
		const wchar_t *lyr_lbl =
			g_app.lyrics.count > 0
				? (g_app.np_show_lyrics ? L"隐藏歌词"
							: L"显示歌词")
				: (g_app.fetching_lyrics ? L"匹配中…"
							 : L"匹配歌词");

		if (is_fav)
			win_draw_circle_fill(g_app.rt, g_app.br, frc,
					     g_app.pal.primary_container);
		else if (fav_hov)
			win_draw_circle_fill(g_app.rt, g_app.br, frc,
					     g_app.pal.state_hover);
		win_draw_icon_heart(g_app.rt, &g_app.gfx, g_app.br, frc,
				    is_fav,
				    is_fav ? g_app.pal.primary
					   : g_app.pal.on_surface_variant);

		format_speed_label(spd_num, 16, g_app.cfg.playback_speed);
		win_swprintf(spd_lbl, 32, L"倍速 %ls", spd_num);
		spd_lbl[31] = L'\0';
		paint_np_action_pill(g_app.rc_np_btn_flrc, HIT_NP_BTN_FLRC,
				     L"桌面词", g_app.cfg.desktop_lyrics);
		paint_np_action_pill(
			g_app.rc_np_btn_speed, HIT_NP_BTN_SPEED, spd_lbl,
			g_app.speed_menu_open ||
			fabs(g_app.cfg.playback_speed - 1.0) >= 0.02);
		paint_np_action_pill(g_app.rc_np_btn_lyrics, HIT_NP_BTN_LYRICS,
				     lyr_lbl,
				     g_app.lyrics.count > 0 &&
				     g_app.np_show_lyrics);
	}

	format_mmss(a, 16, show_pos);
	format_mmss(b, 16, g_app.last_dur);
	win_swprintf(tbuf, 40, L"%ls / %ls", a, b);
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_mono, tbuf,
		      g_app.rc_time, g_app.pal.on_surface_variant,
		      DWRITE_TEXT_ALIGNMENT_TRAILING);

	if (g_app.wf_ready) {
		double ab_a = (g_app.ab_a_ms >= 0 && g_app.last_dur > 0)
			      ? (double)g_app.ab_a_ms * 1e6 /
				(double)g_app.last_dur
			      : -1.0;
		double ab_b = (g_app.ab_b_ms >= 0 && g_app.last_dur > 0)
			      ? (double)g_app.ab_b_ms * 1e6 /
				(double)g_app.last_dur
			      : -1.0;

		win_draw_waveform_slider(
			g_app.rt, g_app.br, g_app.rc_seek, g_app.wf_bars, 64,
			frac, ab_a, ab_b, g_app.wave_phase, g_app.wave_amp,
			g_app.hover_kind == HIT_SEEK || g_app.seek_dragging,
			&g_app.pal);
	} else {
		win_draw_wavy_scrubber(
			g_app.rt, &g_app.gfx, g_app.br, g_app.rc_seek, frac,
			g_app.wave_phase, g_app.wave_amp,
			g_app.hover_kind == HIT_SEEK || g_app.seek_dragging,
			&g_app.pal);
	}

	paint_shared_controls();

	if (cur >= 0) {
		wchar_t la[24], lb[24];
		bool has_a = g_app.ab_a_ms >= 0;
		bool has_b = has_a && g_app.ab_b_ms > g_app.ab_a_ms;

		if (has_a)
			win_swprintf(la, 24, L"A %d:%02d",
				     (int)(g_app.ab_a_ms / 60000LL),
				     (int)((g_app.ab_a_ms / 1000LL) % 60LL));
		else
			win_swprintf(la, 24, L"设 A 点");
		if (has_b)
			win_swprintf(lb, 24, L"B %d:%02d",
				     (int)(g_app.ab_b_ms / 60000LL),
				     (int)((g_app.ab_b_ms / 1000LL) % 60LL));
		else
			win_swprintf(lb, 24, L"设 B 点");
		paint_np_action_pill(g_app.rc_np_ab_a, HIT_NP_BTN_AB_A,
				     la, has_a);
		paint_np_action_pill(g_app.rc_np_ab_b, HIT_NP_BTN_AB_B,
				     lb, has_b);
		paint_np_action_pill(g_app.rc_np_ab_trim, HIT_NP_BTN_AB_TRIM,
				     L"裁剪 AB", has_b);
		paint_np_action_pill(g_app.rc_np_poster, HIT_NP_BTN_POSTER,
				     L"歌词海报", false);
		paint_np_action_pill(g_app.rc_np_edit_lrc, HIT_NP_BTN_EDIT_LRC,
				     L"编辑歌词", false);
	}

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
}

/* ---------- 浮层菜单绘制 ---------- */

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
	if (item == 5) {
		wchar_t p[WIN_PATH_CAP];
		bool is_cust = false;

		if (g_app.track_menu_idx < 0 ||
		    g_app.track_menu_idx >= g_app.track_count)
			return false;
		win_covers_get_path(g_app.tracks[g_app.track_menu_idx].fname,
				    p, WIN_PATH_CAP, &is_cust);
		return is_cust;
	}
	if (item == 13)
		return !g_app.search_query[0] && g_app.track_menu_vis > 0;
	if (item == 14)
		return !g_app.search_query[0] && g_app.track_menu_vis >= 0 &&
		       g_app.track_menu_vis + 1 < g_app.vis_count;
	return true;
}

static void paint_speed_menu(void)
{
	D2D1_RECT_F mrc = g_app.rc_speed_menu;
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	int i;

	if (!g_app.speed_menu_open)
		return;
	win_draw_soft_shadow(g_app.rt, g_app.br, mrc, 14.0f,
			     g_app.cfg.mode == WIN_THEME_DARK);
	win_draw_round_fill(g_app.rt, g_app.br, mrc, 14.0f, g_app.pal.menu_bg);
	win_draw_round_stroke(g_app.rt, g_app.br, mrc, 14.0f, 1.0f, bdr);
	for (i = 0; i < SPEED_MENU_COUNT; ++i) {
		float iy = mrc.top + MENU_PAD + (float)i * SPEED_MENU_ITEM_H;
		D2D1_RECT_F irc = win_d2d_rect(
			mrc.left + MENU_PAD, iy + 2.0f,
			(mrc.right - mrc.left) - MENU_PAD * 2.0f,
			SPEED_MENU_ITEM_H - 4.0f);
		bool sel = fabs(g_app.cfg.playback_speed - speed_opts[i]) <
			   0.02;
		bool hov = g_app.hover_kind == HIT_SPEED_MENU_ITEM &&
			   g_app.hover_idx == i;
		D2D1_COLOR_F fg = sel ? g_app.pal.on_secondary_container
				      : g_app.pal.on_surface;

		if (sel)
			win_draw_round_fill(g_app.rt, g_app.br, irc, 10.0f,
					    g_app.pal.secondary_container);
		if (hov)
			win_draw_round_fill(g_app.rt, g_app.br, irc, 10.0f,
					    g_app.pal.state_hover);
		win_draw_text(g_app.rt, g_app.br,
			      sel ? g_app.gfx.fmt_label : g_app.gfx.fmt_regular,
			      speed_opt_labels[i], irc, fg,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}
}

static void paint_pl_submenu(void)
{
	D2D1_RECT_F sm = g_app.rc_pl_submenu;
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	const wchar_t *target_fname = NULL;
	int rows = g_app.playlists.count + 1;
	int i;

	if (!g_app.track_menu_open || !g_app.pl_submenu_open)
		return;
	if (g_app.track_menu_idx >= 0 &&
	    g_app.track_menu_idx < g_app.track_count)
		target_fname = g_app.tracks[g_app.track_menu_idx].fname;

	win_draw_soft_shadow(g_app.rt, g_app.br, sm, 14.0f,
			     g_app.cfg.mode == WIN_THEME_DARK);
	win_draw_round_fill(g_app.rt, g_app.br, sm, 14.0f, g_app.pal.menu_bg);
	win_draw_round_stroke(g_app.rt, g_app.br, sm, 14.0f, 1.0f, bdr);

	for (i = 0; i < rows; ++i) {
		float iy = sm.top + TRACK_MENU_PAD +
			   (float)i * TRACK_MENU_ITEM_H;
		D2D1_RECT_F irc = win_d2d_rect(
			sm.left + TRACK_MENU_PAD, iy + 2.0f,
			(sm.right - sm.left) - TRACK_MENU_PAD * 2.0f,
			TRACK_MENU_ITEM_H - 4.0f);
		D2D1_RECT_F tx = irc;
		bool hov = g_app.hover_kind == HIT_PL_SUBMENU_ITEM &&
			   g_app.hover_idx == i;
		bool is_new = i == g_app.playlists.count;
		bool in_pl = !is_new && target_fname &&
			     win_playlists_contains(&g_app.playlists.items[i],
						    target_fname);
		D2D1_COLOR_F fg = is_new ? g_app.pal.primary
					 : g_app.pal.on_surface;

		if (hov)
			win_draw_round_fill(g_app.rt, g_app.br, irc, 10.0f,
					    g_app.pal.state_hover);
		tx.left += 12.0f;
		tx.right -= in_pl ? 28.0f : 12.0f;
		win_draw_text(g_app.rt, g_app.br,
			      is_new ? g_app.gfx.fmt_label
				     : g_app.gfx.fmt_regular,
			      is_new ? L"+ 新建歌单并加入"
				     : g_app.playlists.items[i].name,
			      tx, fg, DWRITE_TEXT_ALIGNMENT_LEADING);
		if (in_pl) {
			D2D1_RECT_F chk = win_d2d_rect(
				irc.right - 24.0f, irc.top, 16.0f,
				irc.bottom - irc.top);

			win_draw_icon_check(g_app.rt, &g_app.gfx, g_app.br,
					    chk, g_app.pal.primary);
		}
	}
}

static void paint_track_menu(void)
{
	D2D1_RECT_F mrc = g_app.rc_track_menu;
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	bool in_pl = g_app.view == VIEW_PLAYLIST_DETAIL &&
		     g_app.active_playlist_idx >= 0;
	bool is_fav = g_app.track_menu_idx >= 0 &&
		      g_app.track_menu_idx < g_app.track_count &&
		      win_favorites_contains(
			      &g_app.favorites,
			      g_app.tracks[g_app.track_menu_idx].fname);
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
		bool act_sub = (i == 0 && !in_pl && g_app.pl_submenu_open);
		const wchar_t *lbl = track_menu_labels[i];
		D2D1_COLOR_F fg = g_app.pal.on_surface;
		D2D1_RECT_F tx = irc;

		if (i == 0 && in_pl) {
			lbl = L"从当前歌单移除";
			fg = g_app.pal.error;
		} else if (i == 1) {
			lbl = is_fav ? L"取消收藏" : L"添加到收藏";
			if (is_fav)
				fg = g_app.pal.primary;
		} else if (i == 15) {
			fg = g_app.pal.error;
		}
		if (!en)
			fg.a = 0.38f;
		if (act_sub)
			win_draw_round_fill(g_app.rt, g_app.br, irc, 10.0f,
					    g_app.pal.secondary_container);
		else if (hov)
			win_draw_round_fill(g_app.rt, g_app.br, irc, 10.0f,
					    g_app.pal.state_hover);
		tx.left += 12.0f;
		tx.right -= 12.0f;
		win_draw_text(g_app.rt, g_app.br,
			      (i == 15 || (i == 0 && in_pl))
				? g_app.gfx.fmt_label : g_app.gfx.fmt_regular,
			      lbl, tx, fg, DWRITE_TEXT_ALIGNMENT_LEADING);
	}
	paint_pl_submenu();
}

static void paint_pl_ctx_menu(void)
{
	D2D1_RECT_F mrc = g_app.rc_pl_ctx;
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	int i;

	if (!g_app.pl_ctx_open)
		return;
	win_draw_soft_shadow(g_app.rt, g_app.br, mrc, 14.0f,
			     g_app.cfg.mode == WIN_THEME_DARK);
	win_draw_round_fill(g_app.rt, g_app.br, mrc, 14.0f, g_app.pal.menu_bg);
	win_draw_round_stroke(g_app.rt, g_app.br, mrc, 14.0f, 1.0f, bdr);
	for (i = 0; i < PL_CTX_ITEMS; ++i) {
		float iy = mrc.top + TRACK_MENU_PAD +
			   (float)i * TRACK_MENU_ITEM_H;
		D2D1_RECT_F irc = win_d2d_rect(
			mrc.left + TRACK_MENU_PAD, iy + 2.0f,
			(mrc.right - mrc.left) - TRACK_MENU_PAD * 2.0f,
			TRACK_MENU_ITEM_H - 4.0f);
		D2D1_RECT_F tx = irc;
		bool hov = g_app.hover_kind == HIT_PL_CTX_ITEM &&
			   g_app.hover_idx == i;
		D2D1_COLOR_F fg = i == PL_CTX_ITEMS - 1 ? g_app.pal.error
							: g_app.pal.on_surface;

		if (hov)
			win_draw_round_fill(g_app.rt, g_app.br, irc, 10.0f,
					    g_app.pal.state_hover);
		tx.left += 12.0f;
		tx.right -= 12.0f;
		win_draw_text(g_app.rt, g_app.br,
			      i == PL_CTX_ITEMS - 1 ? g_app.gfx.fmt_label
						    : g_app.gfx.fmt_regular,
			      pl_ctx_labels[i], tx, fg,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
	}
}

static void paint_home_ctx_menu(void)
{
	D2D1_RECT_F mrc = g_app.rc_home_ctx;
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	int i;

	if (!g_app.home_ctx_open)
		return;
	win_draw_soft_shadow(g_app.rt, g_app.br, mrc, 14.0f,
			     g_app.cfg.mode == WIN_THEME_DARK);
	win_draw_round_fill(g_app.rt, g_app.br, mrc, 14.0f, g_app.pal.menu_bg);
	win_draw_round_stroke(g_app.rt, g_app.br, mrc, 14.0f, 1.0f, bdr);
	for (i = 0; i < HOME_CTX_ITEMS; ++i) {
		float iy = mrc.top + TRACK_MENU_PAD +
			   (float)i * TRACK_MENU_ITEM_H;
		D2D1_RECT_F irc = win_d2d_rect(
			mrc.left + TRACK_MENU_PAD, iy + 2.0f,
			(mrc.right - mrc.left) - TRACK_MENU_PAD * 2.0f,
			TRACK_MENU_ITEM_H - 4.0f);
		D2D1_RECT_F tx = irc;
		bool hov = g_app.hover_kind == HIT_HOME_CTX_ITEM &&
			   g_app.hover_idx == i;

		if (hov)
			win_draw_round_fill(g_app.rt, g_app.br, irc, 10.0f,
					    g_app.pal.state_hover);
		tx.left += 12.0f;
		tx.right -= 12.0f;
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_regular,
			      home_ctx_labels[i], tx, g_app.pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
	}
}

static void paint_song_picker_overlay(void)
{
	D2D1_RECT_F full = win_d2d_rect(0.0f, 0.0f, g_app.win_w, g_app.win_h);
	D2D1_RECT_F prc = g_app.rc_picker_panel;
	D2D1_COLOR_F scrim = { 0.0f, 0.0f, 0.0f, 0.48f };
	D2D1_COLOR_F bdr = g_app.pal.outline_variant;
	D2D1_COLOR_F sbg = g_app.pal.surface_high;
	D2D1_COLOR_F sbdr = g_app.picker_search_focused
			    ? g_app.pal.primary : g_app.pal.outline_variant;
	D2D1_RECT_F hdr_tx;
	D2D1_RECT_F sic;
	D2D1_RECT_F stx;
	const struct win_playlist *pl;
	wchar_t title[192];
	wchar_t disp[160];
	float ease;
	int i;

	if (!g_app.picker_open || g_app.active_playlist_idx < 0 ||
	    g_app.active_playlist_idx >= g_app.playlists.count)
		return;
	pl = &g_app.playlists.items[g_app.active_playlist_idx];
	ease = ease_out_emphasized(g_app.popup_anim);
	scrim.a *= ease;

	ID2D1SolidColorBrush_SetColor(g_app.br, &scrim);
	ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &full,
					    (ID2D1Brush *)g_app.br);

	prc = win_rect_scale(prc, 0.94f + 0.06f * ease);
	win_draw_soft_shadow(g_app.rt, g_app.br, prc, 22.0f,
			     g_app.cfg.mode == WIN_THEME_DARK);
	win_draw_round_fill(g_app.rt, g_app.br, prc, 22.0f, g_app.pal.menu_bg);
	win_draw_round_stroke(g_app.rt, g_app.br, prc, 22.0f, 1.0f, bdr);

	hdr_tx = win_d2d_rect(prc.left + 18.0f, prc.top + 14.0f,
			      g_app.rc_picker_close.left - (prc.left + 26.0f),
			      34.0f);
	win_swprintf(title, 192, L"添加歌曲到「%ls」", pl->name);
	title[191] = L'\0';
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_title, title, hdr_tx,
		      g_app.pal.on_surface, DWRITE_TEXT_ALIGNMENT_LEADING);

	win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_picker_close,
			   g_app.pal.primary);
	if (g_app.hover_kind == HIT_PICKER_CLOSE)
		win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_picker_close,
				   g_app.pal.state_primary_hover);
	win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_label, L"完成",
		      g_app.rc_picker_close, g_app.pal.on_primary,
		      DWRITE_TEXT_ALIGNMENT_CENTER);

	/* 浮层内搜索框 */
	win_draw_pill_fill(g_app.rt, g_app.br, g_app.rc_picker_search, sbg);
	win_draw_pill_stroke(g_app.rt, g_app.br, g_app.rc_picker_search,
			     g_app.picker_search_focused ? 1.5f : 1.0f, sbdr);
	sic = win_d2d_rect(g_app.rc_picker_search.left + 10.0f,
			   g_app.rc_picker_search.top, 20.0f, SEARCH_H);
	win_draw_icon_search(g_app.rt, &g_app.gfx, g_app.br, sic,
			     g_app.picker_search_focused
				? g_app.pal.primary
				: g_app.pal.on_surface_variant);
	stx = g_app.rc_picker_search;
	stx.left += 34.0f;
	stx.right -= 34.0f;
	if (g_app.picker_query[0]) {
		win_swprintf(disp, 160, L"%ls%ls", g_app.picker_query,
			   g_app.picker_search_focused ? L"|" : L"");
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_regular, disp,
			      stx, g_app.pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
		win_draw_icon_win_btn(g_app.rt, &g_app.gfx, g_app.br,
				      g_app.rc_picker_search_clear,
				      WIN_CAP_CLOSE, false,
				      g_app.pal.on_surface_variant);
	} else {
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_small,
			      g_app.picker_search_focused
				? L"输入曲名搜索曲库…|"
				: L"搜索曲库歌曲，点击即可勾选加入或移除…",
			      stx, g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
	}

	ID2D1HwndRenderTarget_PushAxisAlignedClip(
		g_app.rt, &g_app.rc_picker_list,
		D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
	if (g_app.picker_count == 0) {
		win_draw_text(g_app.rt, g_app.br, g_app.gfx.fmt_regular,
			      L"曲库中暂无可添加的歌曲", g_app.rc_picker_list,
			      g_app.pal.on_surface_variant,
			      DWRITE_TEXT_ALIGNMENT_CENTER);
	}
	for (i = 0; i < g_app.picker_count; ++i) {
		int ti = g_app.picker_indices[i];
		float ry = g_app.rc_picker_list.top - g_app.picker_scroll_y +
			   (float)i * (PICKER_ROW_H + 4.0f);
		float rw = (g_app.rc_picker_list.right -
			    g_app.rc_picker_list.left) -
			   (g_app.picker_max_scroll > 0.0f ? 8.0f : 0.0f);
		D2D1_RECT_F rrc = win_d2d_rect(g_app.rc_picker_list.left, ry,
					       rw, PICKER_ROW_H);
		D2D1_RECT_F av = win_d2d_rect(rrc.left + 8.0f,
					      rrc.top + (PICKER_ROW_H - 30.0f) *
					      0.5f, 30.0f, 30.0f);
		D2D1_RECT_F chk = win_d2d_rect(
			rrc.right - 12.0f - 22.0f,
			rrc.top + (PICKER_ROW_H - 22.0f) * 0.5f, 22.0f, 22.0f);
		D2D1_RECT_F tx = win_d2d_rect(av.right + 12.0f, rrc.top,
					      chk.left - (av.right + 20.0f),
					      PICKER_ROW_H);
		bool in_pl = win_playlists_contains(pl, g_app.tracks[ti].fname);
		bool hov = g_app.hover_kind == HIT_PICKER_ROW &&
			   g_app.hover_idx == i;
		struct thumb_slot *th;

		if (ry + PICKER_ROW_H < g_app.rc_picker_list.top)
			continue;
		if (ry > g_app.rc_picker_list.bottom)
			break;
		if (in_pl) {
			D2D1_COLOR_F s = g_app.pal.secondary_container;

			s.a = 0.58f;
			win_draw_round_fill(g_app.rt, g_app.br, rrc, 12.0f, s);
		} else if (hov) {
			win_draw_round_fill(g_app.rt, g_app.br, rrc, 12.0f,
					    g_app.pal.state_hover);
		}
		th = get_thumb_for_track_idx(ti);
		win_draw_circular_bitmap(g_app.rt, &g_app.gfx, g_app.br,
					 th ? th->bmp : NULL, th ? th->w : 0,
					 th ? th->h : 0, av, 0.0f, &g_app.pal);
		win_draw_text(g_app.rt, g_app.br,
			      in_pl ? g_app.gfx.fmt_label
				    : g_app.gfx.fmt_regular,
			      g_app.tracks[ti].title, tx, g_app.pal.on_surface,
			      DWRITE_TEXT_ALIGNMENT_LEADING);
		if (in_pl) {
			win_draw_round_fill(g_app.rt, g_app.br, chk, 6.0f,
					    g_app.pal.primary);
			win_draw_icon_check(g_app.rt, &g_app.gfx, g_app.br,
					    chk, g_app.pal.on_primary);
		} else {
			win_draw_round_stroke(g_app.rt, g_app.br, chk, 6.0f,
					      1.5f, g_app.pal.outline);
		}
	}
	ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
}

static void paint_normal_scene(void)
{
	float ease = ease_out_emphasized(g_app.page_anim);
	float dx = (1.0f - ease) * 26.0f * g_app.page_dir;
	D2D1_MATRIX_3X2_F id = { 0 };
	D2D1_MATRIX_3X2_F slide = { 0 };

	id.m11 = 1.0f;
	id.m22 = 1.0f;
	slide.m11 = 1.0f;
	slide.m22 = 1.0f;
	slide.dx = dx;

	g_app.pal = g_app.pal_base;
	if (g_app.wp_bmp) {
		D2D1_RECT_F full = win_d2d_rect(0.0f, 0.0f,
						g_app.win_w, g_app.win_h);
		D2D1_COLOR_F scrim = g_app.pal.surface;
		bool dark = g_app.cfg.mode == WIN_THEME_DARK;
		float inv_a = 1.0f - (float)g_app.cfg.panel_alpha;
		float a = 0.54f - inv_a * 0.40f;
		float boost = 0.0f;

		/* 根据壁纸平均亮度自适应补偿遮罩，杜绝高光亮色壁纸吞没字符 */
		if (dark && g_app.wp_luma > 0.36f)
			boost = (g_app.wp_luma - 0.36f) * 0.48f;
		else if (!dark && g_app.wp_luma < 0.64f)
			boost = (0.64f - g_app.wp_luma) * 0.48f;
		if (boost > 0.24f)
			boost = 0.24f;
		a += boost;
		if (a < 0.22f)
			a = 0.22f;
		if (a > 0.72f)
			a = 0.72f;
		scrim.a = a;

		win_draw_cover_bitmap(g_app.rt, g_app.wp_bmp,
				      g_app.wp_w, g_app.wp_h,
				      g_app.win_w, g_app.win_h);
		ID2D1SolidColorBrush_SetColor(g_app.br, &scrim);
		ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &full,
						    (ID2D1Brush *)g_app.br);
	}
	paint_titlebar(false);

	if (fabsf(dx) > 0.25f)
		ID2D1HwndRenderTarget_SetTransform(g_app.rt, &slide);
	if (g_app.view == VIEW_HOME)
		paint_home_page();
	else if (g_app.view == VIEW_PLAYLISTS ||
		 g_app.view == VIEW_PLAYLIST_DETAIL)
		paint_playlists_page();
	else if (g_app.view == VIEW_FAVORITES)
		paint_favorites_page();
	else
		paint_track_list();
	if (fabsf(dx) > 0.25f)
		ID2D1HwndRenderTarget_SetTransform(g_app.rt, &id);

	paint_bottom_panel();
	paint_mode_menu();
	paint_track_menu();
	paint_pl_ctx_menu();
	paint_home_ctx_menu();
	paint_song_picker_overlay();
}

static void paint_main(void)
{
	RECT cr;
	float sc = dpi_scale(g_app.hwnd);
	D2D1_MATRIX_3X2_F id = { 0 };
	HRESULT hr;

	id.m11 = 1.0f;
	id.m22 = 1.0f;

	if (!ensure_rt())
		return;
	GetClientRect(g_app.hwnd, &cr);
	g_app.win_w = (float)cr.right / sc;
	g_app.win_h = (float)cr.bottom / sc;
	compute_common_titlebar_layout(g_app.win_w);

	ID2D1HwndRenderTarget_BeginDraw(g_app.rt);
	ID2D1HwndRenderTarget_SetTransform(g_app.rt, &id);
	ID2D1HwndRenderTarget_Clear(g_app.rt, &g_app.pal_base.surface);

	if (g_app.np_anim <= 0.002f) {
		compute_normal_layout(g_app.win_w, g_app.win_h);
		paint_normal_scene();
	} else if (g_app.np_anim >= 0.998f) {
		compute_now_playing_layout(g_app.win_w, g_app.win_h);
		g_app.pal = g_app.pal_np;
		paint_now_playing_page();
		paint_titlebar(true);
		paint_mode_menu();
		paint_speed_menu();
	} else {
		/* 自底向上铺满的丝滑过渡：底页轻微缩退淡暗，播放页从底部滑升 */
		float e = ease_out_emphasized(g_app.np_anim);
		float bg_sc = 1.0f - 0.032f * e;
		float cx = g_app.win_w * 0.5f;
		float cy = g_app.win_h * 0.5f;
		D2D1_MATRIX_3X2_F bg_xf = { 0 };
		float sheet_y = g_app.win_h * (1.0f - e);
		D2D1_MATRIX_3X2_F np_xf = { 0 };
		D2D1_RECT_F full = win_d2d_rect(0.0f, 0.0f,
						g_app.win_w, g_app.win_h);
		D2D1_COLOR_F dim = { 0.0f, 0.0f, 0.0f, 0.36f * e };

		bg_xf.m11 = bg_sc;
		bg_xf.m22 = bg_sc;
		bg_xf.dx = cx * (1.0f - bg_sc);
		bg_xf.dy = cy * (1.0f - bg_sc);
		np_xf.m11 = 1.0f;
		np_xf.m22 = 1.0f;
		np_xf.dy = sheet_y;

		compute_normal_layout(g_app.win_w, g_app.win_h);
		ID2D1HwndRenderTarget_SetTransform(g_app.rt, &bg_xf);
		paint_normal_scene();
		ID2D1HwndRenderTarget_SetTransform(g_app.rt, &id);
		ID2D1SolidColorBrush_SetColor(g_app.br, &dim);
		ID2D1HwndRenderTarget_FillRectangle(g_app.rt, &full,
						    (ID2D1Brush *)g_app.br);

		D2D1_RECT_F sheet_clip = win_d2d_rect(
			0.0f, sheet_y, g_app.win_w, g_app.win_h - sheet_y);

		compute_now_playing_layout(g_app.win_w, g_app.win_h);
		g_app.pal = g_app.pal_np;
		ID2D1HwndRenderTarget_PushAxisAlignedClip(
			g_app.rt, &sheet_clip,
			D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
		ID2D1HwndRenderTarget_SetTransform(g_app.rt, &np_xf);
		paint_now_playing_page();
		paint_titlebar(true);
		ID2D1HwndRenderTarget_SetTransform(g_app.rt, &id);
		ID2D1HwndRenderTarget_PopAxisAlignedClip(g_app.rt);
	}

	hr = ID2D1HwndRenderTarget_EndDraw(g_app.rt, NULL, NULL);
	if (hr == (HRESULT)D2DERR_RECREATE_TARGET)
		discard_rt();
}

/* ---------- 命中测试与交互 ---------- */

static double frac_from_ring_point(float x, float y)
{
	float ang = atan2f(y - g_app.np_ring_cy, x - g_app.np_ring_cx);
	/* 12 点钟方向（-PI/2）为 0.0，顺时针增至 1.0 */
	float rel = ang + PI_F * 0.5f;

	if (rel < 0.0f)
		rel += PI_F * 2.0f;
	return (double)(rel / (PI_F * 2.0f));
}

static enum ui_hit hit_test(float x, float y, int *out_idx)
{
	int i;

	if (out_idx)
		*out_idx = -1;

	/* 歌单“+ 添加歌曲”多选浮层优先命中 */
	if (g_app.picker_open) {
		if (win_pt_in_rect(x, y, g_app.rc_picker_close))
			return HIT_PICKER_CLOSE;
		if (g_app.picker_query[0] &&
		    win_pt_in_circle(x, y, g_app.rc_picker_search_clear))
			return HIT_PICKER_SEARCH_CLEAR;
		if (win_pt_in_rect(x, y, g_app.rc_picker_search))
			return HIT_PICKER_SEARCH;
		if (win_pt_in_rect(x, y, g_app.rc_picker_list)) {
			float ry = (y - g_app.rc_picker_list.top) +
				   g_app.picker_scroll_y;
			int idx = (int)(ry / (PICKER_ROW_H + 4.0f));

			if (idx >= 0 && idx < g_app.picker_count) {
				if (out_idx)
					*out_idx = idx;
				return HIT_PICKER_ROW;
			}
		}
		if (win_pt_in_rect(x, y, g_app.rc_picker_panel))
			return HIT_PICKER_BG;
		return HIT_PICKER_SCRIM;
	}

	if (g_app.home_ctx_open && win_pt_in_rect(x, y, g_app.rc_home_ctx)) {
		float ry = y - (g_app.rc_home_ctx.top + TRACK_MENU_PAD);
		int idx = (int)floorf(ry / TRACK_MENU_ITEM_H);

		if (idx >= 0 && idx < HOME_CTX_ITEMS) {
			if (out_idx)
				*out_idx = idx;
			return HIT_HOME_CTX_ITEM;
		}
		return HIT_HOME_CTX_BG;
	}

	if (g_app.pl_ctx_open && win_pt_in_rect(x, y, g_app.rc_pl_ctx)) {
		float ry = y - (g_app.rc_pl_ctx.top + TRACK_MENU_PAD);
		int idx = (int)floorf(ry / TRACK_MENU_ITEM_H);

		if (idx >= 0 && idx < PL_CTX_ITEMS) {
			if (out_idx)
				*out_idx = idx;
			return HIT_PL_CTX_ITEM;
		}
		return HIT_PL_CTX_BG;
	}

	if (g_app.track_menu_open && g_app.pl_submenu_open &&
	    win_pt_in_rect(x, y, g_app.rc_pl_submenu)) {
		float ry = y - (g_app.rc_pl_submenu.top + TRACK_MENU_PAD);
		int idx = (int)floorf(ry / TRACK_MENU_ITEM_H);
		int rows = g_app.playlists.count + 1;

		if (idx >= 0 && idx < rows) {
			if (out_idx)
				*out_idx = idx;
			return HIT_PL_SUBMENU_ITEM;
		}
		return HIT_PL_SUBMENU_BG;
	}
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
	if (g_app.speed_menu_open &&
	    win_pt_in_rect(x, y, g_app.rc_speed_menu)) {
		float ry = y - (g_app.rc_speed_menu.top + MENU_PAD);
		int idx = (int)floorf(ry / SPEED_MENU_ITEM_H);

		if (idx >= 0 && idx < SPEED_MENU_COUNT) {
			if (out_idx)
				*out_idx = idx;
			return HIT_SPEED_MENU_ITEM;
		}
		return HIT_SPEED_MENU_BG;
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
	if (win_pt_in_circle(x, y, g_app.rc_pin))
		return HIT_PIN;
	if ((g_app.now_playing_open || g_app.view != VIEW_HOME) &&
	    win_pt_in_rect(x, y, g_app.rc_np_back))
		return HIT_NP_BACK;

	if (win_pt_in_circle(x, y, g_app.rc_play))
		return HIT_PLAY;
	if (win_pt_in_circle(x, y, g_app.rc_prev))
		return HIT_PREV;
	if (win_pt_in_circle(x, y, g_app.rc_next))
		return HIT_NEXT;
	if (win_pt_in_rect(x, y, g_app.rc_mode))
		return HIT_MODE;
	if (win_pt_in_circle(x, y, g_app.rc_vol_mute))
		return HIT_VOL_MUTE;
	if (g_app.rc_vol_slider.right > g_app.rc_vol_slider.left &&
	    win_pt_in_rect(x, y, g_app.rc_vol_slider))
		return HIT_VOL_SLIDER;
	if (win_pt_in_rect(x, y, g_app.rc_settings))
		return HIT_SETTINGS;
	if (win_pt_in_rect(x, y, g_app.rc_seek))
		return HIT_SEEK;

	if (g_app.now_playing_open) {
		float dx = x - g_app.np_ring_cx;
		float dy = y - g_app.np_ring_cy;
		float dist = sqrtf(dx * dx + dy * dy);

		if (win_pt_in_circle(x, y, g_app.rc_np_btn_fav))
			return HIT_NP_BTN_FAV;
		if (win_pt_in_rect(x, y, g_app.rc_np_btn_flrc))
			return HIT_NP_BTN_FLRC;
		if (win_pt_in_rect(x, y, g_app.rc_np_btn_speed))
			return HIT_NP_BTN_SPEED;
		if (win_pt_in_rect(x, y, g_app.rc_np_btn_lyrics))
			return HIT_NP_BTN_LYRICS;
		if (win_pt_in_rect(x, y, g_app.rc_np_ab_a))
			return HIT_NP_BTN_AB_A;
		if (win_pt_in_rect(x, y, g_app.rc_np_ab_b))
			return HIT_NP_BTN_AB_B;
		if (win_pt_in_rect(x, y, g_app.rc_np_ab_trim))
			return HIT_NP_BTN_AB_TRIM;
		if (win_pt_in_rect(x, y, g_app.rc_np_poster))
			return HIT_NP_BTN_POSTER;
		if (win_pt_in_rect(x, y, g_app.rc_np_edit_lrc))
			return HIT_NP_BTN_EDIT_LRC;
		if (g_app.np_split_mode && g_app.lyrics.count > 0) {
			if (win_pt_in_rect(x, y, g_app.rc_np_lrc_minus))
				return HIT_NP_LRC_MINUS;
			if (win_pt_in_rect(x, y, g_app.rc_np_lrc_reset))
				return HIT_NP_LRC_RESET;
			if (win_pt_in_rect(x, y, g_app.rc_np_lrc_plus))
				return HIT_NP_LRC_PLUS;
		}
		if (fabsf(dist - g_app.np_ring_r) <= 16.0f)
			return HIT_NP_RING;
		if (win_pt_in_circle(x, y, g_app.rc_np_cover))
			return HIT_NP_COVER;
		if (g_app.np_split_mode && g_app.lyrics.count > 0 &&
		    win_pt_in_rect(x, y, g_app.rc_np_lyrics)) {
			float ry = (y - (g_app.rc_np_lyrics.top + 20.0f)) +
				   g_app.lyric_scroll_y;
			int li = (int)floorf(ry / current_lyric_step_h());

			if (li >= 0 && li < g_app.lyrics.count) {
				if (out_idx)
					*out_idx = li;
				return HIT_NP_LYRIC_LINE;
			}
		}
		return HIT_NONE;
	}

	/* 底部公共入口 */
	if (win_pt_in_circle(x, y, g_app.rc_bottom_cover))
		return HIT_BOTTOM_COVER;
	if (win_pt_in_rect(x, y, g_app.rc_status))
		return HIT_STATUS_OPEN_NP;

	/* 首页三大封面卡片命中 */
	if (g_app.view == VIEW_HOME) {
		for (i = 0; i < HOME_CARD_COUNT; ++i) {
			if (win_pt_in_circle(x, y, g_app.rc_home_more[i])) {
				if (out_idx)
					*out_idx = i;
				return HIT_HOME_CARD_MORE;
			}
			if (win_pt_in_rect(x, y, g_app.rc_home_cards[i])) {
				if (out_idx)
					*out_idx = i;
				return HIT_HOME_CARD;
			}
		}
		return HIT_NONE;
	}

	/* 歌单总览页命中区 */
	if (g_app.view == VIEW_PLAYLISTS) {
		if (win_pt_in_rect(x, y, g_app.rc_pl_add_btn))
			return HIT_PL_ADD_NEW;
		if (g_app.playlists.count > 0 &&
		    win_pt_in_rect(x, y, g_app.rc_list_inner)) {
			float ry = (y - g_app.rc_list_inner.top) +
				   g_app.pl_scroll_y;
			int idx = (int)(ry / (PL_ROW_H + PL_ROW_GAP));

			if (idx >= 0 && idx < g_app.playlists.count) {
				float card_y = g_app.rc_list_inner.top -
					       g_app.pl_scroll_y +
					       (float)idx *
					       (PL_ROW_H + PL_ROW_GAP);
				float rw = (g_app.rc_list_inner.right -
					    g_app.rc_list_inner.left) -
					   (g_app.pl_max_scroll > 0.0f
					    ? 10.0f : 0.0f);
				D2D1_RECT_F rc_c, rc_cov, rc_more;

				playlist_card_rects(idx, card_y, rw, &rc_c,
						    &rc_cov, &rc_more);
				if (win_pt_in_rect(x, y, rc_c)) {
					if (out_idx)
						*out_idx = idx;
					if (win_pt_in_circle(x, y, rc_cov))
						return HIT_PL_CARD_COVER;
					if (win_pt_in_circle(x, y, rc_more))
						return HIT_PL_CARD_MORE;
					return HIT_PL_CARD;
				}
			}
		}
		return HIT_NONE;
	}

	/* 歌单详情页头部按钮 */
	if (g_app.view == VIEW_PLAYLIST_DETAIL) {
		if (win_pt_in_circle(x, y, g_app.rc_pl_hdr_cover))
			return HIT_PL_HDR_COVER;
		if (win_pt_in_rect(x, y, g_app.rc_pl_hdr_play))
			return HIT_PL_HDR_PLAY_ALL;
		if (win_pt_in_rect(x, y, g_app.rc_pl_hdr_add))
			return HIT_PL_HDR_ADD_TRACKS;
		if (win_pt_in_circle(x, y, g_app.rc_pl_hdr_more))
			return HIT_PL_HDR_MORE;
	} else {
		if (g_app.view == VIEW_FAVORITES &&
		    win_pt_in_rect(x, y, g_app.rc_fav_play_all))
			return HIT_FAV_PLAY_ALL;
		if (g_app.view == VIEW_LIBRARY) {
			if (win_pt_in_rect(x, y, g_app.rc_lib_smart))
				return HIT_LIB_SMART_CYCLE;
			if (win_pt_in_rect(x, y, g_app.rc_lib_multi))
				return HIT_LIB_MULTI_TOGGLE;
			if (g_app.multi_mode) {
				int bi;

				for (bi = 0; bi < 6; ++bi) {
					if (win_pt_in_rect(
						    x, y,
						    g_app.rc_batch_btns[bi])) {
						if (out_idx)
							*out_idx = bi;
						return HIT_BATCH_BTN;
					}
				}
			}
		}
		if (g_app.search_query[0] &&
		    win_pt_in_circle(x, y, g_app.rc_search_clear))
			return HIT_SEARCH_CLEAR;
		if (win_pt_in_rect(x, y, g_app.rc_search_box))
			return HIT_SEARCH_BOX;
	}

	if (win_pt_in_rect(x, y, g_app.rc_list_inner)) {
		float ry = (y - g_app.rc_list_inner.top) + g_app.scroll_y;
		int idx = (int)(ry / (ROW_H + ROW_GAP));

		if (idx >= 0 && idx < g_app.vis_count) {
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

static double frac_from_rect_x(D2D1_RECT_F rc, float x)
{
	float x0 = rc.left + 4.0f;
	float span = (rc.right - 4.0f) - x0;
	double f = span > 0.0f ? (double)(x - x0) / span : 0.0;

	if (f < 0.0)
		f = 0.0;
	if (f > 1.0)
		f = 1.0;
	return f;
}

static void apply_volume_from_x(float x, bool persist)
{
	double v = frac_from_rect_x(g_app.rc_vol_slider, x);

	g_app.cfg.volume = v;
	g_app.cfg.muted = false;
	win_player_set_mute(false);
	win_player_set_volume((float)v);
	if (persist)
		win_settings_save(&g_app.cfg);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void trigger_button_ripple(enum ui_hit h, int idx, float x, float y)
{
	switch (h) {
	case HIT_IMPORT:
		spawn_ripple(g_app.rc_import, 17.0f, x, y, true);
		break;
	case HIT_PLAY:
		spawn_ripple(g_app.rc_play,
			     (g_app.rc_play.right - g_app.rc_play.left) * 0.5f,
			     x, y, true);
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
	int vis = g_app.track_menu_vis;
	bool in_pl = g_app.view == VIEW_PLAYLIST_DETAIL &&
		     g_app.active_playlist_idx >= 0;

	if (item == 0 && !in_pl) {
		open_pl_submenu();
		return;
	}
	close_all_popups();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
	if (target < 0 || target >= g_app.track_count)
		return;
	switch (item) {
	case 0:
		do_remove_track_from_active_playlist(target);
		break;
	case 1:
		do_toggle_favorite(target);
		break;
	case 2:
		if (win_queue_play_next(&g_app.queue, g_app.tracks[target].path))
			set_status(L"已插入为下一首播放");
		break;
	case 3:
		if (win_queue_enqueue(&g_app.queue, g_app.tracks[target].path))
			set_status(L"已添加到待播队列末尾");
		break;
	case 4:
		do_change_cover(target);
		break;
	case 5:
		do_reset_cover(target);
		break;
	case 6:
		do_import_lrc_for_track(target);
		break;
	case 7:
		do_fetch_online_lyrics(target);
		break;
	case 8:
		do_edit_track_tags(target);
		break;
	case 9:
		do_trim_track_dialog(target);
		break;
	case 10:
		do_rename_track(target);
		break;
	case 11:
		do_export_track(target);
		break;
	case 12:
		do_reveal_track(target);
		break;
	case 13:
		if (vis > 0) {
			do_move_visible_track(vis, vis - 1);
			set_status(L"已上移曲目");
		}
		break;
	case 14:
		if (vis >= 0 && vis + 1 < g_app.vis_count) {
			do_move_visible_track(vis, vis + 1);
			set_status(L"已下移曲目");
		}
		break;
	case 15:
		do_delete_track(target);
		break;
	default:
		break;
	}
}

static void switch_view(enum app_view target, float dir)
{
	close_all_popups();
	close_song_picker();
	g_app.multi_mode = false;
	clear_multi_sel();
	g_app.search_focused = false;
	g_app.search_query[0] = L'\0';
	g_app.scroll_y = 0.0f;
	g_app.scroll_target_y = 0.0f;
	if (target != VIEW_PLAYLIST_DETAIL)
		g_app.active_playlist_idx = -1;
	g_app.view = target;
	g_app.page_anim = 0.0f;
	g_app.page_dir = dir;
	rebuild_visible_tracks();
	sync_anim_timer();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void enter_now_playing(void)
{
	if (find_track(g_app.playing) < 0) {
		if (g_app.track_count > 0)
			play_track(0);
		else
			return;
	}
	g_app.search_focused = false;
	close_all_popups();
	close_song_picker();
	g_app.now_playing_open = true;
	g_app.pal = g_app.pal_np;
	QueryPerformanceCounter(&g_app.qpc_last);
	g_app.next_frame_qpc = g_app.qpc_last;
	sync_anim_timer();
}

static void leave_now_playing(void)
{
	if (!g_app.now_playing_open)
		return;
	g_app.now_playing_open = false;
	close_all_popups();
	g_app.pal = g_app.pal_base;
	QueryPerformanceCounter(&g_app.qpc_last);
	g_app.next_frame_qpc = g_app.qpc_last;
	sync_anim_timer();
}

static void open_playlist_detail(int pl_idx)
{
	if (pl_idx < 0 || pl_idx >= g_app.playlists.count)
		return;
	g_app.active_playlist_idx = pl_idx;
	switch_view(VIEW_PLAYLIST_DETAIL, 1.0f);
}

static void execute_hit_action(enum ui_hit h, int idx, float x, float y)
{
	int cur = find_track(g_app.playing);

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
	case HIT_PIN:
		g_app.cfg.always_on_top = !g_app.cfg.always_on_top;
		apply_always_on_top(g_app.cfg.always_on_top);
		win_settings_save(&g_app.cfg);
		set_status(g_app.cfg.always_on_top ? L"窗口已置顶"
						   : L"已取消窗口置顶");
		return;
	case HIT_NP_BACK:
		if (g_app.now_playing_open)
			leave_now_playing();
		else if (g_app.view == VIEW_PLAYLIST_DETAIL)
			switch_view(VIEW_PLAYLISTS, -1.0f);
		else if (g_app.view != VIEW_HOME)
			switch_view(VIEW_HOME, -1.0f);
		return;
	case HIT_HOME_CARD:
		if (idx == HOME_CARD_PLAYLISTS)
			switch_view(VIEW_PLAYLISTS, 1.0f);
		else if (idx == HOME_CARD_FAVORITES)
			switch_view(VIEW_FAVORITES, 1.0f);
		else if (idx == HOME_CARD_LIBRARY)
			switch_view(VIEW_LIBRARY, 1.0f);
		return;
	case HIT_HOME_CARD_MORE:
		if (idx >= 0 && idx < HOME_CARD_COUNT)
			open_home_ctx_menu(idx, x - HOME_CTX_MENU_W + 20.0f,
					   y + 8.0f);
		return;
	case HIT_IMPORT:
		if (g_app.importing) {
			clear_batch_queue();
			win_importer_cancel();
			set_status(L"正在取消导入…");
			return;
		}
		open_import_dialog_flow();
		return;
	case HIT_BOTTOM_COVER:
	case HIT_STATUS_OPEN_NP:
		enter_now_playing();
		return;
	case HIT_NP_COVER:
		if (cur >= 0)
			do_change_cover(cur);
		return;
	case HIT_NP_BTN_FAV:
		if (cur >= 0)
			do_toggle_favorite(cur);
		return;
	case HIT_NP_BTN_FLRC:
		on_desktop_lyrics_changed_cb(!g_app.cfg.desktop_lyrics, NULL);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_NP_LRC_MINUS:
		do_shift_current_lyrics(-500);
		return;
	case HIT_NP_LRC_RESET:
		do_shift_current_lyrics(0);
		return;
	case HIT_NP_LRC_PLUS:
		do_shift_current_lyrics(500);
		return;
	case HIT_NP_BTN_SPEED:
		g_app.mode_menu_open = false;
		g_app.speed_menu_open = !g_app.speed_menu_open;
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_NP_BTN_LYRICS:
		if (cur < 0)
			return;
		g_app.speed_menu_open = false;
		if (g_app.lyrics.count > 0) {
			g_app.np_show_lyrics = !g_app.np_show_lyrics;
			InvalidateRect(g_app.hwnd, NULL, FALSE);
		} else {
			do_fetch_online_lyrics(cur);
		}
		return;
	case HIT_NP_BTN_AB_A:
		do_ab_set_a();
		return;
	case HIT_NP_BTN_AB_B:
		do_ab_set_b();
		return;
	case HIT_NP_BTN_AB_TRIM:
		if (cur >= 0)
			do_ab_trim(cur);
		return;
	case HIT_NP_BTN_POSTER:
		if (cur >= 0)
			do_export_lyrics_poster(cur);
		return;
	case HIT_NP_BTN_EDIT_LRC:
		if (cur >= 0)
			do_edit_current_lyrics(cur);
		return;
	case HIT_LIB_SMART_CYCLE:
		g_app.smart_filter = (g_app.smart_filter + 1) % 5;
		g_app.scroll_y = 0.0f;
		g_app.scroll_target_y = 0.0f;
		rebuild_visible_tracks();
		set_status(smart_filter_labels[g_app.smart_filter]);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_LIB_MULTI_TOGGLE:
		g_app.multi_mode = !g_app.multi_mode;
		ensure_multi_sel_cap();
		clear_multi_sel();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_BATCH_BTN:
		if (idx >= 0 && idx < 6)
			execute_batch_action(idx);
		return;
	case HIT_FAV_PLAY_ALL:
		if (g_app.vis_count > 0) {
			bind_queue_to_current_view();
			play_track(g_app.vis_indices[0]);
		} else {
			set_status(L"收藏列表为空");
		}
		return;
	case HIT_PL_ADD_NEW:
		do_create_playlist();
		return;
	case HIT_PL_CARD_COVER:
		do_change_playlist_cover(idx);
		return;
	case HIT_PL_CARD_MORE:
		if (idx >= 0 && idx < g_app.playlists.count)
			open_pl_ctx_menu(idx, x - PL_CTX_MENU_W + 20.0f,
					 y + 8.0f);
		return;
	case HIT_PL_CARD:
		open_playlist_detail(idx);
		return;
	case HIT_PL_HDR_COVER:
		do_change_playlist_cover(g_app.active_playlist_idx);
		return;
	case HIT_PL_HDR_ADD_TRACKS:
		open_song_picker();
		return;
	case HIT_PL_HDR_MORE:
		if (g_app.active_playlist_idx >= 0)
			open_pl_ctx_menu(g_app.active_playlist_idx,
					 x - PL_CTX_MENU_W + 20.0f, y + 8.0f);
		return;
	case HIT_PL_HDR_PLAY_ALL:
		if (g_app.vis_count > 0) {
			bind_queue_to_current_view();
			play_track(g_app.vis_indices[0]);
		} else {
			set_status(L"该歌单暂无可播放曲目");
		}
		return;
	case HIT_NP_LYRIC_LINE:
		if (idx >= 0 && idx < g_app.lyrics.count && g_app.playing[0]) {
			int64_t target_ns = g_app.lyrics.lines[idx].time_ms *
					    1000000LL;

			win_player_seek(target_ns);
			g_app.last_pos = target_ns;
			InvalidateRect(g_app.hwnd, NULL, FALSE);
		}
		return;
	case HIT_SEARCH_BOX:
		g_app.search_focused = true;
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_SEARCH_CLEAR:
		g_app.search_query[0] = L'\0';
		g_app.scroll_y = 0.0f;
		g_app.scroll_target_y = 0.0f;
		rebuild_visible_tracks();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_PREV:
		do_prev_track();
		return;
	case HIT_PLAY:
		do_toggle_play();
		return;
	case HIT_NEXT:
		do_next_track();
		return;
	case HIT_MODE:
		close_all_popups();
		g_app.mode_menu_open = true;
		sync_anim_timer();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_VOL_MUTE:
		g_app.cfg.muted = !g_app.cfg.muted;
		win_player_set_mute(g_app.cfg.muted);
		win_settings_save(&g_app.cfg);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	case HIT_SETTINGS:
		open_settings_window();
		return;
	case HIT_ROW_MORE:
		if (g_app.view == VIEW_LIBRARY && g_app.multi_mode) {
			if (idx >= 0 && idx < g_app.vis_count) {
				int ti = g_app.vis_indices[idx];

				ensure_multi_sel_cap();
				if (ti >= 0 && ti < g_app.multi_cap)
					g_app.multi_sel[ti] =
						!g_app.multi_sel[ti];
			}
			return;
		}
		if (idx >= 0 && idx < g_app.vis_count)
			open_track_menu(g_app.vis_indices[idx], idx,
					x - TRACK_MENU_W + 20.0f, y + 8.0f);
		return;
	case HIT_ROW:
		if (g_app.view == VIEW_LIBRARY && g_app.multi_mode) {
			if (idx >= 0 && idx < g_app.vis_count) {
				int ti = g_app.vis_indices[idx];

				ensure_multi_sel_cap();
				if (ti >= 0 && ti < g_app.multi_cap)
					g_app.multi_sel[ti] =
						!g_app.multi_sel[ti];
			}
			return;
		}
		if (idx >= 0 && idx < g_app.vis_count) {
			bind_queue_to_current_view();
			play_track(g_app.vis_indices[idx]);
		}
		return;
	default:
		break;
	}
}

static void handle_lbutton_down(float x, float y)
{
	int idx = -1;
	enum ui_hit h = hit_test(x, y, &idx);

	if (g_app.picker_open) {
		if (h != HIT_PICKER_SEARCH && h != HIT_PICKER_SEARCH_CLEAR &&
		    g_app.picker_search_focused) {
			g_app.picker_search_focused = false;
			InvalidateRect(g_app.hwnd, NULL, FALSE);
		}
		if (h == HIT_PICKER_CLOSE || h == HIT_PICKER_SCRIM) {
			close_song_picker();
			return;
		}
		if (h == HIT_PICKER_SEARCH) {
			g_app.picker_search_focused = true;
			InvalidateRect(g_app.hwnd, NULL, FALSE);
			return;
		}
		if (h == HIT_PICKER_SEARCH_CLEAR) {
			g_app.picker_query[0] = L'\0';
			g_app.picker_scroll_y = 0.0f;
			g_app.picker_scroll_target_y = 0.0f;
			rebuild_picker_tracks();
			InvalidateRect(g_app.hwnd, NULL, FALSE);
			return;
		}
		if (h == HIT_PICKER_ROW && idx >= 0 &&
		    idx < g_app.picker_count &&
		    g_app.active_playlist_idx >= 0 &&
		    g_app.active_playlist_idx < g_app.playlists.count) {
			int ti = g_app.picker_indices[idx];
			const struct win_playlist *pl =
				&g_app.playlists.items[
					g_app.active_playlist_idx];

			if (win_playlists_contains(pl, g_app.tracks[ti].fname))
				do_remove_track_from_active_playlist(ti);
			else
				do_add_track_to_playlist(
					ti, g_app.active_playlist_idx);
			return;
		}
		return;
	}

	if (h != HIT_SEARCH_BOX && h != HIT_SEARCH_CLEAR &&
	    g_app.search_focused) {
		g_app.search_focused = false;
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	}

	if (g_app.home_ctx_open) {
		int card = g_app.home_ctx_card;

		if (h == HIT_HOME_CTX_ITEM && idx >= 0 &&
		    idx < HOME_CTX_ITEMS) {
			g_app.home_ctx_open = false;
			InvalidateRect(g_app.hwnd, NULL, FALSE);
			if (idx == 0)
				do_change_home_cover((enum win_home_card)card);
			else if (idx == 1)
				do_crop_current_home_cover(
					(enum win_home_card)card);
			else if (idx == 2)
				do_set_home_cover_none(
					(enum win_home_card)card);
			else if (idx == 3)
				do_reset_home_cover((enum win_home_card)card);
			return;
		}
		if (h == HIT_HOME_CTX_BG)
			return;
		g_app.home_ctx_open = false;
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	if (g_app.pl_ctx_open) {
		int pl_i = g_app.pl_ctx_idx;

		if (h == HIT_PL_CTX_ITEM && idx >= 0 && idx < PL_CTX_ITEMS) {
			g_app.pl_ctx_open = false;
			InvalidateRect(g_app.hwnd, NULL, FALSE);
			if (idx == 0)
				do_rename_playlist(pl_i);
			else if (idx == 1)
				do_change_playlist_cover(pl_i);
			else if (idx == 2)
				do_crop_current_playlist_cover(pl_i);
			else if (idx == 3)
				do_set_playlist_cover_none(pl_i);
			else if (idx == 4)
				do_clear_playlist_cover(pl_i);
			else if (idx == 5)
				do_delete_playlist(pl_i);
			return;
		}
		if (h == HIT_PL_CTX_BG)
			return;
		g_app.pl_ctx_open = false;
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	if (g_app.track_menu_open) {
		if (h == HIT_PL_SUBMENU_ITEM && idx >= 0) {
			int target = g_app.track_menu_idx;

			close_all_popups();
			if (idx == g_app.playlists.count) {
				int npl = do_create_playlist();

				if (npl >= 0)
					do_add_track_to_playlist(target, npl);
			} else if (idx < g_app.playlists.count) {
				do_add_track_to_playlist(target, idx);
			}
			InvalidateRect(g_app.hwnd, NULL, FALSE);
			return;
		}
		if (h == HIT_PL_SUBMENU_BG)
			return;
		if (h == HIT_TRACK_MENU_ITEM && idx >= 0 &&
		    idx < TRACK_MENU_ITEMS) {
			if (track_menu_item_enabled(idx))
				execute_track_menu_action(idx);
			return;
		}
		if (h == HIT_TRACK_MENU_BG)
			return;
		close_all_popups();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	if (g_app.speed_menu_open) {
		if (h == HIT_SPEED_MENU_ITEM && idx >= 0 &&
		    idx < SPEED_MENU_COUNT) {
			g_app.speed_menu_open = false;
			apply_playback_speed(speed_opts[idx]);
			return;
		}
		if (h == HIT_SPEED_MENU_BG)
			return;
		g_app.speed_menu_open = false;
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
		g_app.seek_drag_frac = frac_from_rect_x(g_app.rc_seek, x);
		win_player_set_drag_mute(true);
		SetCapture(g_app.hwnd);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	if (h == HIT_NP_RING) {
		g_app.ring_dragging = true;
		g_app.seek_drag_frac = frac_from_ring_point(x, y);
		win_player_set_drag_mute(true);
		SetCapture(g_app.hwnd);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	if (h == HIT_VOL_SLIDER) {
		g_app.vol_dragging = true;
		SetCapture(g_app.hwnd);
		apply_volume_from_x(x, false);
		return;
	}

	g_app.press_kind = h;
	g_app.press_idx = idx;
	g_app.drag_cand_vis = (h == HIT_ROW && !g_app.search_query[0] &&
			       !(g_app.view == VIEW_LIBRARY &&
				 (g_app.multi_mode ||
				  g_app.smart_filter != 0)) &&
			       (g_app.view == VIEW_LIBRARY ||
				g_app.view == VIEW_FAVORITES ||
				g_app.view == VIEW_PLAYLIST_DETAIL) &&
			       idx >= 0 && idx < g_app.vis_count)
			      ? idx : -1;
	g_app.drag_start_y = y;
	g_app.drag_active = false;
	g_app.drag_target_vis = g_app.drag_cand_vis;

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

	if (g_app.seek_dragging || g_app.ring_dragging) {
		g_app.seek_dragging = false;
		g_app.ring_dragging = false;
		ReleaseCapture();
		if (g_app.playing[0] && g_app.last_dur > 0) {
			int64_t target = (int64_t)(
				g_app.seek_drag_frac * (double)g_app.last_dur);

			win_player_seek(target);
			g_app.last_pos = target;
		}
		win_player_set_drag_mute(false);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	if (g_app.vol_dragging) {
		g_app.vol_dragging = false;
		ReleaseCapture();
		apply_volume_from_x(x, true);
		return;
	}

	if (g_app.press_kind == HIT_NONE)
		return;
	was_drag = g_app.drag_active;
	drag_from = g_app.drag_cand_vis;
	drag_to = g_app.drag_target_vis;
	pressed = g_app.press_kind;
	pressed_idx = g_app.press_idx;
	g_app.drag_active = false;
	g_app.drag_cand_vis = -1;
	g_app.press_kind = HIT_NONE;
	g_app.press_idx = -1;
	ReleaseCapture();

	if (was_drag) {
		if (drag_from >= 0 && drag_to >= 0 && drag_from != drag_to) {
			do_move_visible_track(drag_from, drag_to);
			set_status(L"已调整曲目顺序");
		}
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}

	h = hit_test(x, y, &idx);
	if (h == pressed &&
	    ((h != HIT_ROW && h != HIT_ROW_MORE && h != HIT_NP_LYRIC_LINE &&
	      h != HIT_PL_CARD && h != HIT_PL_CARD_COVER &&
	      h != HIT_PL_CARD_MORE && h != HIT_HOME_CARD &&
	      h != HIT_HOME_CARD_MORE) ||
	     idx == pressed_idx))
		execute_hit_action(h, idx, x, y);
	InvalidateRect(g_app.hwnd, NULL, FALSE);
}

static void step_animations(void)
{
	LARGE_INTEGER now_qpc;
	DWORD now_ms = GetTickCount();
	float dt;
	bool playing = win_player_is_playing();
	float energy = (playing && g_app.cfg.audio_reactive)
		       ? win_audio_fx_sample_energy(g_app.last_pos / 1000000LL)
		       : 0.0f;
	float energy_dyn = energy > 0.0f ? powf(energy, 1.55f) : 0.0f;
	float target_amp = playing
			   ? (g_app.cfg.audio_reactive
				? (0.7f + energy_dyn * 5.6f) : 2.8f)
			   : 0.0f;
	float target_menu = g_app.mode_menu_open ? 1.0f : 0.0f;
	float target_np = g_app.now_playing_open ? 1.0f : 0.0f;
	float smooth;
	int i;

	QueryPerformanceCounter(&now_qpc);
	if (g_app.qpc_freq.QuadPart > 0)
		dt = (float)(now_qpc.QuadPart - g_app.qpc_last.QuadPart) /
		     (float)g_app.qpc_freq.QuadPart;
	else
		dt = (float)(1.0 / (g_app.display_hz > 1.0
				    ? g_app.display_hz : 60.0));
	g_app.qpc_last = now_qpc;
	if (dt < 0.0005f || dt > 0.05f)
		dt = (float)(1.0 / (g_app.display_hz > 1.0
				    ? g_app.display_hz : 60.0));

	/* 自底向上铺满的播放页丝滑展开/收回过渡（限制单帧最大步长防瞬跳） */
	{
		float anim_dt = dt > 0.020f ? 0.020f : dt;

		if (g_app.np_anim < target_np) {
			g_app.np_anim += anim_dt * 3.4f;
			if (g_app.np_anim > 1.0f)
				g_app.np_anim = 1.0f;
		} else if (g_app.np_anim > target_np) {
			g_app.np_anim -= anim_dt * 4.0f;
			if (g_app.np_anim < 0.0f)
				g_app.np_anim = 0.0f;
		}

		/* 页面切换 Shared-Axis 过渡（~220ms） */
		if (g_app.page_anim < 1.0f) {
			g_app.page_anim += anim_dt * 4.5f;
			if (g_app.page_anim > 1.0f)
				g_app.page_anim = 1.0f;
		}

		/* 浮层/菜单缩放淡入（~160ms） */
		if (g_app.popup_anim < 1.0f) {
			g_app.popup_anim += anim_dt * 6.2f;
			if (g_app.popup_anim > 1.0f)
				g_app.popup_anim = 1.0f;
		}
	}

	/* 指数惯性平滑滚轮 */
	smooth = 1.0f - expf(-18.0f * dt);
	g_app.scroll_y += (g_app.scroll_target_y - g_app.scroll_y) * smooth;
	if (fabsf(g_app.scroll_target_y - g_app.scroll_y) < 0.35f)
		g_app.scroll_y = g_app.scroll_target_y;

	g_app.pl_scroll_y += (g_app.pl_scroll_target_y - g_app.pl_scroll_y) *
			     smooth;
	if (fabsf(g_app.pl_scroll_target_y - g_app.pl_scroll_y) < 0.35f)
		g_app.pl_scroll_y = g_app.pl_scroll_target_y;

	if (g_app.picker_open) {
		g_app.picker_scroll_y +=
			(g_app.picker_scroll_target_y - g_app.picker_scroll_y) *
			smooth;
		if (fabsf(g_app.picker_scroll_target_y -
			  g_app.picker_scroll_y) < 0.35f)
			g_app.picker_scroll_y = g_app.picker_scroll_target_y;
	}

	if (g_app.np_anim > 0.01f && g_app.lyrics.count > 0) {
		float l_smooth = 1.0f - expf(-12.0f * dt);

		g_app.lyric_scroll_y +=
			(g_app.lyric_target_y - g_app.lyric_scroll_y) *
			l_smooth;
		if (fabsf(g_app.lyric_target_y - g_app.lyric_scroll_y) < 0.35f)
			g_app.lyric_scroll_y = g_app.lyric_target_y;
	}

	if (playing) {
		/* 在两次 180ms MFPlay 校时之间按真实帧间隔平滑推演进度，适配高刷屏 */
		if (g_app.playing[0] && !g_app.seek_dragging &&
		    !g_app.ring_dragging && g_app.last_dur > 0) {
			int64_t adv = (int64_t)((double)dt *
						g_app.cfg.playback_speed *
						1e9);

			if (adv > 0) {
				g_app.last_pos += adv;
				if (g_app.last_pos > g_app.last_dur)
					g_app.last_pos = g_app.last_dur;
			}
		}
		g_app.wave_phase += dt * 4.0f;
		if (g_app.wave_phase > 628.3f)
			g_app.wave_phase -= 628.3f;
		if (g_app.np_anim > 0.05f && g_app.cfg.cover_vinyl_spin) {
			g_app.cover_spin_deg += dt * 14.0f;
			if (g_app.cover_spin_deg >= 360.0f)
				g_app.cover_spin_deg -= 360.0f;
		}
		if (g_app.fade_active && g_app.cfg.crossfade_ms > 0) {
			float f;

			g_app.fade_elapsed_ms += dt * 1000.0f;
			f = g_app.fade_elapsed_ms /
			    (float)g_app.cfg.crossfade_ms;
			if (f >= 1.0f) {
				f = 1.0f;
				g_app.fade_active = false;
			}
			win_player_set_fade_factor(f);
		}
		if (g_app.stat_track_fname[0]) {
			g_app.stat_accum_sec += (double)dt;
			if (!g_app.stat_play_counted &&
			    g_app.stat_accum_sec >= 15.0) {
				g_app.stat_play_counted = true;
				win_meta_record_play(g_app.stat_track_fname,
						     true, 15);
				g_app.stat_accum_sec -= 15.0;
			}
		}
		if (g_app.playing[0] && !g_app.seek_dragging &&
		    !g_app.ring_dragging && g_app.ab_a_ms >= 0 &&
		    g_app.ab_b_ms > g_app.ab_a_ms + 300 &&
		    g_app.last_pos / 1000000LL >= g_app.ab_b_ms) {
			int64_t back_ns = g_app.ab_a_ms * 1000000LL;

			win_player_seek(back_ns);
			g_app.last_pos = back_ns;
		}
		sync_float_lyrics_now();
	}
	g_app.wave_amp += (target_amp - g_app.wave_amp) *
			  (1.0f - expf(-12.0f * dt));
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
		    (float)(now_ms - g_app.ripples[i].start_ms) >= RIPPLE_MS)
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
		if (((g_app.now_playing_open || g_app.view != VIEW_HOME) &&
		     win_pt_in_rect(cx, cy, g_app.rc_np_back)) ||
		    win_pt_in_circle(cx, cy, g_app.rc_pin) ||
		    win_pt_in_rect(cx, cy, g_app.rc_import) ||
		    win_pt_in_circle(cx, cy, g_app.rc_min) ||
		    win_pt_in_circle(cx, cy, g_app.rc_max) ||
		    win_pt_in_circle(cx, cy, g_app.rc_close))
			return HTCLIENT;
		return HTCAPTION;
	}
	return HTCLIENT;
}

static void show_tray_context_menu(void)
{
	HMENU menu = CreatePopupMenu();
	POINT pt;

	if (!menu)
		return;
	AppendMenuW(menu, MF_STRING, IDM_TRAY_SHOW, L"显示 LumiGTK");
	AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
	AppendMenuW(menu, MF_STRING, IDM_TRAY_TOGGLE,
		    win_player_is_playing() ? L"暂停播放" : L"恢复播放");
	AppendMenuW(menu, MF_STRING, IDM_TRAY_PREV, L"上一曲");
	AppendMenuW(menu, MF_STRING, IDM_TRAY_NEXT, L"下一曲");
	AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
	AppendMenuW(menu, MF_STRING, IDM_TRAY_FLRC,
		    g_app.cfg.desktop_lyrics ? L"隐藏桌面歌词"
					     : L"显示桌面歌词");
	AppendMenuW(menu, MF_STRING, IDM_TRAY_FLRC_LOCK,
		    g_app.cfg.desktop_lyrics_locked ? L"解锁桌面歌词拖动"
						    : L"锁定桌面歌词（穿透）");
	AppendMenuW(menu, MF_STRING, IDM_TRAY_MINI,
		    g_app.mini_mode ? L"还原标准窗口" : L"切换迷你模式");
	AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
	AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, L"退出 LumiGTK");
	GetCursorPos(&pt);
	SetForegroundWindow(g_app.hwnd);
	TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
		       pt.x, pt.y, 0, g_app.hwnd, NULL);
	DestroyMenu(menu);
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
		refresh_settings_snapshot();
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	scan_library();
	idx = find_track(res->audio_path);
	if (g_app.cfg.autoplay_import && idx >= 0 &&
	    g_app.batch_cursor >= g_app.batch_count)
		play_track(idx);
	free(res);
	refresh_settings_snapshot();
	InvalidateRect(g_app.hwnd, NULL, FALSE);
	if (g_app.batch_cursor < g_app.batch_count)
		start_next_batch_url();
	else
		clear_batch_queue();
}

static void handle_keydown(WPARAM wp)
{
	if (wp == VK_ESCAPE) {
		if (g_app.mini_mode) {
			do_toggle_mini_mode();
			return;
		}
		if (g_app.drag_active) {
			g_app.drag_active = false;
			g_app.drag_cand_vis = -1;
			g_app.press_kind = HIT_NONE;
			g_app.press_idx = -1;
			ReleaseCapture();
		} else if (g_app.picker_open) {
			close_song_picker();
		} else if (g_app.mode_menu_open || g_app.speed_menu_open ||
			   g_app.track_menu_open || g_app.pl_ctx_open ||
			   g_app.home_ctx_open) {
			close_all_popups();
			sync_anim_timer();
		} else if (g_app.search_focused || g_app.search_query[0]) {
			g_app.search_focused = false;
			g_app.search_query[0] = L'\0';
			rebuild_visible_tracks();
		} else if (g_app.now_playing_open) {
			leave_now_playing();
		} else if (g_app.view == VIEW_PLAYLIST_DETAIL) {
			switch_view(VIEW_PLAYLISTS, -1.0f);
		} else if (g_app.view != VIEW_HOME) {
			switch_view(VIEW_HOME, -1.0f);
		}
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	if (wp == 'F' && (GetKeyState(VK_CONTROL) & 0x8000)) {
		leave_now_playing();
		if (g_app.picker_open) {
			g_app.picker_search_focused = true;
		} else {
			if (g_app.view != VIEW_LIBRARY &&
			    g_app.view != VIEW_FAVORITES)
				switch_view(VIEW_LIBRARY, 1.0f);
			g_app.search_focused = true;
		}
		InvalidateRect(g_app.hwnd, NULL, FALSE);
		return;
	}
	if (wp == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) {
		if (!g_app.search_focused && !g_app.picker_search_focused &&
		    !g_app.importing)
			open_import_dialog_flow();
		return;
	}
	if (g_app.search_focused || g_app.picker_search_focused)
		return;

	if (wp == VK_SPACE) {
		do_toggle_play();
	} else if (wp == VK_LEFT && g_app.playing[0] && g_app.last_dur > 0) {
		int64_t np = g_app.last_pos - 5000000000LL;

		if (np < 0)
			np = 0;
		win_player_seek(np);
		g_app.last_pos = np;
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	} else if (wp == VK_RIGHT && g_app.playing[0] && g_app.last_dur > 0) {
		int64_t np = g_app.last_pos + 5000000000LL;

		if (np > g_app.last_dur)
			np = g_app.last_dur;
		win_player_seek(np);
		g_app.last_pos = np;
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	} else if (wp == VK_UP || wp == VK_DOWN) {
		double nv = g_app.cfg.volume + (wp == VK_UP ? 0.05 : -0.05);

		if (nv < 0.0)
			nv = 0.0;
		if (nv > 1.0)
			nv = 1.0;
		g_app.cfg.volume = nv;
		g_app.cfg.muted = false;
		win_player_set_mute(false);
		win_player_set_volume((float)nv);
		win_settings_save(&g_app.cfg);
		InvalidateRect(g_app.hwnd, NULL, FALSE);
	}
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
		mmi->ptMinTrackSize.x = (LONG)(620 * sc);
		mmi->ptMinTrackSize.y = (LONG)(480 * sc);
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
		refresh_display_hz(hwnd);
		return 0;
	}
	case WM_DISPLAYCHANGE:
		refresh_display_hz(hwnd);
		return 0;
	case WM_WINDOWPOSCHANGED: {
		HMONITOR mon = MonitorFromWindow(hwnd,
						 MONITOR_DEFAULTTONEAREST);

		if (mon && mon != g_app.cur_monitor)
			refresh_display_hz(hwnd);
		break;
	}
	case WM_ACTIVATE:
		if (LOWORD(wp) == WA_INACTIVE &&
		    (g_app.mode_menu_open || g_app.track_menu_open ||
		     g_app.pl_ctx_open || g_app.home_ctx_open)) {
			close_all_popups();
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_SIZE:
		if (wp == SIZE_MINIMIZED) {
			sync_anim_timer();
			clear_thumb_cache();
			SetProcessWorkingSetSize(GetCurrentProcess(),
						 (SIZE_T)-1, (SIZE_T)-1);
			return 0;
		}
		if (g_app.rt && LOWORD(lp) > 0 && HIWORD(lp) > 0) {
			D2D1_SIZE_U sz = { LOWORD(lp), HIWORD(lp) };

			ID2D1HwndRenderTarget_Resize(g_app.rt, &sz);
		}
		if (g_app.playing[0]) {
			int64_t pos = win_player_position();

			if (pos >= 0 && !g_app.seek_dragging &&
			    !g_app.ring_dragging)
				g_app.last_pos = pos;
		}
		sync_anim_timer();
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
			g_app.seek_drag_frac = frac_from_rect_x(g_app.rc_seek,
								x);
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (g_app.ring_dragging) {
			g_app.seek_drag_frac = frac_from_ring_point(x, y);
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (g_app.vol_dragging) {
			apply_volume_from_x(x, false);
			return 0;
		}
		if (g_app.press_kind == HIT_ROW && g_app.drag_cand_vis >= 0 &&
		    !g_app.search_query[0] && g_app.vis_count > 1) {
			if (!g_app.drag_active &&
			    fabsf(y - g_app.drag_start_y) >= DRAG_THRESHOLD_DIP)
				g_app.drag_active = true;
			if (g_app.drag_active) {
				float ry = (y - g_app.rc_list_inner.top) +
					   g_app.scroll_y;
				int ti = (int)(ry / (ROW_H + ROW_GAP));

				if (ti < 0)
					ti = 0;
				if (ti >= g_app.vis_count)
					ti = g_app.vis_count - 1;
				g_app.drag_target_vis = ti;
				if (y < g_app.rc_list_inner.top + 24.0f &&
				    g_app.scroll_y > 0.0f) {
					g_app.scroll_y -= 10.0f;
					if (g_app.scroll_y < 0.0f)
						g_app.scroll_y = 0.0f;
					g_app.scroll_target_y = g_app.scroll_y;
				} else if (y > g_app.rc_list_inner.bottom -
					       24.0f &&
					   g_app.scroll_y < g_app.max_scroll) {
					g_app.scroll_y += 10.0f;
					if (g_app.scroll_y > g_app.max_scroll)
						g_app.scroll_y =
							g_app.max_scroll;
					g_app.scroll_target_y = g_app.scroll_y;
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
		if (g_app.seek_dragging || g_app.ring_dragging) {
			g_app.seek_dragging = false;
			g_app.ring_dragging = false;
			win_player_set_drag_mute(false);
		}
		if (g_app.vol_dragging) {
			g_app.vol_dragging = false;
			win_settings_save(&g_app.cfg);
		}
		if (g_app.drag_active || g_app.press_kind != HIT_NONE) {
			g_app.drag_active = false;
			g_app.drag_cand_vis = -1;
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

		if (g_app.mode_menu_open || g_app.speed_menu_open ||
		    g_app.track_menu_open || g_app.pl_ctx_open ||
		    g_app.home_ctx_open) {
			close_all_popups();
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		sc = dpi_scale(hwnd);
		x = (float)GET_X_LPARAM(lp) / sc;
		y = (float)GET_Y_LPARAM(lp) / sc;
		h = hit_test(x, y, &idx);
		if ((h == HIT_ROW || h == HIT_ROW_MORE) &&
		    idx >= 0 && idx < g_app.vis_count)
			open_track_menu(g_app.vis_indices[idx], idx, x, y);
		else if ((h == HIT_PL_CARD || h == HIT_PL_CARD_MORE) &&
			 idx >= 0 && idx < g_app.playlists.count)
			open_pl_ctx_menu(idx, x, y);
		else if ((h == HIT_HOME_CARD || h == HIT_HOME_CARD_MORE) &&
			 idx >= 0 && idx < HOME_CARD_COUNT)
			open_home_ctx_menu(idx, x, y);
		else if (h == HIT_IMPORT)
			open_import_dialog_flow();
		return 0;
	}
	case WM_MOUSEWHEEL: {
		short delta = GET_WHEEL_DELTA_WPARAM(wp);
		POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		float cx, cy;

		if (g_app.mode_menu_open || g_app.speed_menu_open ||
		    g_app.track_menu_open || g_app.pl_ctx_open ||
		    g_app.home_ctx_open)
			return 0;
		ScreenToClient(hwnd, &pt);
		sc = dpi_scale(hwnd);
		cx = (float)pt.x / sc;
		cy = (float)pt.y / sc;
		if (g_app.picker_open) {
			g_app.picker_scroll_target_y -=
				((float)delta / 120.0f) * (PICKER_ROW_H * 2.2f);
			if (g_app.picker_scroll_target_y < 0.0f)
				g_app.picker_scroll_target_y = 0.0f;
			if (g_app.picker_scroll_target_y >
			    g_app.picker_max_scroll)
				g_app.picker_scroll_target_y =
					g_app.picker_max_scroll;
			sync_anim_timer();
			return 0;
		}
		if (win_pt_in_rect(cx, cy, g_app.rc_vol_slider) ||
		    win_pt_in_circle(cx, cy, g_app.rc_vol_mute)) {
			double nv = g_app.cfg.volume +
				    (delta > 0 ? 0.05 : -0.05);

			if (nv < 0.0)
				nv = 0.0;
			if (nv > 1.0)
				nv = 1.0;
			g_app.cfg.volume = nv;
			g_app.cfg.muted = false;
			win_player_set_mute(false);
			win_player_set_volume((float)nv);
			win_settings_save(&g_app.cfg);
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (!g_app.now_playing_open) {
			if (g_app.view == VIEW_PLAYLISTS) {
				g_app.pl_scroll_target_y -=
					((float)delta / 120.0f) *
					(PL_ROW_H * 1.6f);
				if (g_app.pl_scroll_target_y < 0.0f)
					g_app.pl_scroll_target_y = 0.0f;
				if (g_app.pl_scroll_target_y >
				    g_app.pl_max_scroll)
					g_app.pl_scroll_target_y =
						g_app.pl_max_scroll;
				sync_anim_timer();
			} else if (g_app.view != VIEW_HOME) {
				g_app.scroll_target_y -=
					((float)delta / 120.0f) *
					(ROW_H * 2.2f);
				if (g_app.scroll_target_y < 0.0f)
					g_app.scroll_target_y = 0.0f;
				if (g_app.scroll_target_y > g_app.max_scroll)
					g_app.scroll_target_y =
						g_app.max_scroll;
				sync_anim_timer();
			}
		} else if (g_app.np_split_mode && g_app.lyrics.count > 0 &&
			   win_pt_in_rect(cx, cy, g_app.rc_np_lyrics)) {
			float step_h = current_lyric_step_h();
			float view_h = g_app.rc_np_lyrics.bottom -
				       g_app.rc_np_lyrics.top;
			float max_ls = (float)g_app.lyrics.count * step_h -
				       view_h * 0.5f;

			if (max_ls < 0.0f)
				max_ls = 0.0f;
			g_app.lyric_target_y -=
				((float)delta / 120.0f) * (step_h * 2.0f);
			if (g_app.lyric_target_y < 0.0f)
				g_app.lyric_target_y = 0.0f;
			if (g_app.lyric_target_y > max_ls)
				g_app.lyric_target_y = max_ls;
			g_app.lyric_manual_until_ms = GetTickCount() + 4000;
			sync_anim_timer();
		}
		return 0;
	}
	case WM_CHAR:
		if (g_app.picker_open && g_app.picker_search_focused) {
			wchar_t ch = (wchar_t)wp;
			size_t len = wcslen(g_app.picker_query);

			if (ch == L'\b') {
				if (len > 0)
					g_app.picker_query[len - 1] = L'\0';
			} else if (ch >= 0x20 && len + 1 < 128) {
				g_app.picker_query[len] = ch;
				g_app.picker_query[len + 1] = L'\0';
			} else {
				return 0;
			}
			g_app.picker_scroll_y = 0.0f;
			g_app.picker_scroll_target_y = 0.0f;
			rebuild_picker_tracks();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (g_app.search_focused && !g_app.now_playing_open) {
			wchar_t ch = (wchar_t)wp;
			size_t len = wcslen(g_app.search_query);

			if (ch == L'\b') {
				if (len > 0)
					g_app.search_query[len - 1] = L'\0';
			} else if (ch >= 0x20 && len + 1 < 128) {
				g_app.search_query[len] = ch;
				g_app.search_query[len + 1] = L'\0';
			} else {
				return 0;
			}
			g_app.scroll_y = 0.0f;
			g_app.scroll_target_y = 0.0f;
			rebuild_visible_tracks();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		return 0;
	case WM_KEYDOWN:
		handle_keydown(wp);
		return 0;
	case WM_HOTKEY:
		if (wp == HK_TOGGLE)
			do_toggle_play();
		else if (wp == HK_PREV)
			do_prev_track();
		else if (wp == HK_NEXT)
			do_next_track();
		else if (wp == HK_FLRC)
			on_desktop_lyrics_changed_cb(!g_app.cfg.desktop_lyrics,
						     NULL);
		return 0;
	case WM_DROPFILES:
		handle_drop_files((HDROP)wp);
		return 0;
	case WM_APPCOMMAND: {
		int cmd = GET_APPCOMMAND_LPARAM(lp);

		if (cmd == APPCOMMAND_MEDIA_PLAY_PAUSE) {
			do_toggle_play();
			return TRUE;
		}
		if (cmd == APPCOMMAND_MEDIA_PLAY) {
			if (g_app.playing[0]) {
				win_player_play();
				win_smtc_update_state(true, false);
				sync_anim_timer();
			} else if (g_app.track_count > 0) {
				play_track(0);
			}
			return TRUE;
		}
		if (cmd == APPCOMMAND_MEDIA_PAUSE) {
			win_player_pause();
			win_smtc_update_state(false, false);
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			return TRUE;
		}
		if (cmd == APPCOMMAND_MEDIA_NEXTTRACK) {
			do_next_track();
			return TRUE;
		}
		if (cmd == APPCOMMAND_MEDIA_PREVIOUSTRACK) {
			do_prev_track();
			return TRUE;
		}
		break;
	}
	case WM_APP_SMTC_CMD:
		switch ((enum win_smtc_cmd)wp) {
		case WIN_SMTC_PLAY:
			if (g_app.playing[0]) {
				win_player_play();
				win_smtc_update_state(true, false);
				set_status(L"正在播放");
				sync_anim_timer();
				InvalidateRect(hwnd, NULL, FALSE);
			} else if (g_app.track_count > 0) {
				play_track(0);
			}
			break;
		case WIN_SMTC_PAUSE:
			win_player_pause();
			win_smtc_update_state(false, false);
			set_status(L"已暂停");
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			break;
		case WIN_SMTC_TOGGLE:
			do_toggle_play();
			break;
		case WIN_SMTC_NEXT:
			do_next_track();
			break;
		case WIN_SMTC_PREV:
			do_prev_track();
			break;
		case WIN_SMTC_STOP:
			win_player_stop();
			clear_playback_state();
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			break;
		default:
			break;
		}
		return 0;
	case WM_APP_TRAY_ICON:
		if (LOWORD(lp) == WM_LBUTTONDBLCLK ||
		    LOWORD(lp) == WM_LBUTTONUP) {
			ShowWindow(hwnd, SW_SHOW);
			if (IsIconic(hwnd))
				ShowWindow(hwnd, SW_RESTORE);
			SetForegroundWindow(hwnd);
			if (g_app.playing[0]) {
				int64_t pos = win_player_position();

				if (pos >= 0)
					g_app.last_pos = pos;
			}
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
		} else if (LOWORD(lp) == WM_RBUTTONUP) {
			show_tray_context_menu();
		}
		return 0;
	case WM_COMMAND:
		switch (LOWORD(wp)) {
		case IDM_TRAY_SHOW:
			ShowWindow(hwnd, SW_SHOW);
			if (IsIconic(hwnd))
				ShowWindow(hwnd, SW_RESTORE);
			SetForegroundWindow(hwnd);
			if (g_app.playing[0]) {
				int64_t pos = win_player_position();

				if (pos >= 0)
					g_app.last_pos = pos;
			}
			sync_anim_timer();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		case IDM_TRAY_TOGGLE:
			do_toggle_play();
			return 0;
		case IDM_TRAY_PREV:
			do_prev_track();
			return 0;
		case IDM_TRAY_NEXT:
			do_next_track();
			return 0;
		case IDM_TRAY_FLRC:
			on_desktop_lyrics_changed_cb(!g_app.cfg.desktop_lyrics,
						     NULL);
			return 0;
		case IDM_TRAY_FLRC_LOCK:
			on_desktop_lyrics_lock_changed_cb(
				!g_app.cfg.desktop_lyrics_locked, NULL);
			return 0;
		case IDM_TRAY_MINI:
			do_toggle_mini_mode();
			return 0;
		case IDM_TRAY_EXIT:
			g_app.force_quit = true;
			DestroyWindow(hwnd);
			return 0;
		default:
			break;
		}
		break;
	case WM_CLOSE:
		if (g_app.cfg.minimize_to_tray && !g_app.force_quit) {
			sync_tray_icon(true);
			ShowWindow(hwnd, SW_HIDE);
			sync_anim_timer();
			clear_thumb_cache();
			SetProcessWorkingSetSize(GetCurrentProcess(),
						 (SIZE_T)-1, (SIZE_T)-1);
			return 0;
		}
		persist_last_playback();
		DestroyWindow(hwnd);
		return 0;
	case WM_TIMER:
		if (wp == TIMER_SLEEP_ID) {
			if (g_app.sleep_remaining_sec > 0)
				--g_app.sleep_remaining_sec;
			if (g_app.sleep_remaining_sec <= 0) {
				KillTimer(hwnd, TIMER_SLEEP_ID);
				g_app.sleep_remaining_sec = 0;
				g_app.sleep_selected_min = 0;
				win_player_pause();
				win_smtc_update_state(false, false);
				sync_anim_timer();
				set_status(L"定时停止已触发，已暂停播放");
			}
			refresh_settings_snapshot();
			InvalidateRect(hwnd, NULL, FALSE);
			return 0;
		}
		if (wp == TIMER_TICK_ID) {
			bool visible = !IsIconic(hwnd) &&
				       IsWindowVisible(hwnd);

			if (!g_app.playing[0] || !win_player_is_playing()) {
				sync_anim_timer();
				return 0;
			}
			{
				int64_t pos = win_player_position();
				int64_t dur = win_player_duration();

				if (dur > 0)
					g_app.last_dur = dur;
				if (pos >= 0 && !g_app.seek_dragging &&
				    !g_app.ring_dragging) {
					g_app.last_pos = pos;
					if (g_app.ab_a_ms >= 0 &&
					    g_app.ab_b_ms > g_app.ab_a_ms + 300 &&
					    pos / 1000000LL >= g_app.ab_b_ms) {
						int64_t back_ns =
							g_app.ab_a_ms *
							1000000LL;

						win_player_seek(back_ns);
						g_app.last_pos = back_ns;
					}
				}
			}
			/* 主窗口最小化/托盘隐藏时也持续推进淡入、听歌统计与桌面歌词 */
			if (!g_app.anim_timer_on) {
				double dt = (double)TIMER_TICK_MS / 1000.0;

				if (g_app.fade_active &&
				    g_app.cfg.crossfade_ms > 0) {
					float f;

					g_app.fade_elapsed_ms +=
						(float)TIMER_TICK_MS;
					f = g_app.fade_elapsed_ms /
					    (float)g_app.cfg.crossfade_ms;
					if (f >= 1.0f) {
						f = 1.0f;
						g_app.fade_active = false;
					}
					win_player_set_fade_factor(f);
				}
				if (g_app.stat_track_fname[0]) {
					g_app.stat_accum_sec += dt;
					if (!g_app.stat_play_counted &&
					    g_app.stat_accum_sec >= 15.0) {
						g_app.stat_play_counted = true;
						win_meta_record_play(
							g_app.stat_track_fname,
							true, 15);
						g_app.stat_accum_sec -= 15.0;
					}
				}
			}
			sync_float_lyrics_now();
			/* 动画帧循环活跃或窗口不可见时避免冗余双绘 */
			if (!g_app.anim_timer_on && visible)
				InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	case WM_APP_PLAYER_EOS:
		handle_eos((uintptr_t)wp);
		return 0;
	case WM_APP_PLAYER_READY:
		win_player_on_ready((uintptr_t)wp);
		sync_anim_timer();
		return 0;
	case WM_APP_PLAYER_ERROR:
		handle_player_error((uintptr_t)wp, (HRESULT)lp);
		return 0;
	case WM_APP_IMPORT_PROGRESS: {
		struct win_import_prog *ev = (struct win_import_prog *)lp;

		if (ev) {
			g_app.import_frac = ev->fraction;
			win_swprintf(g_app.import_text, 128, L"%ls", ev->text);
			set_status(ev->text);
			free(ev);
		}
		return 0;
	}
	case WM_APP_IMPORT_DONE:
		if (lp)
			handle_import_done((struct win_import_res *)lp);
		return 0;
	case WM_APP_LOCAL_IMPORT_DONE: {
		struct local_imp_res *res = (struct local_imp_res *)lp;

		if (res) {
			if (res->ok) {
				int idx;

				scan_library();
				idx = find_track(res->dst);
				if (g_app.cfg.autoplay_import && idx >= 0)
					play_track(idx);
				set_status(L"已导入本地音频");
				maybe_start_optimization();
			} else {
				set_status(L"导入本地音频失败");
			}
			free(res);
		}
		return 0;
	}
	case WM_APP_AUDIO_FX_READY: {
		struct win_audio_fx_ready *ev =
			(struct win_audio_fx_ready *)lp;

		if (ev) {
			int cur = find_track(g_app.playing);

			if (cur >= 0 &&
			    _wcsicmp(g_app.tracks[cur].fname,
				     ev->track_fname) == 0) {
				if (ev->has_gain && g_app.cfg.replay_gain)
					win_player_set_gain_linear(
						win_audio_fx_db_to_linear(
							ev->gain_db));
				if (ev->has_envelope &&
				    win_audio_fx_load_envelope(
					    ev->track_fname)) {
					g_app.wf_ready =
						win_audio_fx_sample_waveform(
							g_app.wf_bars, 64);
					InvalidateRect(hwnd, NULL, FALSE);
				}
			}
			free(ev);
		}
		return 0;
	}
	case WM_APP_TRIM_DONE: {
		struct win_trim_res *ev = (struct win_trim_res *)lp;

		if (ev) {
			if (ev->ok)
				scan_library();
			set_status(ev->message);
			free(ev);
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_APP_UPDATE_CHECK_DONE: {
		struct win_update_check_res *ev =
			(struct win_update_check_res *)lp;

		if (ev) {
			wchar_t inst_path[WIN_PATH_CAP] = { 0 };

			set_status(ev->summary);
			win_open_update_dialog(hwnd, &g_app.gfx, &g_app.cfg,
					       ev, inst_path, WIN_PATH_CAP);
			free(ev);
			if (inst_path[0]) {
				win_swprintf(g_app.pending_installer,
					     WIN_PATH_CAP, L"%ls", inst_path);
				win_settings_close();
				g_app.force_quit = true;
				DestroyWindow(hwnd);
			}
		}
		return 0;
	}
	case WM_APP_LAN_SYNC_DONE: {
		struct win_sync_done_res *ev = (struct win_sync_done_res *)lp;

		if (ev) {
			if (ev->ok) {
				win_meta_reload_cache();
				win_covers_reload_cache();
				win_playlists_load(&g_app.playlists);
				win_favorites_load(&g_app.favorites);
				clear_thumb_cache();
				scan_library();
			}
			set_status(ev->message);
			MessageBoxW(hwnd, ev->message, L"局域网同步",
				    MB_OK | (ev->ok ? MB_ICONINFORMATION
						    : MB_ICONWARNING));
			free(ev);
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_APP_BACKUP_DONE: {
		struct win_bak_done_res *ev = (struct win_bak_done_res *)lp;

		if (ev) {
			if (ev->ok && ev->is_export) {
				wchar_t msg[160];

				win_swprintf(msg, 160,
					     L"迁移包导出成功（共打包 %d 个文件）",
					     ev->count);
				set_status(msg);
			} else if (ev->ok && !ev->is_export) {
				wchar_t msg[160];

				win_settings_load(&g_app.cfg);
				win_meta_reload_cache();
				win_covers_reload_cache();
				win_audio_fx_reload_cache();
				win_player_set_eq(g_app.cfg.eq_enabled,
						  g_app.cfg.eq_bands);
				win_playlists_load(&g_app.playlists);
				win_favorites_load(&g_app.favorites);
				clear_thumb_cache();
				scan_library();
				recompute_active_palette();
				request_wallpaper_async();
				win_swprintf(msg, 160,
					     L"迁移包恢复成功（共恢复 %d 个文件）",
					     ev->count);
				set_status(msg);
			} else {
				set_status(ev->err[0] ? ev->err
						      : (ev->is_export
								 ? L"导出迁移包失败"
								 : L"恢复迁移包失败"));
			}
			free(ev);
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}
	case WM_APP_FLOAT_LRC_CMD:
		if ((enum win_float_lrc_cmd)wp == WIN_FLRC_TOGGLE_LOCK) {
			on_desktop_lyrics_lock_changed_cb(
				!g_app.cfg.desktop_lyrics_locked, NULL);
		} else if ((enum win_float_lrc_cmd)wp == WIN_FLRC_HIDE) {
			on_desktop_lyrics_changed_cb(false, NULL);
		}
		return 0;
	case WM_APP_THUMB_READY:
		handle_thumb_ready((uintptr_t)wp,
				   (struct thumb_load_res *)lp);
		return 0;
	case WM_APP_WALLPAPER_READY: {
		struct win_image_buf *img = (struct win_image_buf *)lp;

		if (img) {
			if ((uintptr_t)wp == g_app.wp_req_id) {
				double sum = 0.0;
				uint32_t cnt = 0;

				g_app.wp_w = img->width;
				g_app.wp_h = img->height;
				if (img->pixels && img->width > 0 &&
				    img->height > 0) {
					uint32_t step = (img->width * img->height) /
							4096;
					uint32_t i;
					uint32_t total = img->width * img->height;

					if (step < 1)
						step = 1;
					for (i = 0; i < total; i += step) {
						const uint8_t *px =
							img->pixels + i * 4;
						double lum = (0.0722 * px[0] +
							      0.7152 * px[1] +
							      0.2126 * px[2]) /
							     255.0;

						sum += lum;
						++cnt;
					}
				}
				g_app.wp_luma = cnt > 0
						? (float)(sum / (double)cnt)
						: 0.45f;
				upload_image_to_bmp(img, &g_app.wp_bmp);
				InvalidateRect(hwnd, NULL, FALSE);
			}
			/* 上传 GPU 后立刻释放 CPU 原始像素缓冲；不在前台强制换出工作集避免硬缺页卡顿 */
			win_image_free(img);
			free(img);
		}
		return 0;
	}
	case WM_APP_COVER_READY: {
		struct win_cover_load_res *res =
			(struct win_cover_load_res *)lp;

		if (res) {
			if ((uintptr_t)wp == g_app.cover_req_id) {
				int cur = find_track(g_app.playing);

				g_app.cover_w = res->cover_img.width;
				g_app.cover_h = res->cover_img.height;
				g_app.blur_w = res->blur_img.width;
				g_app.blur_h = res->blur_img.height;
				g_app.cover_has_palette = res->has_palette;
				if (res->has_palette)
					memcpy(g_app.cover_palette_rgb,
					       res->palette_rgb,
					       sizeof(g_app.cover_palette_rgb));
				win_swprintf(g_app.cover_path, WIN_PATH_CAP,
					   L"%ls", res->cover_path);
				upload_image_to_bmp(&res->cover_img,
						    &g_app.cover_bmp);
				upload_image_to_bmp(&res->blur_img,
						    &g_app.blur_bmp);
				recompute_active_palette();
				if (cur >= 0)
					win_smtc_update_metadata(
						g_app.tracks[cur].title,
						g_app.cover_path);
				if (g_app.cover_gc_pending) {
					win_covers_gc_orphans();
					win_playlists_gc_orphans();
					if (win_covers_orphan_bytes() == 0 &&
					    win_playlists_orphan_bytes() == 0)
						g_app.cover_gc_pending = false;
					refresh_settings_snapshot();
				}
				InvalidateRect(hwnd, NULL, FALSE);
			}
			win_image_free(&res->cover_img);
			win_image_free(&res->blur_img);
			free(res);
		}
		return 0;
	}
	case WM_APP_LYRICS_FETCH_DONE: {
		struct win_lyrics_fetch_res *res =
			(struct win_lyrics_fetch_res *)lp;

		g_app.fetching_lyrics = false;
		if (res) {
			int cur = find_track(g_app.playing);

			if (res->ok && cur >= 0 &&
			    _wcsicmp(g_app.tracks[cur].fname,
				     res->track_fname) == 0) {
				if (win_lyrics_load(g_app.tracks[cur].path,
						    g_app.tracks[cur].fname,
						    &g_app.lyrics))
					g_app.np_show_lyrics = true;
			}
			set_status(res->message);
			free(res);
		}
		if (g_app.batch_lrc_cursor < g_app.batch_lrc_count)
			start_next_batch_lyrics();
		else
			clear_batch_lrc_queue();
		InvalidateRect(hwnd, NULL, FALSE);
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
				wchar_t adir[WIN_PATH_CAP];
				wchar_t old_p[WIN_PATH_CAP];
				wchar_t new_p[WIN_PATH_CAP];
				int ti;

				win_audio_opt_rename_record(ev->old_fname,
							    ev->new_fname);
				win_audio_fx_on_rename(ev->old_fname,
						       ev->new_fname);
				win_meta_on_rename(ev->old_fname,
						   ev->new_fname);
				win_covers_on_rename(ev->old_fname,
						     ev->new_fname);
				win_lyrics_on_rename(ev->old_fname,
						     ev->new_fname);
				win_playlists_on_track_rename(&g_app.playlists,
							      ev->old_fname,
							      ev->new_fname);
				win_favorites_on_track_rename(&g_app.favorites,
							      ev->old_fname,
							      ev->new_fname);
				if (win_audio_dir(adir, WIN_PATH_CAP)) {
					win_swprintf(old_p, WIN_PATH_CAP,
						     L"%ls\\%ls", adir,
						     ev->old_fname);
					win_swprintf(new_p, WIN_PATH_CAP,
						     L"%ls\\%ls", adir,
						     ev->new_fname);
					win_queue_on_rename(&g_app.queue,
							    old_p, new_p);
				}
				clear_thumb_cache();
				for (ti = 0; ti < g_app.track_count; ++ti) {
					if (_wcsicmp(g_app.tracks[ti].fname,
						     ev->old_fname) == 0) {
						win_swprintf(
							g_app.tracks[ti].fname,
							WIN_PATH_CAP, L"%ls",
							ev->new_fname);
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
				win_swprintf(
					omsg, 160,
					L"曲库体积优化完成：优化 %d 首，释放 %.1f MB",
					ev->optimized,
					(double)ev->bytes_saved /
						(1024.0 * 1024.0));
				set_status(omsg);
			}
			free(ev);
		}
		return 0;
	}
	case WM_DESTROY:
		flush_listen_stats();
		clear_batch_queue();
		win_float_lrc_shutdown();
		win_sync_server_stop();
		win_audio_fx_shutdown();
		persist_last_playback();
		if (g_app.importing)
			win_importer_cancel();
		win_audio_opt_request_stop();
		KillTimer(hwnd, TIMER_TICK_ID);
		KillTimer(hwnd, TIMER_SLEEP_ID);
		g_app.tick_timer_on = false;
		g_app.anim_timer_on = false;
		sync_global_hotkeys(false);
		sync_tray_icon(false);
		win_smtc_shutdown();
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
	jeli.BasicLimitInformation.LimitFlags =
		JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
		JOB_OBJECT_LIMIT_BREAKAWAY_OK;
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
	ShowWindow(prev, SW_SHOW);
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

	/* 限制隐式/延迟加载 DLL 仅从 System32 搜索并启用安全 SearchPath 模式，防 CWD 劫持 */
	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
	SetSearchPathMode(BASE_SEARCH_PATH_ENABLE_SAFE_SEARCHMODE |
			  BASE_SEARCH_PATH_PERMANENT);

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

	QueryPerformanceFrequency(&g_app.qpc_freq);
	QueryPerformanceCounter(&g_app.qpc_last);
	g_app.display_hz = 60.0;
	g_app.frame_timer = CreateWaitableTimerExW(
		NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
		TIMER_ALL_ACCESS);
	if (!g_app.frame_timer)
		g_app.frame_timer = CreateWaitableTimerW(NULL, FALSE, NULL);
	win_queue_init(&g_app.queue);
	win_settings_load(&g_app.cfg);
	win_playlists_load(&g_app.playlists);
	win_favorites_load(&g_app.favorites);
	refresh_cached_home_and_pl_paths();
	g_app.view = VIEW_HOME;
	g_app.page_anim = 1.0f;
	g_app.popup_anim = 1.0f;
	g_app.active_playlist_idx = -1;
	g_app.ab_a_ms = -1;
	g_app.ab_b_ms = -1;
	win_audio_opt_set_bitrate(g_app.cfg.audio_bitrate_kbps);
	recompute_active_palette();
	apply_keep_screen_on(g_app.cfg.keep_screen_on);
	scan_library();
	win_queue_set_mode(&g_app.queue,
			   (enum win_play_mode)(g_app.cfg.play_mode & 3));
	win_swprintf(g_app.status, 512, L"%ls",
		   g_app.track_count == 0
		   ? L"曲库为空：点击右上角“导入”粘贴链接或导入本地音频"
		   : L"就绪 · 点击左下角封面可进入全屏播放页");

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
	win_w = (int)(980 * sc);
	win_h = (int)(700 * sc);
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
	refresh_display_hz(g_app.hwnd);

	apply_always_on_top(g_app.cfg.always_on_top);
	sync_tray_icon(g_app.cfg.minimize_to_tray);
	sync_global_hotkeys(g_app.cfg.global_hotkeys);
	DragAcceptFiles(g_app.hwnd, TRUE);
	if (g_app.cfg.desktop_lyrics)
		win_float_lrc_show(g_app.hwnd, true,
				   g_app.cfg.desktop_lyrics_locked);
	win_smtc_init(g_app.hwnd);

	ShowWindow(g_app.hwnd, show);
	UpdateWindow(g_app.hwnd);

	request_wallpaper_async();
	if (!win_player_init(g_app.hwnd)) {
		set_status(L"音频播放器初始化失败");
	} else {
		win_player_set_speed((float)g_app.cfg.playback_speed);
		win_player_set_volume((float)g_app.cfg.volume);
		win_player_set_mute(g_app.cfg.muted);
		win_player_set_eq(g_app.cfg.eq_enabled, g_app.cfg.eq_bands);
		if (g_app.cfg.remember_playback && g_app.cfg.last_track[0]) {
			int last_i = find_track_by_fname(g_app.cfg.last_track);

			if (last_i >= 0) {
				int64_t pos_ns = (int64_t)(
					g_app.cfg.last_position_sec * 1e9);

				play_track_ex(last_i, pos_ns, true);
			}
		}
	}

	sync_anim_timer();
	maybe_start_optimization();

	/* 自适应显示器最高刷新率的高精度消息/帧步进循环（空闲时零占用阻塞） */
	for (;;) {
		while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
			if (msg.message == WM_QUIT)
				goto exit_loop;
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		if (g_app.anim_timer_on && g_app.hwnd) {
			LARGE_INTEGER now_qpc;
			double hz = g_app.display_hz > 1.0
				    ? g_app.display_hz : 60.0;
			int64_t step_ticks = (int64_t)llround(
				(double)g_app.qpc_freq.QuadPart / hz);

			if (step_ticks < 1)
				step_ticks = 1;
			QueryPerformanceCounter(&now_qpc);
			if (now_qpc.QuadPart >=
			    g_app.next_frame_qpc.QuadPart) {
				g_app.next_frame_qpc.QuadPart += step_ticks;
				if (g_app.next_frame_qpc.QuadPart <
				    now_qpc.QuadPart)
					g_app.next_frame_qpc.QuadPart =
						now_qpc.QuadPart + step_ticks;
				step_animations();
				UpdateWindow(g_app.hwnd);
				continue;
			}
			if (g_app.frame_timer) {
				int64_t rem = g_app.next_frame_qpc.QuadPart -
					      now_qpc.QuadPart;
				LARGE_INTEGER due;

				due.QuadPart = -(LONGLONG)(
					(rem * 10000000LL) /
					g_app.qpc_freq.QuadPart);
				if (due.QuadPart > -1000LL)
					due.QuadPart = -1000LL;
				SetWaitableTimer(g_app.frame_timer, &due, 0,
						 NULL, NULL, FALSE);
				MsgWaitForMultipleObjectsEx(
					1, &g_app.frame_timer, INFINITE,
					QS_ALLINPUT, MWMO_INPUTAVAILABLE);
			} else {
				DWORD ms = (DWORD)(
					((g_app.next_frame_qpc.QuadPart -
					  now_qpc.QuadPart) * 1000LL) /
					g_app.qpc_freq.QuadPart);

				if (ms < 1)
					ms = 1;
				MsgWaitForMultipleObjectsEx(
					0, NULL, ms, QS_ALLINPUT,
					MWMO_INPUTAVAILABLE);
			}
		} else {
			if (GetMessageW(&msg, NULL, 0, 0) <= 0)
				break;
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}

exit_loop:
	if (g_app.frame_timer) {
		CloseHandle(g_app.frame_timer);
		g_app.frame_timer = NULL;
	}
	apply_keep_screen_on(false);
	win_audio_opt_shutdown_wait(2500);
	win_player_shutdown();
	clear_thumb_cache();
	win_favorites_free(&g_app.favorites);
	win_playlists_free(&g_app.playlists);
	win_queue_free(&g_app.queue);
	win_lyrics_free(&g_app.lyrics);
	clear_batch_lrc_queue();
	free(g_app.multi_sel);
	free(g_app.picker_indices);
	free(g_app.vis_indices);
	free(g_app.tracks);
	win_gfx_shutdown(&g_app.gfx);
	CoUninitialize();
	if (single_mtx) {
		CloseHandle(single_mtx);
		single_mtx = NULL;
	}
	/* 释放单实例互斥锁并解除 KILL_ON_JOB_CLOSE 后再脱离 Job Object 启动自动升级安装程序 */
	if (g_app.pending_installer[0]) {
		if (g_child_job) {
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = { 0 };

			jeli.BasicLimitInformation.LimitFlags =
				JOB_OBJECT_LIMIT_BREAKAWAY_OK;
			SetInformationJobObject(
				g_child_job, JobObjectExtendedLimitInformation,
				&jeli, sizeof(jeli));
		}
		win_update_launch_installer(g_app.pending_installer);
	}
	return (int)msg.wParam;
}
