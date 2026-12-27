/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.pow
import kotlin.math.sin

/**
 * Material Design 3 Expressive 波浪媒体进度条：
 * 播放时左侧已播轨道呈流动正弦波，暂停时平滑展平为直线，
 * 带 4dp 竖向胶囊手柄与末端圆点；支持零延迟点按与顺滑拖拽跳转。
 */
@Composable
fun WavyScrubber(
        fraction: Float,
        isPlaying: Boolean,
        enabled: Boolean,
        activeColor: Color,
        inactiveColor: Color,
        onDragStart: () -> Unit,
        onDragFraction: (Float) -> Unit,
        onSeekCommit: (Float) -> Unit,
        onSeekCancel: () -> Unit = {},
        waveformBars: FloatArray? = null,
        abAFraction: Float = -1f,
        abBFraction: Float = -1f,
        abAccentColor: Color = activeColor,
        audioReactive: Boolean = false,
        energy: Float = 0f,
        modifier: Modifier = Modifier,
) {
        var dragging by remember { mutableStateOf(false) }
        var dragFrac by remember { mutableFloatStateOf(fraction) }
        val latestDragStart by rememberUpdatedState(onDragStart)
        val latestDragFrac by rememberUpdatedState(onDragFraction)
        val latestCommit by rememberUpdatedState(onSeekCommit)
        val latestCancel by rememberUpdatedState(onSeekCancel)
        val shownFrac = (if (dragging) dragFrac else fraction).coerceIn(0f, 1f)

        val targetLiveAmp = when {
                !isPlaying -> 0f
                audioReactive -> 0.7f + energy.coerceIn(0f, 1f).pow(1.55f) * 5.6f
                else -> 2.8f
        }
        val liveAmpState = animateFloatAsState(
                targetValue = targetLiveAmp,
                animationSpec = tween(durationMillis = if (audioReactive) 100 else 260),
                label = "waveformLiveAmp",
        )
        val waveAmpState = animateFloatAsState(
                targetValue = if (isPlaying) 2.8f else 0f,
                animationSpec = tween(durationMillis = 260),
                label = "waveAmp",
        )
        val phaseState = remember { mutableFloatStateOf(0f) }
        val wavePath = remember { Path() }

        // 仅在播放时按帧推进相位，且只在 Canvas 绘制阶段读取，零 Composable 重组开销
        LaunchedEffect(isPlaying) {
                if (!isPlaying) {
                        return@LaunchedEffect
                }
                var lastNs = withFrameNanos { it }
                while (true) {
                        val now = withFrameNanos { it }
                        val dt = ((now - lastNs) / 1e9f).coerceIn(0f, 0.05f)
                        lastNs = now
                        phaseState.floatValue = (phaseState.floatValue + dt * 4.2f) %
                                (2.0 * PI).toFloat()
                }
        }

        Canvas(
                modifier = modifier
                        .fillMaxWidth()
                        .height(42.dp)
                        .scrubberPointer(
                                enabled = enabled,
                                onPressStart = { f ->
                                        dragging = true
                                        dragFrac = f
                                        latestDragFrac(f)
                                },
                                onMoveStart = { latestDragStart() },
                                onDrag = { f ->
                                        dragFrac = f
                                        latestDragFrac(f)
                                },
                                onCommit = { target ->
                                        dragging = false
                                        latestCommit(target)
                                },
                                onCancel = {
                                        dragging = false
                                        latestCancel()
                                },
                        ),
        ) {
                if (waveformBars != null && waveformBars.size > 4) {
                        drawWaveformTrack(
                                bars = waveformBars,
                                shownFrac = shownFrac,
                                abAFrac = abAFraction,
                                abBFrac = abBFraction,
                                phase = phaseState.floatValue,
                                liveAmp = liveAmpState.value,
                                activeColor = activeColor,
                                inactiveColor = inactiveColor,
                                abColor = abAccentColor,
                        )
                } else {
                        drawWavyTrack(
                                shownFrac = shownFrac,
                                waveAmpDp = waveAmpState.value,
                                phase = phaseState.floatValue,
                                activeColor = activeColor,
                                inactiveColor = inactiveColor,
                                path = wavePath,
                        )
                }
        }
}

