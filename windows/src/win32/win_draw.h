/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_DRAW_H
#define LUMIGTK_WIN_DRAW_H

#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <stdbool.h>
#include <stdint.h>

#include "win_settings.h"

/* 预设 Monet 种子色数量（Pixel Cobalt / Sage / Violet / Terracotta / Teal） */
#define WIN_MONET_PRESET_COUNT	5

/*
 * struct win_palette - Material Design 3 OKLCH Monet 渲染色表
 * @primary / @on_primary:                     主强调色及其前景色
 * @primary_container / @on_primary_container: 主强调容器色及其前景色
 * @secondary_container / @on_secondary_container: 辅强调容器色及其前景色
 * @tertiary / @tertiary_container / @on_tertiary_container: 第三强调色系
 * @error / @on_error:                         错误/关闭按钮色及其前景色
 * @surface / @surface_lowest..highest:        5 级不透明色调表面阶梯
 * @panel_titlebar / @panel_list / @panel_bottom: 叠加 panel_alpha 的半透明表面
 * @menu_bg:                                   下拉浮层菜单高可读性背景色
 * @on_surface / @on_surface_variant:          主/次正文前景色
 * @outline / @outline_variant:                主/次边框描边色
 * @state_hover / @state_pressed:              M3 8% 悬停与 12% 按下态层
 * @state_primary_hover / @state_primary_press:主色按钮上的态层
 * @ripple / @ripple_primary:                  径向 Material Ripple 颜色
 * @scrim:                                     浮层阴影与遮罩基础色
 */
struct win_palette {
	D2D1_COLOR_F	primary;
	D2D1_COLOR_F	on_primary;
	D2D1_COLOR_F	primary_container;
	D2D1_COLOR_F	on_primary_container;
	D2D1_COLOR_F	secondary_container;
	D2D1_COLOR_F	on_secondary_container;
	D2D1_COLOR_F	tertiary;
	D2D1_COLOR_F	tertiary_container;
	D2D1_COLOR_F	on_tertiary_container;
	D2D1_COLOR_F	error;
	D2D1_COLOR_F	on_error;

	D2D1_COLOR_F	surface;
	D2D1_COLOR_F	surface_lowest;
	D2D1_COLOR_F	surface_low;
	D2D1_COLOR_F	surface_container;
	D2D1_COLOR_F	surface_high;
	D2D1_COLOR_F	surface_highest;

	D2D1_COLOR_F	panel_titlebar;
	D2D1_COLOR_F	panel_list;
	D2D1_COLOR_F	panel_bottom;
	D2D1_COLOR_F	menu_bg;

	D2D1_COLOR_F	on_surface;
	D2D1_COLOR_F	on_surface_variant;
	D2D1_COLOR_F	outline;
	D2D1_COLOR_F	outline_variant;

	D2D1_COLOR_F	state_hover;
	D2D1_COLOR_F	state_pressed;
	D2D1_COLOR_F	state_primary_hover;
	D2D1_COLOR_F	state_primary_press;
	D2D1_COLOR_F	ripple;
	D2D1_COLOR_F	ripple_primary;
	D2D1_COLOR_F	scrim;
};

/*
 * struct win_gfx - 全局共享 Direct2D / DirectWrite 工厂、画笔样式与字体集合
 * @d2d:              Direct2D 单线程工厂
 * @dw:               DirectWrite 共享工厂
 * @stroke_round:     圆端/圆角折线描边样式（用于波浪进度条与 M3 矢量图标）
 * @fmt_headline:     全屏播放页主标题 23 DIP 粗体
 * @fmt_title:        曲目与卡片主标题 16 DIP 半粗体
 * @fmt_header:       顶栏与分段标题 14.5 DIP 半粗体
 * @fmt_regular:      正文列表 14 DIP 常规体
 * @fmt_label:        按钮与标签 13 DIP 半粗体
 * @fmt_small:        状态与辅助说明 12 DIP 常规体
 * @fmt_mono:         等宽时间显示 12.5 DIP 常规体
 * @fmt_lyric_active: 全屏播放页当前高亮歌词 18 DIP 半粗体
 * @fmt_lyric_dim:    全屏播放页上下文歌词 14.5 DIP 常规体
 */
