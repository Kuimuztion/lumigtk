/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.theme

import android.graphics.Bitmap
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.ui.graphics.Color
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.RgbColor
import kotlin.math.PI
import kotlin.math.atan2
import kotlin.math.cbrt
import kotlin.math.cos
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.sin
import kotlin.math.sqrt

/**
 * Material Design 3 完整色调色板（含半透明表面层）。
 */
data class MonetPalette(
        val primary: Color,
        val onPrimary: Color,
        val primaryContainer: Color,
        val onPrimaryContainer: Color,
        val secondaryContainer: Color,
        val onSecondaryContainer: Color,
        val tertiary: Color,
        val tertiaryContainer: Color,
        val onTertiaryContainer: Color,
        val error: Color,
        val onError: Color,
        val surface: Color,
        val surfaceLowest: Color,
        val surfaceLow: Color,
        val surfaceContainer: Color,
        val surfaceHigh: Color,
        val surfaceHighest: Color,
        val onSurface: Color,
        val onSurfaceVariant: Color,
        val outline: Color,
        val outlineVariant: Color,
        val panelTitlebar: Color,
        val panelList: Color,
        val panelBottom: Color,
        val menuBg: Color,
        val scrim: Color,
) {
        /**
         * O(1) 快速刷新半透明面板层透明度，避免拖动滑块时重算 OKLCH 色板。
         */
        fun withPanelAlpha(rawAlpha: Float): MonetPalette {
                val a = rawAlpha.coerceIn(0.3f, 1.0f)
                val botA = if (a < 0.92f) a + 0.06f else a
                val menuA = if (a < 0.96f) 0.96f else a
                return copy(
                        panelTitlebar = surfaceContainer.copy(alpha = a),
                        panelList = surfaceLow.copy(alpha = a),
                        panelBottom = surfaceHigh.copy(alpha = botA),
                        menuBg = surfaceHigh.copy(alpha = menuA),
                )
        }

        /**
         * 映射为 Jetpack Compose Material3 ColorScheme。
         */
        fun toColorScheme(dark: Boolean): ColorScheme {
                if (dark) {
                        return darkColorScheme(
                                primary = primary,
                                onPrimary = onPrimary,
                                primaryContainer = primaryContainer,
                                onPrimaryContainer = onPrimaryContainer,
                                secondary = primary,
                                onSecondary = onPrimary,
                                secondaryContainer = secondaryContainer,
                                onSecondaryContainer = onSecondaryContainer,
                                tertiary = tertiary,
                                tertiaryContainer = tertiaryContainer,
                                onTertiaryContainer = onTertiaryContainer,
                                error = error,
                                onError = onError,
                                background = surface,
                                onBackground = onSurface,
                                surface = surface,
                                onSurface = onSurface,
                                surfaceVariant = surfaceHighest,
                                onSurfaceVariant = onSurfaceVariant,
                                surfaceContainerLowest = surfaceLowest,
                                surfaceContainerLow = surfaceLow,
                                surfaceContainer = surfaceContainer,
                                surfaceContainerHigh = surfaceHigh,
                                surfaceContainerHighest = surfaceHighest,
                                outline = outline,
                                outlineVariant = outlineVariant,
                                scrim = scrim,
                        )
                }
                return lightColorScheme(
                        primary = primary,
                        onPrimary = onPrimary,
                        primaryContainer = primaryContainer,
                        onPrimaryContainer = onPrimaryContainer,
                        secondary = primary,
                        onSecondary = onPrimary,
                        secondaryContainer = secondaryContainer,
                        onSecondaryContainer = onSecondaryContainer,
                        tertiary = tertiary,
                        tertiaryContainer = tertiaryContainer,
                        onTertiaryContainer = onTertiaryContainer,
                        error = error,
                        onError = onError,
                        background = surface,
                        onBackground = onSurface,
                        surface = surface,
                        onSurface = onSurface,
                        surfaceVariant = surfaceHighest,
                        onSurfaceVariant = onSurfaceVariant,
                        surfaceContainerLowest = surfaceLowest,
                        surfaceContainerLow = surfaceLow,
                        surfaceContainer = surfaceContainer,
                        surfaceContainerHigh = surfaceHigh,
                        surfaceContainerHighest = surfaceHighest,
                        outline = outline,
                        outlineVariant = outlineVariant,
                        scrim = scrim,
                )
        }
}

/**
 * Material Design 3 OKLCH Monet 动态配色引擎与壁纸主色提取器。
 * 数学推导与 Windows 版 win_monet.c / win_settings.c 保持 1:1 一致。
 */