private fun Modifier.scrubberPointer(
        enabled: Boolean,
        onPressStart: (Float) -> Unit,
        onMoveStart: () -> Unit,
        onDrag: (Float) -> Unit,
        onCommit: (Float) -> Unit,
        onCancel: () -> Unit,
): Modifier {
        return pointerInput(enabled) {
                if (!enabled) {
                        return@pointerInput
                }
                val pad = 8.dp.toPx()
                awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        down.consume()
                        val startX = down.position.x
                        var curF = scrubberFrac(startX, size.width, pad)
                        var moved = false
                        var completed = false
                        onPressStart(curF)
                        try {
                                while (true) {
                                        val ev = awaitPointerEvent()
                                        val ch = ev.changes.firstOrNull {
                                                it.id == down.id
                                        } ?: break
                                        if (!ch.pressed) {
                                                ch.consume()
                                                completed = true
                                                break
                                        }
                                        if (!moved &&
                                                abs(ch.position.x - startX) > 4f
                                        ) {
                                                moved = true
                                                onMoveStart()
                                        }
                                        curF = scrubberFrac(
                                                ch.position.x,
                                                size.width,
                                                pad,
                                        )
                                        onDrag(curF)
                                        ch.consume()
                                }
                        } finally {
                                if (completed) {
                                        onCommit(curF)
                                } else {
                                        onCancel()
                                }
                        }
                }
        }
}

private fun scrubberFrac(x: Float, width: Int, pad: Float): Float {
        val span = (width - pad * 2f).coerceAtLeast(1f)
        return ((x - pad) / span).coerceIn(0f, 1f)
}

private fun DrawScope.drawWaveformTrack(
        bars: FloatArray,
        shownFrac: Float,
        abAFrac: Float,
        abBFrac: Float,
        phase: Float,
        liveAmp: Float,
        activeColor: Color,
        inactiveColor: Color,
        abColor: Color,
) {
        val pad = 8.dp.toPx()
        val cy = size.height * 0.5f
        val x0 = pad
        val x1 = size.width - pad
        val span = (x1 - x0).coerceAtLeast(1f)
        val hx = x0 + span * shownFrac
        val count = bars.size
        val step = span / count.toFloat()
        val bw = (step * 0.62f).coerceIn(2.dp.toPx(), 4.5.dp.toPx())
        val maxH = (size.height - 10.dp.toPx()).coerceAtLeast(8.dp.toPx())

        val hasAb = abAFrac >= 0f && abBFrac > abAFrac
        if (hasAb) {
                val ax = x0 + span * abAFrac.coerceIn(0f, 1f)
                val bx = x0 + span * abBFrac.coerceIn(0f, 1f)
                drawRoundRect(
                        color = abColor.copy(alpha = 0.22f),
                        topLeft = Offset(ax, 4.dp.toPx()),
                        size = Size((bx - ax).coerceAtLeast(2f), size.height - 8.dp.toPx()),
                        cornerRadius = CornerRadius(6.dp.toPx(), 6.dp.toPx()),
                )
        }

        for (i in 0 until count) {
                val bf = (i + 0.5f) / count.toFloat()
                var v = bars[i].coerceIn(0.06f, 1f)
                if (liveAmp > 0.05f) {
                        val dist = abs(bf - shownFrac)
                        val prox = exp(-dist * 10.5f)
                        val enN = (liveAmp / 5.5f).coerceIn(0f, 1f)
                        val ripple = 0.5f + 0.5f * sin(phase * 1.6f - i * 0.42f)
                        v = (v * (0.86f + 0.22f * enN * ripple) +
                                prox * (0.14f + 0.30f * enN *
                                        (0.55f + 0.45f * sin(phase * 2.4f + i * 0.7f))))
                                .coerceIn(0.06f, 1.08f)
                }
                val bh = (maxH * (0.12f + 0.88f * v)).coerceAtMost(size.height - 2.dp.toPx())
                val bx = x0 + i * step + (step - bw) * 0.5f
                val inAb = hasAb && bf in abAFrac..abBFrac
                val col = when {
                        bf <= shownFrac -> activeColor
                        inAb -> abColor.copy(alpha = 0.72f)
                        else -> inactiveColor
                }
                drawRoundRect(
                        color = col,
                        topLeft = Offset(bx, cy - bh * 0.5f),
                        size = Size(bw, bh),
                        cornerRadius = CornerRadius(bw * 0.5f, bw * 0.5f),
                )
        }

        val hw = 4.dp.toPx()
        val hh = 24.dp.toPx()
        drawRoundRect(
                color = activeColor,
                topLeft = Offset(hx - hw * 0.5f, cy - hh * 0.5f),
                size = Size(hw, hh),
                cornerRadius = CornerRadius(hw * 0.5f, hw * 0.5f),
        )
}

