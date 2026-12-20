/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.theme.MonetEngine
import dev.lumigtk.app.theme.MonetPalette
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * M3 自定义主题色盘对话框：
 * 提供 2D 饱和度/明度色板 + 360° 彩虹色相滑条 + Hex 输入 + OKLCH 预览。
 */
@Composable
fun CustomColorPickerDialog(
        initialColor: RgbColor,
        darkMode: Boolean,
        pal: MonetPalette,
        onConfirm: (RgbColor) -> Unit,
        onDismiss: () -> Unit,
) {
        val initHsv = remember(initialColor) { rgbToHsv(initialColor) }
        var hue by remember { mutableFloatStateOf(initHsv[0]) }
        var sat by remember { mutableFloatStateOf(initHsv[1]) }
        var value by remember { mutableFloatStateOf(initHsv[2]) }
        var hexInput by remember { mutableStateOf(rgbToHex(initialColor)) }

        val pickedRgb = hsvToRgb(hue, sat, value)
        val previewPal = remember(pickedRgb, darkMode) {
                MonetEngine.computePalette(
                        LumiSettings(
                                darkMode = darkMode,
                                seedColor = pickedRgb,
                        ),
                )
        }

        fun syncHex() {
                hexInput = rgbToHex(hsvToRgb(hue, sat, value))
        }

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                shape = RoundedCornerShape(24.dp),
                title = {
                        Text(
                                text = "自定义主题色盘",
                                fontWeight = FontWeight.SemiBold,
                        )
                },
                text = {
                        Column(
                                verticalArrangement = Arrangement.spacedBy(14.dp),
                        ) {
                                SatValColorBoard(
                                        hue = hue,
                                        sat = sat,
                                        value = value,
                                        onChange = { s, v ->
                                                sat = s
                                                value = v
                                                syncHex()
                                        },
                                )
                                HueSpectrumBar(
                                        hue = hue,
                                        onChange = { h ->
                                                hue = h
                                                syncHex()
                                        },
                                )
                                ColorPreviewRow(
                                        picked = pickedRgb,
                                        previewPal = previewPal,
                                        hexInput = hexInput,
                                        pal = pal,
                                        onHexChange = { raw ->
                                                hexInput = raw
                                                parseHexColor(raw)?.let { rgb ->
                                                        val h = rgbToHsv(rgb)
                                                        hue = h[0]
                                                        sat = h[1]
                                                        value = h[2]
                                                }
                                        },
                                )
                        }
                },
                dismissButton = {
                        TextButton(
                                onClick = onDismiss,
                                shape = CircleShape,
                        ) {
                                Text("取消", color = pal.onSurfaceVariant)
                        }
                },
                confirmButton = {
                        Button(
                                onClick = { onConfirm(pickedRgb) },
                                shape = CircleShape,
                                colors = ButtonDefaults.buttonColors(
                                        containerColor = previewPal.primary,
                                        contentColor = previewPal.onPrimary,
                                ),
                        ) {
                                Text("应用配色")
                        }
                },
        )
}

@Composable
private fun SatValColorBoard(
        hue: Float,
        sat: Float,
        value: Float,
        onChange: (Float, Float) -> Unit,
) {
        val pureHue = remember(hue) {
                val rgb = hsvToRgb(hue, 1f, 1f)
                Color(rgb.r, rgb.g, rgb.b)
        }
        val shape = RoundedCornerShape(16.dp)

        Canvas(
                modifier = Modifier
                        .fillMaxWidth()
                        .height(176.dp)
                        .clip(shape)
                        .border(
                                BorderStroke(1.dp, Color.White.copy(alpha = 0.2f)),
                                shape,
                        )
                        .pointerInput(Unit) {
                                detectTapGestures { pt ->
                                        val s = (pt.x / size.width)
                                                .coerceIn(0f, 1f)
                                        val v = (1f - pt.y / size.height)
                                                .coerceIn(0f, 1f)
                                        onChange(s, v)
                                }
                        }
                        .pointerInput(Unit) {
                                detectDragGestures { ch, _ ->
                                        ch.consume()
                                        val s = (ch.position.x / size.width)
                                                .coerceIn(0f, 1f)
                                        val v = (1f - ch.position.y /
                                                size.height).coerceIn(0f, 1f)
                                        onChange(s, v)
                                }
                        },
        ) {
                drawRect(
                        brush = Brush.horizontalGradient(
                                listOf(Color.White, pureHue),
                        ),
                )
                drawRect(
                        brush = Brush.verticalGradient(
                                listOf(Color.Transparent, Color.Black),
                        ),
                )
                val cx = (sat * size.width).coerceIn(0f, size.width)
                val cy = ((1f - value) * size.height).coerceIn(0f, size.height)
                drawCircle(
                        color = Color.Black.copy(alpha = 0.45f),
                        radius = 11.dp.toPx(),
                        center = Offset(cx, cy),
                        style = Stroke(width = 3.dp.toPx()),
                )
                drawCircle(
                        color = Color.White,
                        radius = 9.dp.toPx(),
                        center = Offset(cx, cy),
                        style = Stroke(width = 2.5.dp.toPx()),
                )
        }
}

