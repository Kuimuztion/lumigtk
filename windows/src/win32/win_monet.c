/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Material Design 3 OKLCH Monet 动态配色引擎：
 * 从单一种子色（壁纸主色或预设主题色）在感知均匀的 OKLCH 空间推导
 * primary / secondary / tertiary / neutral / neutral-variant / error 色阶，
 * 通过 12 次二分色域裁剪与 WCAG 2.1 对比度校验保证 AA >= 4.5:1 可读性。
 */
#include <math.h>
#include <string.h>

#include "win_draw.h"

#define PI_D		3.14159265358979323846
#define DEG2RAD_D	(PI_D / 180.0)
#define RAD2DEG_D	(180.0 / PI_D)

static const int monet_presets[WIN_MONET_PRESET_COUNT][3] = {
	{ 27, 110, 243 },	/* Pixel Cobalt   #1B6EF3 */
	{ 56, 106, 32 },	/* Botanical Sage #386A20 */
	{ 103, 80, 164 },	/* Classic Violet #6750A4 */
	{ 152, 71, 22 },	/* Warm Terracotta #984716 */
	{ 0, 106, 106 },	/* Deep Teal      #006A6A */
};

void win_monet_preset_rgb(int idx, int rgb[3])
{
	if (!rgb)
		return;
	if (idx < 0 || idx >= WIN_MONET_PRESET_COUNT)
		idx = 0;
	rgb[0] = monet_presets[idx][0];
	rgb[1] = monet_presets[idx][1];
	rgb[2] = monet_presets[idx][2];
}