struct win_gfx {
	ID2D1Factory		*d2d;
	IDWriteFactory		*dw;
	ID2D1StrokeStyle	*stroke_round;
	IDWriteTextFormat	*fmt_headline;
	IDWriteTextFormat	*fmt_title;
	IDWriteTextFormat	*fmt_header;
	IDWriteTextFormat	*fmt_regular;
	IDWriteTextFormat	*fmt_label;
	IDWriteTextFormat	*fmt_small;
	IDWriteTextFormat	*fmt_mono;
	IDWriteTextFormat	*fmt_lyric_active;
	IDWriteTextFormat	*fmt_lyric_dim;
};

/* 窗口控制按钮图标类型（传入 win_draw_icon_win_btn 的 kind） */
enum win_caption_icon {
	WIN_CAP_MIN = 0,
	WIN_CAP_MAX = 1,
	WIN_CAP_CLOSE = 2,
};

/*
 * win_monet_preset_rgb - 获取内置 Monet 预设种子色 RGB 值
 * @idx: 预设下标 [0, WIN_MONET_PRESET_COUNT)
 * @rgb: 输出 RGB 三元组（0..255），非 NULL
 */
void win_monet_preset_rgb(int idx, int rgb[3]);

/*
 * win_monet_swatch_color - 计算自适应主题色板显示色（浅色 tone 76，深色 52）
 * @seed: 原始种子色 RGB（0..255），非 NULL
 * @dark: true 深色模式，false 浅色模式
 *
 * 返回值: 经 OKLCH 色域裁剪后的 Direct2D 颜色。
 */
D2D1_COLOR_F win_monet_swatch_color(const int seed[3], bool dark);

/*
 * win_monet_contrast_ratio - 计算两色之间的 WCAG 2.1 对比度
 * @fg: 前景色（忽略 alpha）
 * @bg: 背景色（忽略 alpha）
 *
 * 返回值: 对比度比值，范围 [1.0, 21.0]。
 */
double win_monet_contrast_ratio(D2D1_COLOR_F fg, D2D1_COLOR_F bg);

/*
 * win_palette_compute - 按 M3 OKLCH Monet 算法由配置推导完整色表
 * @cfg: 当前应用配置，非 NULL
 * @pal: 输出色表，非 NULL
 */
void win_palette_compute(const struct win_settings *cfg,
			 struct win_palette *pal);

/*
 * win_gfx_init - 初始化 Direct2D / DirectWrite 工厂与标准 M3 字体阶梯
 * @g: 目标图形上下文结构，非 NULL
 *
 * 返回值: true 成功；false 初始化失败。
 */
bool win_gfx_init(struct win_gfx *g);

/*
 * win_gfx_shutdown - 释放 win_gfx 持有的全部 COM 对象
 * @g: 图形上下文指针，可为 NULL
 */
void win_gfx_shutdown(struct win_gfx *g);

/*
 * win_d2d_rect - 构造 D2D1_RECT_F 的便捷函数
 */
D2D1_RECT_F win_d2d_rect(float x, float y, float w, float h);

/*
 * win_rect_scale - 围绕中心按比例缩放矩形（用于按压弹性反馈）
 */
D2D1_RECT_F win_rect_scale(D2D1_RECT_F rc, float scale);

/*
 * win_pt_in_rect - 判断逻辑坐标点 (x, y) 是否落在矩形 @r 内
 */
bool win_pt_in_rect(float x, float y, D2D1_RECT_F r);

/*
 * win_pt_in_circle - 判断逻辑坐标点是否落在圆心居中于 @r 的正圆内
 */
bool win_pt_in_circle(float x, float y, D2D1_RECT_F r);

/* 基础几何与圆角/全跑道/正圆绘制 */
void win_draw_round_fill(ID2D1HwndRenderTarget *rt,
			 ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			 float radius, D2D1_COLOR_F color);
void win_draw_round_stroke(ID2D1HwndRenderTarget *rt,
			   ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			   float radius, float width, D2D1_COLOR_F color);
void win_draw_pill_fill(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			D2D1_RECT_F rc, D2D1_COLOR_F color);
void win_draw_pill_stroke(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			  D2D1_RECT_F rc, float width, D2D1_COLOR_F color);
void win_draw_circle_fill(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			  D2D1_RECT_F rc, D2D1_COLOR_F color);
void win_draw_circle_stroke(ID2D1HwndRenderTarget *rt,
			    ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			    float width, D2D1_COLOR_F color);

/*
 * win_draw_soft_shadow - 绘制 M3 柔和色调浮层投影（用于自绘菜单与弹窗）
 */
void win_draw_soft_shadow(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			  D2D1_RECT_F rc, float radius, bool dark);