@Composable
private fun HueSpectrumBar(
        hue: Float,
        onChange: (Float) -> Unit,
) {
        val spectrum = remember {
                listOf(
                        Color(0xFFFF0000),
                        Color(0xFFFFFF00),
                        Color(0xFF00FF00),
                        Color(0xFF00FFFF),
                        Color(0xFF0000FF),
                        Color(0xFFFF00FF),
                        Color(0xFFFF0000),
                )
        }
        Canvas(
                modifier = Modifier
                        .fillMaxWidth()
                        .height(28.dp)
                        .clip(CircleShape)
                        .pointerInput(Unit) {
                                detectTapGestures { pt ->
                                        val h = (pt.x / size.width * 360f)
                                                .coerceIn(0f, 360f)
                                        onChange(h)
                                }
                        }
                        .pointerInput(Unit) {
                                detectDragGestures { ch, _ ->
                                        ch.consume()
                                        val h = (ch.position.x / size.width *
                                                360f).coerceIn(0f, 360f)
                                        onChange(h)
                                }
                        },
        ) {
                drawRect(brush = Brush.horizontalGradient(spectrum))
                val cx = (hue / 360f * size.width).coerceIn(
                        10.dp.toPx(),
                        size.width - 10.dp.toPx(),
                )
                drawCircle(
                        color = Color.Black.copy(alpha = 0.45f),
                        radius = 11.dp.toPx(),
                        center = Offset(cx, size.height * 0.5f),
                        style = Stroke(width = 3.dp.toPx()),
                )
                drawCircle(
                        color = Color.White,
                        radius = 9.dp.toPx(),
                        center = Offset(cx, size.height * 0.5f),
                        style = Stroke(width = 2.5.dp.toPx()),
                )
        }
}

@Composable
private fun ColorPreviewRow(
        picked: RgbColor,
        previewPal: MonetPalette,
        hexInput: String,
        pal: MonetPalette,
        onHexChange: (String) -> Unit,
) {
        Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                modifier = Modifier.fillMaxWidth(),
        ) {
                Box(
                        modifier = Modifier
                                .size(44.dp)
                                .clip(CircleShape)
                                .background(
                                        Color(picked.r, picked.g, picked.b),
                                )
                                .border(
                                        2.dp,
                                        previewPal.primary,
                                        CircleShape,
                                ),
                )
                OutlinedTextField(
                        value = hexInput,
                        onValueChange = onHexChange,
                        singleLine = true,
                        label = { Text("HEX 颜色值", fontSize = 12.sp) },
                        textStyle = androidx.compose.ui.text.TextStyle(
                                fontFamily = FontFamily.Monospace,
                                fontSize = 14.sp,
                        ),
                        shape = RoundedCornerShape(14.dp),
                        colors = OutlinedTextFieldDefaults.colors(
                                focusedBorderColor = previewPal.primary,
                                unfocusedBorderColor = pal.outline,
                                focusedTextColor = pal.onSurface,
                                unfocusedTextColor = pal.onSurface,
                                cursorColor = previewPal.primary,
                        ),
                        modifier = Modifier.weight(1f),
                )
        }
}

internal fun rgbToHsv(rgb: RgbColor): FloatArray {
        val r = rgb.r / 255f
        val g = rgb.g / 255f
        val b = rgb.b / 255f
        val hi = max(r, max(g, b))
        val lo = min(r, min(g, b))
        val d = hi - lo
        var h = when {
                d < 1e-5f -> 0f
                hi == r -> ((g - b) / d) % 6f
                hi == g -> ((b - r) / d) + 2f
                else -> ((r - g) / d) + 4f
        } * 60f
        if (h < 0f) {
                h += 360f
        }
        val s = if (hi > 1e-5f) d / hi else 0f
        return floatArrayOf(h, s, hi)
}

internal fun hsvToRgb(h: Float, s: Float, v: Float): RgbColor {
        val hue = ((h % 360f) + 360f) % 360f
        val c = v * s
        val x = c * (1f - abs((hue / 60f) % 2f - 1f))
        val m = v - c
        val (r1, g1, b1) = when {
                hue < 60f -> Triple(c, x, 0f)
                hue < 120f -> Triple(x, c, 0f)
                hue < 180f -> Triple(0f, c, x)
                hue < 240f -> Triple(0f, x, c)
                hue < 300f -> Triple(x, 0f, c)
                else -> Triple(c, 0f, x)
        }
        return RgbColor(
                r = ((r1 + m) * 255f).roundToInt().coerceIn(0, 255),
                g = ((g1 + m) * 255f).roundToInt().coerceIn(0, 255),
                b = ((b1 + m) * 255f).roundToInt().coerceIn(0, 255),
        )
}

internal fun rgbToHex(rgb: RgbColor): String {
        return "#%02X%02X%02X".format(rgb.r, rgb.g, rgb.b)
}

internal fun parseHexColor(raw: String): RgbColor? {
        val clean = raw.trim().removePrefix("#")
        if (clean.length != 6) {
                return null
        }
        val v = clean.toIntOrNull(16) ?: return null
        return RgbColor(
                r = (v shr 16) and 0xFF,
                g = (v shr 8) and 0xFF,
                b = v and 0xFF,
        )
}