object MonetEngine {
        private const val DEG2RAD = PI / 180.0
        private const val RAD2DEG = 180.0 / PI
        private const val HUE_BINS = 12
        private const val MIN_SAT = 0.25
        private const val MIN_VAL = 0.20

        /** 5 个精选 Monet 预设种子色（与 Windows 版完全一致） */
        val presets: List<RgbColor> = listOf(
                RgbColor(27, 110, 243),
                RgbColor(56, 106, 32),
                RgbColor(103, 80, 164),
                RgbColor(152, 71, 22),
                RgbColor(0, 106, 106),
        )

        private data class Oklch(val l: Double, val c: Double, val h: Double)

        private fun clamp(v: Double, lo: Double, hi: Double): Double {
                return max(lo, min(hi, v))
        }

        private fun srgbToLin(c: Double): Double {
                return if (c <= 0.04045) {
                        c / 12.92
                } else {
                        ((c + 0.055) / 1.055).pow(2.4)
                }
        }

        private fun linToSrgb(c: Double): Double {
                val x = clamp(c, 0.0, 1.0)
                return if (x <= 0.0031308) {
                        12.92 * x
                } else {
                        1.055 * x.pow(1.0 / 2.4) - 0.055
                }
        }

        private fun rgbToOklch(rgb: RgbColor): Oklch {
                val r = srgbToLin(clamp(rgb.r / 255.0, 0.0, 1.0))
                val g = srgbToLin(clamp(rgb.g / 255.0, 0.0, 1.0))
                val b = srgbToLin(clamp(rgb.b / 255.0, 0.0, 1.0))
                val l = cbrt(
                        0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b,
                )
                val m = cbrt(
                        0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b,
                )
                val s = cbrt(
                        0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b,
                )
                val a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s
                val bv = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s
                val outL = 0.2104542553 * l +
                        0.7936177850 * m -
                        0.0040720468 * s
                val outC = sqrt(a * a + bv * bv)
                var h = atan2(bv, a) * RAD2DEG
                if (h < 0.0) {
                        h += 360.0
                }
                val outH = if (outC < 1e-4) 250.0 else h
                return Oklch(outL, outC, outH)
        }

        private fun oklchToLin(
                lVal: Double,
                cVal: Double,
                hVal: Double,
        ): DoubleArray {
                val rad = hVal * DEG2RAD
                val a = cVal * cos(rad)
                val b = cVal * sin(rad)
                val l1 = lVal + 0.3963377774 * a + 0.2158037573 * b
                val m1 = lVal - 0.1055613458 * a - 0.0638541728 * b
                val s1 = lVal - 0.0894841775 * a - 1.2914855480 * b
                val l = l1 * l1 * l1
                val m = m1 * m1 * m1
                val s = s1 * s1 * s1
                return doubleArrayOf(
                        +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
                        -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
                        -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s,
                )
        }

        private fun inGamut(lin: DoubleArray): Boolean {
                return lin[0] in 0.0..1.0 &&
                        lin[1] in 0.0..1.0 &&
                        lin[2] in 0.0..1.0
        }

        private fun toneColor(
                tone: Double,
                cVal: Double,
                hVal: Double,
                alpha: Float = 1.0f,
        ): Color {
                val lVal = clamp(tone / 100.0, 0.0, 1.0)
                var lin = oklchToLin(lVal, cVal, hVal)
                if (!inGamut(lin)) {
                        var lo = 0.0
                        var hi = cVal
                        // 12 次二分收缩彩度至 sRGB 色域内，保持感知亮度与色相
                        repeat(12) {
                                val mid = (lo + hi) * 0.5
                                lin = oklchToLin(lVal, mid, hVal)
                                if (inGamut(lin)) {
                                        lo = mid
                                } else {
                                        hi = mid
                                }
                        }
                        lin = oklchToLin(lVal, lo, hVal)
                }
                return Color(
                        red = linToSrgb(lin[0]).toFloat(),
                        green = linToSrgb(lin[1]).toFloat(),
                        blue = linToSrgb(lin[2]).toFloat(),
                        alpha = alpha,
                )
        }

        private fun relLuminance(c: Color): Double {
                return 0.2126 * srgbToLin(c.red.toDouble()) +
                        0.7152 * srgbToLin(c.green.toDouble()) +
                        0.0722 * srgbToLin(c.blue.toDouble())
        }