/*
 * win_draw_clipped_ripple - 在圆角矩形裁切蒙版内绘制径向 Material Ripple
 * @progress: 波纹扩散进度 [0.0, 1.0]
 */
void win_draw_clipped_ripple(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			     ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			     float radius, float ox, float oy,
			     float progress, D2D1_COLOR_F color);

/*
 * win_draw_text - 在矩形内绘制单行文字（DirectWrite 自动省略号裁剪）
 */
void win_draw_text(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
		   IDWriteTextFormat *fmt, const wchar_t *text,
		   D2D1_RECT_F rc, D2D1_COLOR_F color,
		   DWRITE_TEXT_ALIGNMENT align);

/*
 * win_draw_text_over_wp - 在壁纸上方绘制带柔和对比度阴影的高可读性文字
 * @rt / @br / @fmt / @text / @rc / @color / @align: 同 win_draw_text
 * @with_shadow: true 时绘制轻柔背光/投影防止高亮壁纸冲淡文字
 * @dark_mode:   true 深色模式（投暗影），false 浅色模式（投柔白光晕）
 */
void win_draw_text_over_wp(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			   IDWriteTextFormat *fmt, const wchar_t *text,
			   D2D1_RECT_F rc, D2D1_COLOR_F color,
			   DWRITE_TEXT_ALIGNMENT align,
			   bool with_shadow, bool dark_mode);

/*
 * win_draw_cover_bitmap - 按 CSS cover + center 规则铺满绘制壁纸位图
 */
void win_draw_cover_bitmap(ID2D1HwndRenderTarget *rt, ID2D1Bitmap *bmp,
			   uint32_t bw, uint32_t bh, float dw, float dh);

/*
 * win_draw_wavy_scrubber - 绘制 M3 Expressive 波浪媒体进度条
 * @frac:     当前播放比例 [0.0, 1.0]
 * @phase:    正弦波流动相位（弧度）
 * @wave_amp: 波幅（0 为暂停平滑直线，最高约 2.6 DIP）
 * @active:   悬停或拖拽时为 true（加粗滑块手柄）
 */
void win_draw_wavy_scrubber(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			    ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			    double frac, float phase, float wave_amp,
			    bool active, const struct win_palette *pal);

/*
 * win_draw_m3_switch - 绘制 Material Design 3 开关（52x32 跑道与动效圆柄）
 */
void win_draw_m3_switch(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			bool on, bool hovered, const struct win_palette *pal);

/*
 * win_draw_segmented_2 - 绘制严格裁切零溢出的 M3 双段胶囊选择器
 * @active_idx: 当前选中段（0 左 / 1 右）
 * @hover_idx:  当前悬停段（-1 无 / 0 左 / 1 右）
 */
void win_draw_segmented_2(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  const wchar_t *left_lbl, const wchar_t *right_lbl,
			  int active_idx, int hover_idx,
			  const struct win_palette *pal);

/* M3 矢量图标绘制（全部基于 Direct2D 路径，任意 DPI 下锐利） */
void win_draw_icon_prev(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col);
void win_draw_icon_next(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col);
void win_draw_icon_play(ID2D1HwndRenderTarget *rt, ID2D1Factory *d2d,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col);
void win_draw_icon_pause(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			 D2D1_RECT_F rc, D2D1_COLOR_F col);
void win_draw_icon_gear(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col);
void win_draw_icon_import(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  D2D1_COLOR_F col);
void win_draw_icon_chevron(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			   ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			   D2D1_COLOR_F col, bool flipped);
void win_draw_icon_check(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			 ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			 D2D1_COLOR_F col);
void win_draw_icon_note(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col);
void win_draw_icon_mode(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc, int mode,
			D2D1_COLOR_F col);
void win_draw_icon_win_btn(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			   ID2D1SolidColorBrush *br, D2D1_RECT_F rc, int kind,
			   bool maximized, D2D1_COLOR_F col);

/*
 * win_draw_rainbow_ball - 绘制第 6 颗彩虹自定义取色球（带选中勾选或色盘标记）
 */
void win_draw_rainbow_ball(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			   ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			   bool active);

/*
 * win_draw_pill_chip - 绘制 M3 可选胶囊芯片（倍速/睡眠定时选项）
 */
void win_draw_pill_chip(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			const wchar_t *label, bool selected, bool hovered,
			const struct win_palette *pal);

/*
 * win_draw_icon_more - 绘制三点竖排更多操作图标
 */
