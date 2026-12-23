/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.MusicNote
import androidx.compose.material3.Icon
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import coil.compose.AsyncImage
import dev.lumigtk.app.theme.MonetPalette
import java.io.File
import kotlin.math.PI
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.sin

/**
 * 全屏播放页核心视觉组件：
 * - 中央大圆形歌曲封面（点击直接更换封面，支持可选黑胶缓慢旋转，暂停时平滑停住）；
 * - 外圈 Material Design 3 Expressive 极坐标动态波浪进度环（可切换极简圆环）；
 * - 支持手指沿外圈圆环直接拖拽调节播放进度。
 */
@Composable
fun PolarWavyCoverRing(
        coverPath: String,
        fraction: Float,
        isPlaying: Boolean,
        wavyEnabled: Boolean,
        vinylSpin: Boolean,
        pal: MonetPalette,
        ringSize: Dp,
        onCoverClick: () -> Unit,
        onRingDragStart: () -> Unit,
        onRingDragFraction: (Float) -> Unit,
        onRingSeekCommit: (Float) -> Unit,
        modifier: Modifier = Modifier,
) {
        var dragging by remember { mutableStateOf(false) }
        var dragFrac by remember { mutableFloatStateOf(fraction) }
        var spinDeg by remember { mutableFloatStateOf(0f) }
        val latestStart by rememberUpdatedState(onRingDragStart)
        val latestFrac by rememberUpdatedState(onRingDragFraction)
        val latestCommit by rememberUpdatedState(onRingSeekCommit)

        // 帧率无关唱片旋转（暂停时平滑停在当前角度，不跳变回零）
        LaunchedEffect(isPlaying, vinylSpin) {
                if (!isPlaying || !vinylSpin) {
                        return@LaunchedEffect
                }
                var lastNs = withFrameNanos { it }
                while (true) {
                        val now = withFrameNanos { it }
                        val dt = ((now - lastNs) / 1e9f).coerceIn(0f, 0.05f)
                        lastNs = now
                        spinDeg = (spinDeg + dt * 15f) % 360f
                }
        }

        val waveAmp by animateFloatAsState(
                targetValue = if (isPlaying && wavyEnabled) 5.5f else 0f,
                animationSpec = tween(durationMillis = 280),
                label = "polarWaveAmp",
        )
        val phase = rememberPolarWavePhase(isPlaying && wavyEnabled)
        val shownFrac = (if (dragging) dragFrac else fraction).coerceIn(0f, 1f)
        val coverSize = ringSize - 38.dp

        Box(
                contentAlignment = Alignment.Center,
                modifier = modifier
                        .size(ringSize)
                        .pointerInput(ringSize) {
                                detectDragGestures(
                                        onDragStart = { pt ->
                                                val f = ringAngleFraction(
                                                        pt,
                                                        size.width.toFloat(),
                                                        size.height.toFloat(),
                                                ) ?: return@detectDragGestures
                                                dragging = true
                                                dragFrac = f
                                                latestStart()
                                                latestFrac(f)
                                        },
                                        onDrag = { ch, _ ->
                                                if (!dragging) {
                                                        return@detectDragGestures
                                                }
                                                ch.consume()
                                                val f = rawAngleFraction(
                                                        ch.position,
                                                        size.width.toFloat(),
                                                        size.height.toFloat(),
                                                )
                                                dragFrac = f
                                                latestFrac(f)
                                        },
                                        onDragEnd = {
                                                if (!dragging) {
                                                        return@detectDragGestures
                                                }
                                                val target = dragFrac
                                                dragging = false
                                                latestCommit(target)
                                        },
                                        onDragCancel = {
                                                if (!dragging) {
                                                        return@detectDragGestures
                                                }
                                                val target = dragFrac
                                                dragging = false
                                                latestCommit(target)
                                        },
                                )
                        },
        ) {
                Canvas(modifier = Modifier.fillMaxSize()) {
                        drawPolarRing(
                                frac = shownFrac,
                                waveAmpDp = waveAmp,
                                phase = phase,
                                activeColor = pal.primary,
                                trackColor = pal.onSurface.copy(alpha = 0.22f),
                                handleFill = pal.surfaceContainer,
                        )
                }

                // 中央大圆形歌曲封面（点击直接更换并持久化记录）
                Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                                .size(coverSize)
                                .graphicsLayer {
                                        rotationZ = if (vinylSpin) spinDeg else 0f
                                }
                                .clip(CircleShape)
                                .background(pal.primaryContainer)
                                .clickable(onClick = onCoverClick),
                ) {
                        if (coverPath.isNotEmpty() && File(coverPath).isFile) {
                                AsyncImage(
                                        model = File(coverPath),
                                        contentDescription = "点击更换歌曲封面",
                                        contentScale = ContentScale.Crop,
                                        modifier = Modifier.fillMaxSize(),
                                )
                        } else {
                                Icon(
                                        imageVector = Icons.Rounded.MusicNote,
                                        contentDescription = "点击设置歌曲封面",
                                        tint = pal.onPrimaryContainer,
                                        modifier = Modifier.size(coverSize * 0.38f),
                                )
                        }
                }
        }
}