        /**
         * 计算两种颜色间的 WCAG 2.1 对比度。
         */
        fun contrastRatio(fg: Color, bg: Color): Double {
                val l1 = relLuminance(fg)
                val l2 = relLuminance(bg)
                val hi = max(l1, l2)
                val lo = min(l1, l2)
                return (hi + 0.05) / (lo + 0.05)
        }

        /**
         * 计算色块展示色：浅色模式明亮 tone 76，深色模式浓郁 tone 52。
         */
        fun swatchColor(seed: RgbColor, dark: Boolean): Color {
                val ok = rgbToOklch(seed)
                val pc = clamp(ok.c, 0.11, 0.20)
                return toneColor(if (dark) 52.0 else 76.0, pc, ok.h)
        }

        /**
         * 根据应用配置推导完整 Material Design 3 配色板。
         */
        fun computePalette(cfg: LumiSettings): MonetPalette {
                val dark = cfg.darkMode
                val alpha = clamp(cfg.panelAlpha.toDouble(), 0.3, 1.0).toFloat()
                val menuA = if (alpha < 0.96f) 0.96f else alpha
                val ok = rgbToOklch(cfg.seedColor)
                val h = ok.h
                val pC = clamp(ok.c, 0.11, 0.20)
                val sH = (h + 8.0) % 360.0
                val sC = min(pC * 0.36, 0.065)
                val tH = (h + 58.0) % 360.0
                val tC = min(pC * 0.65, 0.13)

                if (dark) {
                        return buildDarkPalette(
                                h, pC, sH, sC, tH, tC, alpha, menuA,
                        )
                }
                return buildLightPalette(h, pC, sH, sC, tH, tC, alpha, menuA)
        }

        private fun buildLightPalette(
                h: Double,
                pC: Double,
                sH: Double,
                sC: Double,
                tH: Double,
                tC: Double,
                alpha: Float,
                menuA: Float,
        ): MonetPalette {
                val sLow = toneColor(96.5, 0.011, h)
                val sCon = toneColor(94.5, 0.011, h)
                val sHi = toneColor(92.5, 0.012, h)
                val botA = if (alpha < 0.92f) alpha + 0.06f else alpha
                var priTone = 44.0
                val onPri = toneColor(100.0, 0.0, h)
                var pri = toneColor(priTone, pC, h)
                // 同时确保按钮白字与浅色背景上的强调文本/歌词均具备高对比度
                while ((contrastRatio(onPri, pri) < 4.7 ||
                                contrastRatio(pri, sHi) < 4.7) &&
                        priTone > 30.0
                ) {
                        priTone -= 2.0
                        pri = toneColor(priTone, pC, h)
                }
                val fgC = clamp(pC * 0.36, 0.038, 0.068)
                val subC = clamp(pC * 0.48, 0.050, 0.086)

                return MonetPalette(
                        primary = pri,
                        onPrimary = onPri,
                        primaryContainer = toneColor(91.0, pC * 0.55, h),
                        onPrimaryContainer = toneColor(20.0, pC, h),
                        secondaryContainer = toneColor(90.0, sC, sH),
                        onSecondaryContainer = toneColor(20.0, sC, sH),
                        tertiary = toneColor(44.0, tC, tH),
                        tertiaryContainer = toneColor(91.0, tC * 0.55, tH),
                        onTertiaryContainer = toneColor(20.0, tC, tH),
                        error = toneColor(46.0, 0.175, 27.0),
                        onError = toneColor(100.0, 0.0, 27.0),
                        surface = toneColor(98.5, 0.011, h),
                        surfaceLowest = toneColor(100.0, 0.006, h),
                        surfaceLow = sLow,
                        surfaceContainer = sCon,
                        surfaceHigh = sHi,
                        surfaceHighest = toneColor(90.5, 0.013, h),
                        // 浅色表面配深色同色系字符（如浅绿底配深森林绿字）
                        onSurface = toneColor(16.0, fgC, h),
                        onSurfaceVariant = toneColor(28.0, subC, h),
                        outline = toneColor(52.0, 0.028, h),
                        outlineVariant = toneColor(80.0, 0.026, h),
                        panelTitlebar = sCon.copy(alpha = alpha),
                        panelList = sLow.copy(alpha = alpha),
                        panelBottom = sHi.copy(alpha = botA),
                        menuBg = sHi.copy(alpha = menuA),
                        scrim = Color(0f, 0f, 0f, 0.18f),
                )
        }