void win_draw_icon_more(ID2D1HwndRenderTarget *rt, ID2D1SolidColorBrush *br,
			D2D1_RECT_F rc, D2D1_COLOR_F col);

/*
 * win_draw_circular_bitmap - 圆形裁切绘制封面位图（支持唱片旋转与无封面占位）
 * @bmp:      封面 Direct2D 位图，可为 NULL（自动绘制 Monet 音符占位圆）
 * @bw, @bh:  位图原始像素宽高
 * @rc:       目标正方形绘制区域（DIP）
 * @spin_deg: 顺时针旋转角度（度）
 * @pal:      当前 M3 渲染色表
 */
void win_draw_circular_bitmap(ID2D1HwndRenderTarget *rt,
			      const struct win_gfx *g,
			      ID2D1SolidColorBrush *br, ID2D1Bitmap *bmp,
			      uint32_t bw, uint32_t bh, D2D1_RECT_F rc,
			      float spin_deg, const struct win_palette *pal);

/*
 * win_draw_polar_wavy_ring - 绘制 M3 Expressive 圆形动态波浪进度环
 * @cx, @cy:  圆心坐标（DIP）
 * @radius:   基础圆环半径（DIP）
 * @frac:     播放进度比例 [0.0, 1.0]
 * @phase:    极坐标正弦波流动相位（弧度）
 * @wave_amp: 当前波幅（暂停时平滑趋近 0）
 * @wavy:     true 启用 M3 波浪风格；false 极简平滑圆环
 * @active:   悬停或拖拽圆环时为 true（突出手柄与线宽）
 * @pal:      当前 M3 渲染色表
 */
void win_draw_polar_wavy_ring(ID2D1HwndRenderTarget *rt,
			      const struct win_gfx *g,
			      ID2D1SolidColorBrush *br, float cx, float cy,
			      float radius, double frac, float phase,
			      float wave_amp, bool wavy, bool active,
			      const struct win_palette *pal);

/* 扩展矢量图标：返回、置顶、音量、搜索、图片、歌词、关闭小叉 */
void win_draw_icon_back(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			D2D1_COLOR_F col);
void win_draw_icon_pin(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
		       ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
		       bool pinned, D2D1_COLOR_F col);
void win_draw_icon_volume(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  float volume, bool muted, D2D1_COLOR_F col);
void win_draw_icon_search(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  D2D1_COLOR_F col);
void win_draw_icon_image(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			 ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			 D2D1_COLOR_F col);
void win_draw_icon_lyrics(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			  ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			  D2D1_COLOR_F col);

/*
 * win_draw_rounded_bitmap - 圆角裁切绘制 Cover 裁切位图（用于首页大封面卡片）
 */
void win_draw_rounded_bitmap(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			     ID2D1Bitmap *bmp, uint32_t bw, uint32_t bh,
			     D2D1_RECT_F rc, float radius, float opacity);

/* 心形收藏图标、歌单大图标、曲库唱片大图标 */
void win_draw_icon_heart(ID2D1HwndRenderTarget *rt, const struct win_gfx *g,
			 ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			 bool filled, D2D1_COLOR_F col);
void win_draw_icon_playlist_big(ID2D1HwndRenderTarget *rt,
				const struct win_gfx *g,
				ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
				D2D1_COLOR_F col);
void win_draw_icon_library_big(ID2D1HwndRenderTarget *rt,
			       const struct win_gfx *g,
			       ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			       D2D1_COLOR_F col);

/*
 * win_draw_waveform_slider - 绘制 64 柱 M3 真实音频波形进度条（支持 A-B 区间高亮与播放律动）
 * @bars:       归一化波形振幅数组 [0.0, 1.0]
 * @bar_count:  波形柱数量
 * @frac:       当前播放进度 [0.0, 1.0]
 * @ab_a_frac:  A 点归一化进度（< 0 表示未设置）
 * @ab_b_frac:  B 点归一化进度（< 0 表示未设置）
 * @phase:      动态波浪相位（rad）
 * @live_amp:   实时能量振幅（0 表示静止/暂停）
 * @active:     悬停或拖拽中为 true
 */
void win_draw_waveform_slider(ID2D1HwndRenderTarget *rt,
			      ID2D1SolidColorBrush *br, D2D1_RECT_F rc,
			      const float *bars, int bar_count, double frac,
			      double ab_a_frac, double ab_b_frac,
			      float phase, float live_amp,
			      bool active, const struct win_palette *pal);

#endif /* LUMIGTK_WIN_DRAW_H */
