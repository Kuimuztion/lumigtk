/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.text.Layout
import android.text.StaticLayout
import android.text.TextPaint
import androidx.compose.ui.graphics.toArgb
import dev.lumigtk.app.theme.MonetPalette
import java.io.File

/**
 * Android 原生离线 Material Design 3 莫奈配色高清海报生成器（1080×1440 PNG）：
 * - 歌词分享卡片：圆形封面 + 标题 + 精选歌词 + M3 渐变底图
 * - 本地听歌足迹海报：总播放次数/时长 + Top 6 常听曲目排行
 */
object PosterGenerator {
        private const val POSTER_W = 1080
        private const val POSTER_H = 1440

        private fun mixArgb(a: Int, b: Int, t: Float): Int {
                val ar = (a shr 16) and 0xFF
                val ag = (a shr 8) and 0xFF
                val ab = a and 0xFF
                val br = (b shr 16) and 0xFF
                val bg = (b shr 8) and 0xFF
                val bb = b and 0xFF
                val r = (ar + (br - ar) * t).toInt().coerceIn(0, 255)
                val g = (ag + (bg - ag) * t).toInt().coerceIn(0, 255)
                val bl = (ab + (bb - ab) * t).toInt().coerceIn(0, 255)
                return (0xFF shl 24) or (r shl 16) or (g shl 8) or bl
        }

        private fun drawBackdrop(canvas: Canvas, pal: MonetPalette) {
                val surf = pal.surface.toArgb()
                val pCont = pal.primaryContainer.toArgb()
                val surfHi = pal.surfaceHigh.toArgb()
                val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                        shader = LinearGradient(
                                0f, 0f, POSTER_W.toFloat(), POSTER_H.toFloat(),
                                intArrayOf(
                                        mixArgb(surf, pCont, 0.55f),
                                        surf,
                                        mixArgb(surfHi, pCont, 0.35f),
                                ),
                                floatArrayOf(0f, 0.52f, 1f),
                                Shader.TileMode.CLAMP,
                        )
                }
                canvas.drawRect(0f, 0f, POSTER_W.toFloat(), POSTER_H.toFloat(), bgPaint)