        private fun buildDarkPalette(
                h: Double,
                pC: Double,
                sH: Double,
                sC: Double,
                tH: Double,
                tC: Double,
                alpha: Float,
                menuA: Float,
        ): MonetPalette {
                val sLow = toneColor(18.0, 0.015, h)
                val sCon = toneColor(21.0, 0.016, h)
                val sHi = toneColor(24.5, 0.017, h)
                val botA = if (alpha < 0.92f) alpha + 0.06f else alpha
                val fgC = clamp(pC * 0.30, 0.032, 0.058)
                val subC = clamp(pC * 0.45, 0.048, 0.082)

                return MonetPalette(
                        primary = toneColor(84.0, pC, h),
                        onPrimary = toneColor(18.0, pC, h),
                        primaryContainer = toneColor(33.0, pC * 0.72, h),
                        onPrimaryContainer = toneColor(94.0, pC * 0.45, h),
                        secondaryContainer = toneColor(34.0, sC, sH),
                        onSecondaryContainer = toneColor(93.0, sC * 0.6, sH),
                        tertiary = toneColor(84.0, tC, tH),
                        tertiaryContainer = toneColor(34.0, tC * 0.70, tH),
                        onTertiaryContainer = toneColor(94.0, tC * 0.45, tH),
                        error = toneColor(82.0, 0.145, 27.0),
                        onError = toneColor(18.0, 0.120, 27.0),
                        surface = toneColor(15.0, 0.015, h),
                        surfaceLowest = toneColor(11.0, 0.014, h),
                        surfaceLow = sLow,
                        surfaceContainer = sCon,
                        surfaceHigh = sHi,
                        surfaceHighest = toneColor(28.5, 0.018, h),
                        // 深色表面配明亮浅色同色系字符（如深绿底配亮浅薄荷绿字）
                        onSurface = toneColor(95.0, fgC, h),
                        onSurfaceVariant = toneColor(88.0, subC, h),
                        outline = toneColor(64.0, 0.028, h),
                        outlineVariant = toneColor(38.0, 0.026, h),
                        panelTitlebar = sCon.copy(alpha = alpha),
                        panelList = sLow.copy(alpha = alpha),
                        panelBottom = sHi.copy(alpha = botA),
                        menuBg = sHi.copy(alpha = menuA),
                        scrim = Color(0f, 0f, 0f, 0.38f),
                )
        }

        /**
         * 从壁纸位图提取高饱和主色种子（12 色相区间加权，与 Windows 版一致）。
         */
        fun extractSeedFromBitmap(bmp: Bitmap): RgbColor? {
                val scaled = Bitmap.createScaledBitmap(bmp, 64, 64, true)
                val acc = Array(HUE_BINS) { DoubleArray(4) }
                val pixels = IntArray(64 * 64)
                scaled.getPixels(pixels, 0, 64, 0, 0, 64, 64)
                if (scaled !== bmp) {
                        scaled.recycle()
                }
                for (px in pixels) {
                        val r = ((px shr 16) and 0xFF) / 255.0
                        val g = ((px shr 8) and 0xFF) / 255.0
                        val b = (px and 0xFF) / 255.0
                        val hi = max(r, max(g, b))
                        val lo = min(r, min(g, b))
                        val d = hi - lo
                        val sat = if (hi > 1e-6) d / hi else 0.0
                        if (sat < MIN_SAT || hi < MIN_VAL || d < 1e-6) {
                                continue
                        }
                        var hue = when (hi) {
                                r -> ((g - b) / d) % 6.0
                                g -> ((b - r) / d) + 2.0
                                else -> ((r - g) / d) + 4.0
                        } * 60.0
                        if (hue < 0.0) {
                                hue += 360.0
                        }
                        val bin = (hue / 30.0).toInt()
                                .coerceIn(0, HUE_BINS - 1)
                        val wgt = sat * hi
                        acc[bin][0] += r * wgt
                        acc[bin][1] += g * wgt
                        acc[bin][2] += b * wgt
                        acc[bin][3] += wgt
                }
                var best = -1
                for (i in 0 until HUE_BINS) {
                        if (acc[i][3] > 0.0 &&
                                (best < 0 || acc[i][3] > acc[best][3])
                        ) {
                                best = i
                        }
                }
                if (best < 0) {
                        return null
                }
                val w = acc[best][3]
                return RgbColor(
                        r = (acc[best][0] / w * 255.0).roundToInt()
                                .coerceIn(0, 255),
                        g = (acc[best][1] / w * 255.0).roundToInt()
                                .coerceIn(0, 255),
                        b = (acc[best][2] / w * 255.0).roundToInt()
                                .coerceIn(0, 255),
                )
        }
}