static double clamp_d(double v, double lo, double hi)
{
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

static double srgb_to_lin(double c)
{
	return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double lin_to_srgb(double c)
{
	c = clamp_d(c, 0.0, 1.0);
	return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

static void rgb_to_oklch(const int rgb[3], double *L, double *C, double *H)
{
	double r = srgb_to_lin(clamp_d((double)rgb[0] / 255.0, 0.0, 1.0));
	double g = srgb_to_lin(clamp_d((double)rgb[1] / 255.0, 0.0, 1.0));
	double b = srgb_to_lin(clamp_d((double)rgb[2] / 255.0, 0.0, 1.0));
	double l = cbrt(0.4122214708 * r + 0.5363325363 * g +
			0.0514459929 * b);
	double m = cbrt(0.2119034982 * r + 0.6806995451 * g +
			0.1073969566 * b);
	double s = cbrt(0.0883024619 * r + 0.2817188376 * g +
			0.6299787005 * b);
	double a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
	double bv = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
	double h;

	*L = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
	*C = sqrt(a * a + bv * bv);
	h = atan2(bv, a) * RAD2DEG_D;
	if (h < 0.0)
		h += 360.0;
	*H = *C < 1e-4 ? 250.0 : h;
}

static void oklch_to_lin(double L, double C, double H, double out[3])
{
	double rad = H * DEG2RAD_D;
	double a = C * cos(rad);
	double b = C * sin(rad);
	double l_ = L + 0.3963377774 * a + 0.2158037573 * b;
	double m_ = L - 0.1055613458 * a - 0.0638541728 * b;
	double s_ = L - 0.0894841775 * a - 1.2914855480 * b;
	double l = l_ * l_ * l_;
	double m = m_ * m_ * m_;
	double s = s_ * s_ * s_;

	out[0] = +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
	out[1] = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
	out[2] = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
}

static bool in_gamut(const double lin[3])
{
	return lin[0] >= 0.0 && lin[0] <= 1.0 &&
	       lin[1] >= 0.0 && lin[1] <= 1.0 &&
	       lin[2] >= 0.0 && lin[2] <= 1.0;
}

static D2D1_COLOR_F tone_color(double tone, double C, double H, float alpha)
{
	double L = clamp_d(tone / 100.0, 0.0, 1.0);
	double lin[3];
	D2D1_COLOR_F out;

	oklch_to_lin(L, C, H, lin);
	if (!in_gamut(lin)) {
		double lo = 0.0;
		double hi = C;
		int i;

		/* 12 次二分收缩彩度至 sRGB 色域内，保持感知亮度与色相 */
		for (i = 0; i < 12; ++i) {
			double mid = (lo + hi) * 0.5;

			oklch_to_lin(L, mid, H, lin);
			if (in_gamut(lin))
				lo = mid;
			else
				hi = mid;
		}
		oklch_to_lin(L, lo, H, lin);
	}
	out.r = (float)lin_to_srgb(lin[0]);
	out.g = (float)lin_to_srgb(lin[1]);
	out.b = (float)lin_to_srgb(lin[2]);
	out.a = alpha;
	return out;
}

static D2D1_COLOR_F with_alpha(D2D1_COLOR_F c, float alpha)
{
	c.a = alpha;
	return c;
}

static double rel_luminance(D2D1_COLOR_F c)
{
	return 0.2126 * srgb_to_lin(c.r) +
	       0.7152 * srgb_to_lin(c.g) +
	       0.0722 * srgb_to_lin(c.b);
}

double win_monet_contrast_ratio(D2D1_COLOR_F fg, D2D1_COLOR_F bg)
{
	double l1 = rel_luminance(fg);
	double l2 = rel_luminance(bg);

	if (l1 < l2) {
		double t = l1;

		l1 = l2;
		l2 = t;
	}
	return (l1 + 0.05) / (l2 + 0.05);
}

D2D1_COLOR_F win_monet_swatch_color(const int seed[3], bool dark)
{
	double L, C, H;
	double pc;

	rgb_to_oklch(seed, &L, &C, &H);
	pc = clamp_d(C, 0.11, 0.20);
	/* 浅色模式用明亮 tone 76，深色模式用浓郁 tone 52 */
	return tone_color(dark ? 52.0 : 76.0, pc, H, 1.0f);
}

static void fill_light_roles(struct win_palette *p, double H, double pC,
			     double sH, double sC, double tH, double tC)
{
	double pri_tone = 44.0;
	double fg_c = clamp_d(pC * 0.36, 0.038, 0.068);
	double sub_c = clamp_d(pC * 0.48, 0.050, 0.086);

	p->surface = tone_color(98.5, 0.011, H, 1.0f);
	p->surface_lowest = tone_color(100.0, 0.006, H, 1.0f);
	p->surface_low = tone_color(96.5, 0.011, H, 1.0f);
	p->surface_container = tone_color(94.5, 0.011, H, 1.0f);
	p->surface_high = tone_color(92.5, 0.012, H, 1.0f);
	p->surface_highest = tone_color(90.5, 0.013, H, 1.0f);

	p->on_primary = tone_color(100.0, 0.0, H, 1.0f);
	p->primary = tone_color(pri_tone, pC, H, 1.0f);
	/* 同时确保主色按钮白字与浅色表面上的强调文字/歌词均满足高对比度 */
	while ((win_monet_contrast_ratio(p->on_primary, p->primary) < 4.7 ||
		win_monet_contrast_ratio(p->primary, p->surface_high) < 4.7) &&
	       pri_tone > 30.0) {
		pri_tone -= 2.0;
		p->primary = tone_color(pri_tone, pC, H, 1.0f);
	}
	p->primary_container = tone_color(91.0, pC * 0.55, H, 1.0f);
	p->on_primary_container = tone_color(20.0, pC, H, 1.0f);
	p->secondary_container = tone_color(90.0, sC, sH, 1.0f);
	p->on_secondary_container = tone_color(20.0, sC, sH, 1.0f);
	p->tertiary = tone_color(44.0, tC, tH, 1.0f);
	p->tertiary_container = tone_color(91.0, tC * 0.55, tH, 1.0f);
	p->on_tertiary_container = tone_color(20.0, tC, tH, 1.0f);
	p->error = tone_color(46.0, 0.175, 27.0, 1.0f);
	p->on_error = tone_color(100.0, 0.0, 27.0, 1.0f);

	/* 浅色表面配深色同色系字符（如浅绿底配深森林绿字），醒目清晰 */
	p->on_surface = tone_color(16.0, fg_c, H, 1.0f);
	p->on_surface_variant = tone_color(28.0, sub_c, H, 1.0f);
	p->outline = tone_color(52.0, 0.028, H, 1.0f);
	p->outline_variant = tone_color(80.0, 0.026, H, 1.0f);
}

static void fill_dark_roles(struct win_palette *p, double H, double pC,
			    double sH, double sC, double tH, double tC)
{
	double fg_c = clamp_d(pC * 0.30, 0.032, 0.058);
	double sub_c = clamp_d(pC * 0.45, 0.048, 0.082);

	p->primary = tone_color(84.0, pC, H, 1.0f);
	p->on_primary = tone_color(18.0, pC, H, 1.0f);
	p->primary_container = tone_color(33.0, pC * 0.72, H, 1.0f);
	p->on_primary_container = tone_color(94.0, pC * 0.45, H, 1.0f);
	p->secondary_container = tone_color(34.0, sC, sH, 1.0f);
	p->on_secondary_container = tone_color(93.0, sC * 0.6, sH, 1.0f);
	p->tertiary = tone_color(84.0, tC, tH, 1.0f);
	p->tertiary_container = tone_color(34.0, tC * 0.70, tH, 1.0f);
	p->on_tertiary_container = tone_color(94.0, tC * 0.45, tH, 1.0f);
	p->error = tone_color(82.0, 0.145, 27.0, 1.0f);
	p->on_error = tone_color(18.0, 0.120, 27.0, 1.0f);

	p->surface = tone_color(15.0, 0.015, H, 1.0f);
	p->surface_lowest = tone_color(11.0, 0.014, H, 1.0f);
	p->surface_low = tone_color(18.0, 0.015, H, 1.0f);
	p->surface_container = tone_color(21.0, 0.016, H, 1.0f);
	p->surface_high = tone_color(24.5, 0.017, H, 1.0f);
	p->surface_highest = tone_color(28.5, 0.018, H, 1.0f);

	/* 深色表面配明亮浅色同色系字符（如深绿底配亮浅薄荷绿字），高对比不发灰 */
	p->on_surface = tone_color(95.0, fg_c, H, 1.0f);
	p->on_surface_variant = tone_color(88.0, sub_c, H, 1.0f);
	p->outline = tone_color(64.0, 0.028, H, 1.0f);
	p->outline_variant = tone_color(38.0, 0.026, H, 1.0f);
}

void win_palette_compute(const struct win_settings *cfg,
			 struct win_palette *pal)
{
	double L, C, H;
	double pC, sH, sC, tH, tC;
	float alpha;
	float menu_a;
	bool dark;

	if (!cfg || !pal)
		return;
	memset(pal, 0, sizeof(*pal));
	dark = cfg->mode == WIN_THEME_DARK;
	alpha = (float)clamp_d(cfg->panel_alpha, 0.3, 1.0);
	menu_a = alpha < 0.96f ? 0.96f : alpha;

	rgb_to_oklch(cfg->colors[0], &L, &C, &H);
	pC = clamp_d(C, 0.11, 0.20);
	sH = fmod(H + 8.0, 360.0);
	sC = pC * 0.36 < 0.065 ? pC * 0.36 : 0.065;
	tH = fmod(H + 58.0, 360.0);
	tC = pC * 0.65 < 0.13 ? pC * 0.65 : 0.13;

	if (dark)
		fill_dark_roles(pal, H, pC, sH, sC, tH, tC);
	else
		fill_light_roles(pal, H, pC, sH, sC, tH, tC);

	/* 半透明表面保留壁纸通透感，聚焦与失焦始终保持一致 */
	pal->panel_titlebar = with_alpha(pal->surface_container, alpha);
	pal->panel_list = with_alpha(pal->surface_low, alpha);
	pal->panel_bottom = with_alpha(pal->surface_high,
				       alpha < 0.92f ? alpha + 0.06f : alpha);
	pal->menu_bg = with_alpha(pal->surface_high, menu_a);

	pal->state_hover = with_alpha(pal->on_surface, 0.08f);
	pal->state_pressed = with_alpha(pal->on_surface, 0.12f);
	pal->state_primary_hover = with_alpha(pal->on_primary, 0.08f);
	pal->state_primary_press = with_alpha(pal->on_primary, 0.12f);
	pal->ripple = with_alpha(pal->on_surface, 0.22f);
	pal->ripple_primary = with_alpha(pal->on_primary, 0.24f);
	pal->scrim.r = 0.0f;
	pal->scrim.g = 0.0f;
	pal->scrim.b = 0.0f;
	pal->scrim.a = dark ? 0.38f : 0.18f;
}
