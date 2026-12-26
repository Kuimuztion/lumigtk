/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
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
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.semantics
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
 * - 中央大圆形歌曲封面（轻点直接更换封面，支持可选黑胶缓慢旋转，暂停时平滑停住）；
 * - 外圈 Material Design 3 Expressive 极坐标动态波浪进度环（可切换极简圆环）；
 * - 统一手势仲裁：外圈 48dp 宽触控环支持零延迟点按与 360° 顺滑拖拽调进度，
 *   与中央封面点击彻底隔离，零误触、零冲突。
 */
@Composable
fun PolarWavyCoverRing(
        coverPath: String,
        fraction: Float,
        isPlaying: Boolean,
        enabled: Boolean,
        wavyEnabled: Boolean,
        vinylSpin: Boolean,
        pal: MonetPalette,
        ringSize: Dp,
        audioReactive: Boolean = false,
        energy: Float = 0f,
        onCoverClick: () -> Unit,
        onRingDragStart: () -> Unit,
        onRingDragFraction: (Float) -> Unit,
        onRingSeekCommit: (Float) -> Unit,
        onRingDragCancel: () -> Unit = {},
        modifier: Modifier = Modifier,
) {
        var dragging by remember { mutableStateOf(false) }
        var dragFrac by remember { mutableFloatStateOf(fraction) }
        val spinDegState = remember { mutableFloatStateOf(0f) }
        val phaseState = remember { mutableFloatStateOf(0f) }
        val latestCoverClick by rememberUpdatedState(onCoverClick)
        val latestStart by rememberUpdatedState(onRingDragStart)
        val latestFrac by rememberUpdatedState(onRingDragFraction)
        val latestCommit by rememberUpdatedState(onRingSeekCommit)
        val latestCancel by rememberUpdatedState(onRingDragCancel)

        // 合并为单帧时钟同时驱动唱片旋转与波浪相位，推迟到 Draw/Layer 阶段读取，零重组开销
        LaunchedEffect(isPlaying, vinylSpin, wavyEnabled) {
                if (!isPlaying || (!vinylSpin && !wavyEnabled)) {
                        return@LaunchedEffect
                }
                val twoPi = (2.0 * PI).toFloat()
                var lastNs = withFrameNanos { it }
                while (true) {
                        val now = withFrameNanos { it }
                        val dt = ((now - lastNs) / 1e9f).coerceIn(0f, 0.05f)
                        lastNs = now
                        if (vinylSpin) {
                                spinDegState.floatValue =
                                        (spinDegState.floatValue + dt * 15f) % 360f
                        }
                        if (wavyEnabled) {
                                phaseState.floatValue =
                                        (phaseState.floatValue + dt * 2.86f) % twoPi
                        }
                }
        }

        val targetWaveAmp = when {
                !isPlaying || !wavyEnabled -> 0f
                audioReactive -> 3.0f + energy.coerceIn(0f, 1f) * 6.5f
                else -> 5.5f
        }
        val waveAmpState = animateFloatAsState(
                targetValue = targetWaveAmp,
                animationSpec = tween(durationMillis = if (audioReactive) 120 else 280),
                label = "polarWaveAmp",
        )
        val shownFrac = (if (dragging) dragFrac else fraction).coerceIn(0f, 1f)
        val coverSize = ringSize - 40.dp
        val touchSize = ringSize + 16.dp
        val wavePath = remember { Path() }
        val coverFile = remember(coverPath) {
                coverPath.takeIf { it.isNotEmpty() }
                        ?.let(::File)
                        ?.takeIf { it.isFile }
        }

        Box(
                contentAlignment = Alignment.Center,
                modifier = modifier
                        .size(touchSize)
                        .polarRingPointer(
                                enabled = enabled,
                                ringSize = ringSize,
                                coverSize = coverSize,
                                onCoverTap = { latestCoverClick() },
                                onPressStart = { f ->
                                        dragging = true
                                        dragFrac = f
                                        latestFrac(f)
                                },
                                onMoveStart = { latestStart() },
                                onDrag = { f ->
                                        dragFrac = f
                                        latestFrac(f)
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
                Canvas(modifier = Modifier.fillMaxSize()) {
                        drawPolarRing(
                                visualRadiusPx = ringSize.toPx() * 0.5f,
                                frac = shownFrac,
                                waveAmpDp = waveAmpState.value,
                                phase = phaseState.floatValue,
                                activeColor = pal.primary,
                                trackColor = pal.onSurface.copy(alpha = 0.22f),
                                handleFill = pal.surfaceContainer,
                                path = wavePath,
                        )
                }

                // 中央大圆形歌曲封面（轻点中央区域更换封面，外圈留给波浪进度环拖拽）
                Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                                .size(coverSize)
                                .graphicsLayer {
                                        rotationZ = if (vinylSpin) {
                                                spinDegState.floatValue
                                        } else {
                                                0f
                                        }
                                }
                                .clip(CircleShape)
                                .background(pal.primaryContainer)
                                .semantics {
                                        contentDescription = "点击更换歌曲封面"
                                        onClick {
                                                latestCoverClick()
                                                true
                                        }
                                },
                ) {
                        if (coverFile != null) {
                                AsyncImage(
                                        model = coverFile,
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

private fun Modifier.polarRingPointer(
        enabled: Boolean,
        ringSize: Dp,
        coverSize: Dp,
        onCoverTap: () -> Unit,
        onPressStart: (Float) -> Unit,
        onMoveStart: () -> Unit,
        onDrag: (Float) -> Unit,
        onCommit: (Float) -> Unit,
        onCancel: () -> Unit,
): Modifier {
        return pointerInput(enabled, ringSize, coverSize) {
                val coverR = coverSize.toPx() * 0.5f
                val ringInnerR = (coverR - 12.dp.toPx())
                        .coerceAtLeast(coverR * 0.68f)
                val ringOuterR = size.width * 0.5f + 12.dp.toPx()
                val slop = viewConfiguration.touchSlop

                awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        val cx = size.width * 0.5f
                        val cy = size.height * 0.5f
                        val dist = hypot(
                                down.position.x - cx,
                                down.position.y - cy,
                        )
                        if (dist > ringOuterR) {
                                return@awaitEachGesture
                        }
                        down.consume()

                        // 中央封面轻点区：不触发进度拖拽，仅在未滑动且抬手仍在封面内时更换封面
                        if (dist < ringInnerR) {
                                var exceededSlop = false
                                var upInside = false
                                while (true) {
                                        val ev = awaitPointerEvent()
                                        val ch = ev.changes.firstOrNull {
                                                it.id == down.id
                                        } ?: break
                                        val mv = hypot(
                                                ch.position.x - down.position.x,
                                                ch.position.y - down.position.y,
                                        )
                                        if (mv > slop) {
                                                exceededSlop = true
                                        }
                                        if (!ch.pressed) {
                                                ch.consume()
                                                val endDist = hypot(
                                                        ch.position.x - cx,
                                                        ch.position.y - cy,
                                                )
                                                upInside = endDist <= coverR
                                                break
                                        }
                                        ch.consume()
                                }
                                if (!exceededSlop && upInside) {
                                        onCoverTap()
                                }
                                return@awaitEachGesture
                        }

                        // 外圈波浪进度环：零延迟点按与 360° 极坐标连续拖拽
                        if (!enabled) {
                                return@awaitEachGesture
                        }
                        var curF = rawAngleFraction(
                                down.position,
                                size.width.toFloat(),
                                size.height.toFloat(),
                        )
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
                                        val mv = hypot(
                                                ch.position.x - down.position.x,
                                                ch.position.y - down.position.y,
                                        )
                                        if (!moved && mv > 6f) {
                                                moved = true
                                                onMoveStart()
                                        }
                                        val rawF = rawAngleFraction(
                                                ch.position,
                                                size.width.toFloat(),
                                                size.height.toFloat(),
                                        )
                                        curF = clampPolarWrap(curF, rawF)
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

/**
 * 防止手指拖到 12 点钟起点/终点附近时在 0.0 与 1.0 之间误翻转跳变。
 */
internal fun clampPolarWrap(prev: Float, next: Float): Float {
        if (prev > 0.85f && next < 0.15f) {
                return 1f
        }
        if (prev < 0.15f && next > 0.85f) {
                return 0f
        }
        return next.coerceIn(0f, 1f)
}

internal fun rawAngleFraction(pt: Offset, w: Float, h: Float): Float {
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
        visualRadiusPx: Float,
        frac: Float,
        waveAmpDp: Float,
        phase: Float,
        activeColor: Color,
        trackColor: Color,
        handleFill: Color,
        path: Path,
) {
        val cx = size.width * 0.5f
        val cy = size.height * 0.5f
        val strokePx = 4.2.dp.toPx()
        val ampPx = waveAmpDp.dp.toPx()
        val baseR = minOf(visualRadiusPx, minOf(cx, cy)) - strokePx - 7.dp.toPx()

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

        // 极坐标波浪进度弧（12 点钟方向起顺时针生长，复用 Path 零每帧分配）
        val sweepRad = (frac * 2.0 * PI).toFloat()
        val steps = (frac * 128f).toInt().coerceIn(16, 128)
        val waveFreq = 12f
        path.rewind()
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
