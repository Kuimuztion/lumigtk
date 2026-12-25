/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Material Design 3 OKLCH Monet 动态配色引擎与图片主色提取（与 Windows/Android 1:1 一致）。
 */
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <string.h>

#include "monet.h"

#define DEG2RAD		(3.14159265358979323846 / 180.0)
#define RAD2DEG		(180.0 / 3.14159265358979323846)
#define HUE_BINS	12
#define SAMPLE_SIZE	64
#define MIN_SAT		0.25
#define MIN_VAL		0.20

static const int presets[MONET_PRESET_COUNT][3] = {
	{ 27, 110, 243 },	/* 蓝 */
	{ 56, 106, 32 },	/* 绿 */
	{ 103, 80, 164 },	/* 紫 */
	{ 152, 71, 22 },	/* 暖橙 */
	{ 0, 106, 106 },	/* 青 */
};

static double clampd(double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static double srgb_to_lin(double c)
{
	return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double lin_to_srgb(double c)
{
	double x = clampd(c, 0.0, 1.0);

	return x <= 0.0031308 ? 12.92 * x : 1.055 * pow(x, 1.0 / 2.4) - 0.055;
}

static void rgb_to_oklch(const int rgb[3], double *l_out, double *c_out,
			 double *h_out)
{
	double r = srgb_to_lin(clampd(rgb[0] / 255.0, 0.0, 1.0));
	double g = srgb_to_lin(clampd(rgb[1] / 255.0, 0.0, 1.0));
	double b = srgb_to_lin(clampd(rgb[2] / 255.0, 0.0, 1.0));
	double l = cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
	double m = cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
	double s = cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
	double a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
	double bv = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
	double c = sqrt(a * a + bv * bv);
	double h = atan2(bv, a) * RAD2DEG;

	if (h < 0.0)
		h += 360.0;
	*l_out = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
	*c_out = c;
	*h_out = c < 1e-4 ? 250.0 : h;
}

static void oklch_to_lin(double l_val, double c_val, double h_val,
			 double lin[3])
{
	double rad = h_val * DEG2RAD;
	double a = c_val * cos(rad);
	double b = c_val * sin(rad);
	double l1 = l_val + 0.3963377774 * a + 0.2158037573 * b;
	double m1 = l_val - 0.1055613458 * a - 0.0638541728 * b;
	double s1 = l_val - 0.0894841775 * a - 1.2914855480 * b;
	double l = l1 * l1 * l1;
	double m = m1 * m1 * m1;
	double s = s1 * s1 * s1;

	lin[0] = +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
	lin[1] = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
	lin[2] = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
}

static bool in_gamut(const double lin[3])
{
	return lin[0] >= 0.0 && lin[0] <= 1.0 &&
	       lin[1] >= 0.0 && lin[1] <= 1.0 &&
	       lin[2] >= 0.0 && lin[2] <= 1.0;
}

static struct monet_rgba tone_color(double tone, double c_val, double h_val)
{
	double l_val = clampd(tone / 100.0, 0.0, 1.0);
	double lin[3];
	struct monet_rgba out;

	oklch_to_lin(l_val, c_val, h_val, lin);
	if (!in_gamut(lin)) {
		double lo = 0.0;
		double hi = c_val;
		int i;

		for (i = 0; i < 12; ++i) {
			double mid = (lo + hi) * 0.5;

			oklch_to_lin(l_val, mid, h_val, lin);
			if (in_gamut(lin))
				lo = mid;
			else
				hi = mid;
		}
		oklch_to_lin(l_val, lo, h_val, lin);
	}
	out.r = lin_to_srgb(lin[0]);
	out.g = lin_to_srgb(lin[1]);
	out.b = lin_to_srgb(lin[2]);
	out.a = 1.0;
	return out;
}

static double rel_luminance(struct monet_rgba c)
{
	return 0.2126 * srgb_to_lin(c.r) +
	       0.7152 * srgb_to_lin(c.g) +
	       0.0722 * srgb_to_lin(c.b);
}

static double contrast_ratio(struct monet_rgba a, struct monet_rgba b)
{
	double la = rel_luminance(a);
	double lb = rel_luminance(b);
	double hi = la > lb ? la : lb;
	double lo = la < lb ? la : lb;

	return (hi + 0.05) / (lo + 0.05);
}

void monet_preset_rgb(int idx, int out[3])
{
	int safe = (idx >= 0 && idx < MONET_PRESET_COUNT) ? idx : 0;

	out[0] = presets[safe][0];
	out[1] = presets[safe][1];
	out[2] = presets[safe][2];
}

struct monet_rgba monet_swatch_color(const int seed_rgb[3], bool dark)
{
	double l, c, h;

	rgb_to_oklch(seed_rgb, &l, &c, &h);
	return tone_color(dark ? 52.0 : 76.0, clampd(c, 0.11, 0.20), h);
}

void monet_compute_palette(const int seed_rgb[3], bool dark,
			   struct monet_palette *out)
{
	double l, c, h;
	double pc, sh, sc, th, tc;

	rgb_to_oklch(seed_rgb, &l, &c, &h);
	pc = clampd(c, 0.11, 0.20);
	sh = fmod(h + 8.0, 360.0);
	sc = pc * 0.36 < 0.065 ? pc * 0.36 : 0.065;
	th = fmod(h + 58.0, 360.0);
	tc = pc * 0.65 < 0.13 ? pc * 0.65 : 0.13;

	if (dark) {
		double fg_c = clampd(pc * 0.30, 0.032, 0.058);
		double sub_c = clampd(pc * 0.45, 0.048, 0.082);

		out->primary = tone_color(84.0, pc, h);
		out->on_primary = tone_color(18.0, pc, h);
		out->primary_container = tone_color(33.0, pc * 0.72, h);
		out->on_primary_container = tone_color(94.0, pc * 0.45, h);
		out->secondary_container = tone_color(34.0, sc, sh);
		out->on_secondary_container = tone_color(93.0, sc * 0.6, sh);
		out->tertiary = tone_color(84.0, tc, th);
		out->tertiary_container = tone_color(34.0, tc * 0.70, th);
		out->on_tertiary_container = tone_color(94.0, tc * 0.45, th);
		out->error = tone_color(82.0, 0.145, 27.0);
		out->on_error = tone_color(18.0, 0.120, 27.0);
		out->surface = tone_color(15.0, 0.015, h);
		out->surface_lowest = tone_color(11.0, 0.014, h);
		out->surface_low = tone_color(18.0, 0.015, h);
		out->surface_container = tone_color(21.0, 0.016, h);
		out->surface_high = tone_color(24.5, 0.017, h);
		out->surface_highest = tone_color(28.5, 0.018, h);
		/* 深色表面配明亮浅色同色系字符（如深绿底配亮浅薄荷绿字） */
		out->on_surface = tone_color(95.0, fg_c, h);
		out->on_surface_variant = tone_color(88.0, sub_c, h);
		out->outline = tone_color(64.0, 0.028, h);
		out->outline_variant = tone_color(38.0, 0.026, h);
		return;
	}

	out->surface = tone_color(98.5, 0.011, h);
	out->surface_lowest = tone_color(100.0, 0.006, h);
	out->surface_low = tone_color(96.5, 0.011, h);
	out->surface_container = tone_color(94.5, 0.011, h);
	out->surface_high = tone_color(92.5, 0.012, h);
	out->surface_highest = tone_color(90.5, 0.013, h);
	{
		double pt = 44.0;

		out->on_primary = tone_color(100.0, 0.0, h);
		out->primary = tone_color(pt, pc, h);
		while ((contrast_ratio(out->on_primary, out->primary) < 4.7 ||
			contrast_ratio(out->primary, out->surface_high) < 4.7) &&
		       pt > 30.0) {
			pt -= 2.0;
			out->primary = tone_color(pt, pc, h);
		}
	}
	out->primary_container = tone_color(91.0, pc * 0.55, h);
	out->on_primary_container = tone_color(20.0, pc, h);
	out->secondary_container = tone_color(90.0, sc, sh);
	out->on_secondary_container = tone_color(20.0, sc, sh);
	out->tertiary = tone_color(44.0, tc, th);
	out->tertiary_container = tone_color(91.0, tc * 0.55, th);
	out->on_tertiary_container = tone_color(20.0, tc, th);
	out->error = tone_color(46.0, 0.175, 27.0);
	out->on_error = tone_color(100.0, 0.0, 27.0);
	/* 浅色表面配深色同色系字符（如浅绿底配深森林绿字） */
	out->on_surface = tone_color(16.0, clampd(pc * 0.36, 0.038, 0.068), h);
	out->on_surface_variant = tone_color(
		28.0, clampd(pc * 0.48, 0.050, 0.086), h);
	out->outline = tone_color(52.0, 0.028, h);
	out->outline_variant = tone_color(80.0, 0.026, h);
}

static void rgb_to_hsv(double r, double g, double b, double *h, double *s,
		       double *v)
{
	double mx = r > g ? r : g;
	double mn = r < g ? r : g;
	double d;

	mx = mx > b ? mx : b;
	mn = mn < b ? mn : b;
	d = mx - mn;
	*v = mx;
	*s = mx > 0.0 ? d / mx : 0.0;
	if (d <= 0.0) {
		*h = 0.0;
		return;
	}
	if (mx == r)
		*h = 60.0 * ((g - b) / d);
	else if (mx == g)
		*h = 60.0 * ((b - r) / d + 2.0);
	else
		*h = 60.0 * ((r - g) / d + 4.0);
	if (*h < 0.0)
		*h += 360.0;
}

static void hsv_to_rgb(double h, double s, double v, int out[3])
{
	double sector = h / 60.0;
	int i = (int)sector;
	double f = sector - i;
	double p = v * (1.0 - s);
	double q = v * (1.0 - s * f);
	double t = v * (1.0 - s * (1.0 - f));
	double r, g, b;

	if (i < 0)
		i = 0;
	if (i > 5)
		i = 5;
	switch (i) {
	case 0: r = v; g = t; b = p; break;
	case 1: r = q; g = v; b = p; break;
	case 2: r = p; g = v; b = t; break;
	case 3: r = p; g = q; b = v; break;
	case 4: r = t; g = p; b = v; break;
	default: r = v; g = p; b = q; break;
	}
	out[0] = (int)(r * 255.0 + 0.5);
	out[1] = (int)(g * 255.0 + 0.5);
	out[2] = (int)(b * 255.0 + 0.5);
}

bool monet_extract_palette_from_image(const char *path, int out[3][3])
{
	GdkPixbuf *pb;
	double acc[HUE_BINS][4];
	const guchar *px;
	int w, h, stride, nch, x, y;
	int best = -1;
	int i;
	double hue, sat, val;

	if (!path || !*path)
		return false;
	pb = gdk_pixbuf_new_from_file_at_scale(path, SAMPLE_SIZE, SAMPLE_SIZE,
					       TRUE, NULL);
	if (!pb)
		return false;

	memset(acc, 0, sizeof(acc));
	w = gdk_pixbuf_get_width(pb);
	h = gdk_pixbuf_get_height(pb);
	stride = gdk_pixbuf_get_rowstride(pb);
	nch = gdk_pixbuf_get_n_channels(pb);
	px = gdk_pixbuf_get_pixels(pb);
	if (w <= 0 || h <= 0 || nch < 3 ||
	    gdk_pixbuf_get_bits_per_sample(pb) != 8) {
		g_object_unref(pb);
		return false;
	}

	for (y = 0; y < h; ++y) {
		for (x = 0; x < w; ++x) {
			const guchar *p = px + y * stride + x * nch;
			double r = p[0] / 255.0;
			double g = p[1] / 255.0;
			double b = p[2] / 255.0;
			double hh, ss, vv, wgt;
			int k;

			rgb_to_hsv(r, g, b, &hh, &ss, &vv);
			if (ss < MIN_SAT || vv < MIN_VAL)
				continue;
			wgt = ss * vv;
			k = (int)(hh / 30.0);
			if (k >= HUE_BINS)
				k = HUE_BINS - 1;
			acc[k][0] += r * wgt;
			acc[k][1] += g * wgt;
			acc[k][2] += b * wgt;
			acc[k][3] += wgt;
		}
	}
	g_object_unref(pb);

	for (i = 0; i < HUE_BINS; ++i) {
		if (acc[i][3] > 0.0 && (best < 0 || acc[i][3] > acc[best][3]))
			best = i;
	}
	if (best < 0)
		return false;

	rgb_to_hsv(acc[best][0] / acc[best][3], acc[best][1] / acc[best][3],
		   acc[best][2] / acc[best][3], &hue, &sat, &val);
	if (sat < 0.50)
		sat = 0.50;
	if (val < 0.55)
		val = 0.55;
	if (val > 0.92)
		val = 0.92;
	for (i = 0; i < 3; ++i) {
		double hi = fmod(hue + 120.0 * i, 360.0);

		hsv_to_rgb(hi, sat, val, out[i]);
	}
	return true;
}