private fun DrawScope.drawWavyTrack(
        shownFrac: Float,
        waveAmpDp: Float,
        phase: Float,
        activeColor: Color,
        inactiveColor: Color,
        path: Path,
) {
        val pad = 8.dp.toPx()
        val cy = size.height * 0.5f
        val x0 = pad
        val x1 = size.width - pad
        val span = (x1 - x0).coerceAtLeast(1f)
        val hx = x0 + span * shownFrac
        val gap = 7.dp.toPx()
        val trackW = 4.dp.toPx()

        // 右侧未播直轨道 + 末尾停止圆点
        if (hx + gap < x1) {
                drawLine(
                        color = inactiveColor,
                        start = Offset(hx + gap, cy),
                        end = Offset(x1, cy),
                        strokeWidth = trackW,
                        cap = StrokeCap.Round,
                )
                drawCircle(
                        color = activeColor,
                        radius = 2.2.dp.toPx(),
                        center = Offset(x1, cy),
                )
        }

        // 左侧已播波浪轨道
        val waveEnd = (hx - gap).coerceAtLeast(x0)
        if (waveEnd > x0 + 1f) {
                drawSineSegment(x0, waveEnd, cy, waveAmpDp, phase, trackW, activeColor, path)
        }

        // 中间 M3 Expressive 竖向胶囊手柄
        val hw = 4.dp.toPx()
        val hh = 22.dp.toPx()
        drawRoundRect(
                color = activeColor,
                topLeft = Offset(hx - hw * 0.5f, cy - hh * 0.5f),
                size = Size(hw, hh),
                cornerRadius = CornerRadius(hw * 0.5f, hw * 0.5f),
        )
}

private fun DrawScope.drawSineSegment(
        x0: Float,
        xEnd: Float,
        cy: Float,
        waveAmpDp: Float,
        phase: Float,
        trackW: Float,
        color: Color,
        path: Path,
) {
        val ampPx = waveAmpDp.dp.toPx()
        val freq = (2.0 * PI / 24.dp.toPx()).toFloat()
        val step = 3.5.dp.toPx()
        path.rewind()
        var x = x0
        var first = true
        while (x <= xEnd) {
                val dy = ampPx * sin((x - x0) * freq - phase)
                if (first) {
                        path.moveTo(x, cy + dy)
                        first = false
                } else {
                        path.lineTo(x, cy + dy)
                }
                x += step
        }
        val endDy = ampPx * sin((xEnd - x0) * freq - phase)
        path.lineTo(xEnd, cy + endDy)
        val stroke = Stroke(
                width = trackW,
                cap = StrokeCap.Round,
                join = StrokeJoin.Round,
        )
        drawPath(path = path, color = color, style = stroke)
}