@Composable
private fun rememberPolarWavePhase(active: Boolean): Float {
        if (!active) {
                return 0f
        }
        val inf = rememberInfiniteTransition(label = "polarPhase")
        val spec = infiniteRepeatable<Float>(
                animation = tween(durationMillis = 2200, easing = LinearEasing),
                repeatMode = RepeatMode.Restart,
        )
        val v by inf.animateFloat(
                initialValue = 0f,
                targetValue = (2.0 * PI).toFloat(),
                animationSpec = spec,
                label = "polarPhaseVal",
        )
        return v
}

private fun ringAngleFraction(pt: Offset, w: Float, h: Float): Float? {
        val cx = w * 0.5f
        val cy = h * 0.5f
        val dist = hypot(pt.x - cx, pt.y - cy)
        val outerR = minOf(w, h) * 0.5f
        val innerR = outerR * 0.72f
        if (dist < innerR || dist > outerR + 24f) {
                return null
        }
        return rawAngleFraction(pt, w, h)
}

private fun rawAngleFraction(pt: Offset, w: Float, h: Float): Float {
        val cx = w * 0.5f
        val cy = h * 0.5f
        val ang = atan2((pt.y - cy).toDouble(), (pt.x - cx).toDouble())
        var norm = ang + PI / 2.0
        if (norm < 0.0) {
                norm += 2.0 * PI
        }
        return (norm / (2.0 * PI)).toFloat().coerceIn(0f, 1f)
}

private fun DrawScope.drawPolarRing(
        frac: Float,
        waveAmpDp: Float,
        phase: Float,
        activeColor: Color,
        trackColor: Color,
        handleFill: Color,
) {
        val cx = size.width * 0.5f
        val cy = size.height * 0.5f
        val strokePx = 4.2.dp.toPx()
        val ampPx = waveAmpDp.dp.toPx()
        val baseR = minOf(cx, cy) - strokePx - 7.dp.toPx()

        if (frac <= 0.002f) {
                drawCircle(
                        color = trackColor,
                        radius = baseR,
                        center = Offset(cx, cy),
                        style = Stroke(width = strokePx),
                )
                return
        }

        // 未播放段轨道：仅绘制剩余未走过的弧段，已走过的波浪段不再显示普通圆环底线
        val sweepDeg = frac * 360f
        val gapDeg = ((9.5.dp.toPx() / baseR.coerceAtLeast(1f)) *
                (180f / PI.toFloat())).coerceIn(3f, 12f)
        val remainSweep = 360f - sweepDeg - gapDeg * 2f
        if (frac < 0.998f && remainSweep > 0.5f) {
                val arcSize = Size(baseR * 2f, baseR * 2f)
                val arcTopLeft = Offset(cx - baseR, cy - baseR)
                drawArc(
                        color = trackColor,
                        startAngle = -90f + sweepDeg + gapDeg,
                        sweepAngle = remainSweep,
                        useCenter = false,
                        topLeft = arcTopLeft,
                        size = arcSize,
                        style = Stroke(
                                width = strokePx,
                                cap = StrokeCap.Round,
                        ),
                )
        }

        // 极坐标波浪进度弧（12 点钟方向起顺时针生长）
        val sweepRad = (frac * 2.0 * PI).toFloat()
        val steps = (frac * 180f).toInt().coerceIn(16, 180)
        val waveFreq = 12f
        val path = Path()
        var endX = cx
        var endY = cy - baseR
        for (i in 0..steps) {
                val t = i.toFloat() / steps.toFloat()
                val theta = -PI.toFloat() * 0.5f + t * sweepRad
                // 端点平滑衰减，让波浪起止自然贴合圆环
                val edgeFade = sin(t * PI.toFloat()).coerceIn(0f, 1f)
                val r = baseR + ampPx * edgeFade *
                        sin(t * sweepRad * waveFreq - phase)
                val x = cx + r * cos(theta)
                val y = cy + r * sin(theta)
                if (i == 0) {
                        path.moveTo(x, y)
                } else {
                        path.lineTo(x, y)
                }
                endX = x
                endY = y
        }
        drawPath(
                path = path,
                color = activeColor,
                style = Stroke(
                        width = strokePx,
                        cap = StrokeCap.Round,
                        join = StrokeJoin.Round,
                ),
        )

        // 末端发光圆点手柄
        val dotR = 5.5.dp.toPx()
        drawCircle(
                color = handleFill,
                radius = dotR,
                center = Offset(endX, endY),
        )
        drawCircle(
                color = activeColor,
                radius = dotR,
                center = Offset(endX, endY),
                style = Stroke(width = 2.6.dp.toPx()),
        )
}