                val cardPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                        color = (pal.surfaceContainer.toArgb() and 0x00FFFFFF) or (0xDC shl 24)
                }
                canvas.drawRoundRect(
                        RectF(56f, 56f, POSTER_W - 56f, POSTER_H - 56f),
                        44f, 44f, cardPaint,
                )
        }

        private fun drawStaticText(
                canvas: Canvas,
                text: String,
                x: Float,
                y: Float,
                width: Int,
                textSizePx: Float,
                colorArgb: Int,
                bold: Boolean,
                align: Layout.Alignment,
        ) {
                if (text.isBlank()) return
                val tp = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
                        textSize = textSizePx
                        color = colorArgb
                        typeface = if (bold) Typeface.DEFAULT_BOLD else Typeface.DEFAULT
                }
                val layout = StaticLayout.Builder
                        .obtain(text, 0, text.length, tp, width.coerceAtLeast(1))
                        .setAlignment(align)
                        .setIncludePad(false)
                        .build()
                canvas.save()
                canvas.translate(x, y)
                layout.draw(canvas)
                canvas.restore()
        }

        private fun saveBitmapPng(context: Context, bmp: Bitmap, fileName: String): File? {
                val dir = File(context.cacheDir, "posters").apply { mkdirs() }
                val safe = TrackLibrary.sanitizeFilename(fileName).ifEmpty { "poster" }
                val dst = File(dir, "$safe.png")
                val tmp = File(dir, "$safe.png.tmp")
                val ok = runCatching {
                        tmp.outputStream().use { out ->
                                bmp.compress(Bitmap.CompressFormat.PNG, 100, out)
                        }
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                        dst.isFile && dst.length() > 0L
                }.getOrDefault(false)
                if (!ok) {
                        tmp.delete()
                        return null
                }
                return dst
        }

        fun generateLyricsCard(
                context: Context,
                title: String,
                coverPath: String,
                lines: List<String>,
                pal: MonetPalette,
        ): File? {
                val bmp = Bitmap.createBitmap(POSTER_W, POSTER_H, Bitmap.Config.ARGB_8888)
                try {
                        val canvas = Canvas(bmp)
                        drawBackdrop(canvas, pal)

                        // 顶部圆形封面
                        val cx = 540f
                        val cy = 330f
                        val radius = 196f
                        val discPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                                color = pal.primaryContainer.toArgb()
                        }
                        canvas.drawCircle(cx, cy, radius, discPaint)

                        if (coverPath.isNotEmpty() && File(coverPath).isFile) {
                                val cov = runCatching {
                                        val opts = BitmapFactory.Options().apply {
                                                inJustDecodeBounds = true
                                        }
                                        BitmapFactory.decodeFile(coverPath, opts)
                                        var sample = 1
                                        while (opts.outWidth / sample > 512 ||
                                                opts.outHeight / sample > 512
                                        ) {
                                                sample *= 2
                                        }
                                        BitmapFactory.decodeFile(
                                                coverPath,
                                                BitmapFactory.Options().apply {
                                                        inSampleSize = sample
                                                },
                                        )
                                }.getOrNull()
                                if (cov != null) {
                                        try {
                                                val clipPath = Path().apply {
                                                        addCircle(cx, cy, radius, Path.Direction.CW)
                                                }
                                                canvas.save()
                                                canvas.clipPath(clipPath)
                                                val sc = (radius * 2f) /
                                                        minOf(cov.width, cov.height).coerceAtLeast(1)
                                                val dw = cov.width * sc
                                                val dh = cov.height * sc
                                                val dst = RectF(
                                                        cx - dw * 0.5f,
                                                        cy - dh * 0.5f,
                                                        cx + dw * 0.5f,
                                                        cy + dh * 0.5f,
                                                )
                                                canvas.drawBitmap(
                                                        cov,
                                                        null,
                                                        dst,
                                                        Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG),
                                                )
                                                canvas.restore()
                                        } finally {
                                                cov.recycle()
                                        }
                                }
                        }

                        val ringPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                                style = Paint.Style.STROKE
                                strokeWidth = 6f
                                color = pal.primary.toArgb()
                        }
                        canvas.drawCircle(cx, cy, radius, ringPaint)

                        drawStaticText(
                                canvas,
                                title.ifBlank { "LumiGTK" },
                                104f,
                                562f,
                                872,
                                44f,
                                pal.onSurface.toArgb(),
                                true,
                                Layout.Alignment.ALIGN_CENTER,
                        )

                        var y = 690f
                        lines.filter { it.isNotBlank() }.take(5).forEachIndexed { idx, line ->
                                drawStaticText(
                                        canvas,
                                        line,
                                        128f,
                                        y,
                                        824,
                                        38f,
                                        if (idx == 0) pal.primary.toArgb()
                                        else pal.onSurfaceVariant.toArgb(),
                                        idx == 0,
                                        Layout.Alignment.ALIGN_NORMAL,
                                )
                                y += 112f
                        }

                        drawStaticText(
                                canvas,
                                "LumiGTK · Material Design 3 离线歌词卡片",
                                100f,
                                1304f,
                                880,
                                24f,
                                pal.onSurfaceVariant.toArgb(),
                                false,
                                Layout.Alignment.ALIGN_CENTER,
                        )

                        return saveBitmapPng(
                                context,
                                bmp,
                                "${title.take(32)}-lyrics-${System.currentTimeMillis() / 1000L}",
                        )
                } finally {
                        bmp.recycle()
                }
        }

        fun generateStatsPoster(
                context: Context,
                summary: ListeningStatsSummary,
                pal: MonetPalette,
        ): File? {
                val bmp = Bitmap.createBitmap(POSTER_W, POSTER_H, Bitmap.Config.ARGB_8888)
                try {
                        val canvas = Canvas(bmp)
                        drawBackdrop(canvas, pal)

                        drawStaticText(
                                canvas,
                                "LumiGTK 听歌足迹海报",
                                120f,
                                130f,
                                840,
                                52f,
                                pal.primary.toArgb(),
                                true,
                                Layout.Alignment.ALIGN_NORMAL,
                        )

                        val mins = summary.totalListenSec / 60L
                        drawStaticText(
                                canvas,
                                "累计播放  ${summary.totalPlays} 次\n" +
                                        "累计聆听  $mins 分钟\n" +
                                        "常听曲目  ${summary.trackedSongs} 首",
                                120f,
                                250f,
                                840,
                                40f,
                                pal.onSurface.toArgb(),
                                true,
                                Layout.Alignment.ALIGN_NORMAL,
                        )

                        var y = 510f
                        summary.topTracks.take(6).forEachIndexed { idx, st ->
                                val title = st.fileName.substringBeforeLast('.')
                                val m = st.listenSec / 60L
                                drawStaticText(
                                        canvas,
                                        "#${idx + 1}  $title  ·  ${st.playCount} 次 ($m 分钟)",
                                        120f,
                                        y,
                                        840,
                                        30f,
                                        if (idx == 0) pal.primary.toArgb()
                                        else pal.onSurface.toArgb(),
                                        idx == 0,
                                        Layout.Alignment.ALIGN_NORMAL,
                                )
                                y += 110f
                        }

                        drawStaticText(
                                canvas,
                                "纯本地零云端统计 · Generated by LumiGTK",
                                100f,
                                1304f,
                                880,
                                24f,
                                pal.onSurfaceVariant.toArgb(),
                                false,
                                Layout.Alignment.ALIGN_CENTER,
                        )

                        return saveBitmapPng(
                                context,
                                bmp,
                                "LumiGTK-stats-${System.currentTimeMillis() / 1000L}",
                        )
                } finally {
                        bmp.recycle()
                }
        }
}
