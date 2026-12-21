/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.AudioFile
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.CleaningServices
import androidx.compose.material.icons.rounded.Cookie
import androidx.compose.material.icons.rounded.DarkMode
import androidx.compose.material.icons.rounded.DeleteOutline
import androidx.compose.material.icons.rounded.Image
import androidx.compose.material.icons.rounded.LightMode
import androidx.compose.material.icons.rounded.Palette
import androidx.compose.material.icons.rounded.SystemUpdate
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.util.VelocityTracker
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.theme.MonetEngine
import dev.lumigtk.app.theme.MonetPalette
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Material Design 3 设置底部抽屉：
 * 包含外观与 6 球自定义色盘、播放体验（倍速/睡眠定时/常亮）、
 * 曲库存储与清理、解析组件与底部 GPL-3.0-only 授权声明。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SettingsSheet(
        settings: LumiSettings,
        pal: MonetPalette,
        trackCount: Int,
        totalLibraryBytes: Long,
        sleepRemainingSec: Int,
        sleepSelectedMinutes: Int,
        hasCookies: Boolean,
        updatingYtdl: Boolean,
        onDismiss: () -> Unit,
        onDarkModeChange: (Boolean) -> Unit,
        onSeedSelect: (RgbColor) -> Unit,
        onPickWallpaper: () -> Unit,
        onClearWallpaper: () -> Unit,
        onAlphaPreview: (Float) -> Unit,
        onAlphaCommit: (Float) -> Unit,
        onAutoplayChange: (Boolean) -> Unit,
        onSpeedChange: (Float) -> Unit,
        onKeepScreenOnChange: (Boolean) -> Unit,
        onSleepTimerSelect: (Int) -> Unit,
        onImportLocalAudio: () -> Unit,
        onClearTempCache: () -> Unit,
        onImportCookies: () -> Unit,
        onClearCookies: () -> Unit,
        onUpdateYtdl: () -> Unit,
) {
        val sheetState = rememberModalBottomSheetState(
                skipPartiallyExpanded = true,
        )
        val scope = rememberCoroutineScope()
        val density = LocalDensity.current
        val dragOffsetY = remember { Animatable(0f) }
        val dismissDistPx = with(density) { 88.dp.toPx() }
        val dismissVelPx = with(density) { 900.dp.toPx() }
        val latestDismiss by rememberUpdatedState(onDismiss)
        var showColorPicker by remember { mutableStateOf(false) }

        ModalBottomSheet(
                onDismissRequest = onDismiss,
                sheetState = sheetState,
                // 禁掉内容区手势关闭，仅允许按住顶部横条往下拖关闭，彻底杜绝上下滑动误触
                sheetGesturesEnabled = false,
                dragHandle = null,
                containerColor = pal.surfaceContainer,
                contentColor = pal.onSurface,
                shape = RoundedCornerShape(topStart = 28.dp, topEnd = 28.dp),
                modifier = Modifier.graphicsLayer {
                        translationY = dragOffsetY.value
                },
        ) {
                Column(modifier = Modifier.fillMaxWidth()) {
                        // 纯视觉自定义顶部横条：仅此处响应下拉关闭，且清除语义/长按提示不弹出任何字符
                        Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                        .fillMaxWidth()
                                        .height(34.dp)
                                        .clearAndSetSemantics { }
                                        .pointerInput(Unit) {
                                                val tracker = VelocityTracker()
                                                detectVerticalDragGestures(
                                                        onDragStart = {
                                                                tracker.resetTracking()
                                                        },
                                                        onVerticalDrag = { ch, dy ->
                                                                ch.consume()
                                                                tracker.addPosition(
                                                                        ch.uptimeMillis,
                                                                        ch.position,
                                                                )
                                                                val next =
                                                                        (dragOffsetY.value + dy)
                                                                                .coerceAtLeast(
                                                                                        0f,
                                                                                )
                                                                scope.launch {
                                                                        dragOffsetY.snapTo(
                                                                                next,
                                                                        )
                                                                }
                                                        },
                                                        onDragEnd = {
                                                                val vy = tracker
                                                                        .calculateVelocity().y
                                                                if (dragOffsetY.value >=
                                                                        dismissDistPx ||
                                                                        vy >= dismissVelPx
                                                                ) {
                                                                        scope.launch {
                                                                                sheetState.hide()
                                                                                latestDismiss()
                                                                        }
                                                                } else {
                                                                        scope.launch {
                                                                                dragOffsetY.animateTo(
                                                                                        0f,
                                                                                        spring(
                                                                                                stiffness = Spring.StiffnessMediumLow,
                                                                                        ),
                                                                                )
                                                                        }
                                                                }
                                                        },
                                                        onDragCancel = {
                                                                scope.launch {
                                                                        dragOffsetY.animateTo(
                                                                                0f,
                                                                                spring(
                                                                                        stiffness = Spring.StiffnessMediumLow,
                                                                                ),
                                                                        )
                                                                }
                                                        },
                                                )
                                        },
                        ) {
                                Box(
                                        modifier = Modifier
                                                .width(38.dp)
                                                .height(4.dp)
                                                .clip(CircleShape)
                                                .background(
                                                        pal.onSurfaceVariant
                                                                .copy(
                                                                        alpha = 0.42f,
                                                                ),
                                                ),
                                )
                        }

                        Column(
                                modifier = Modifier
                                        .fillMaxWidth()
                                        .verticalScroll(rememberScrollState())
                                        .padding(horizontal = 20.dp)
                                        .navigationBarsPadding()
                                        .padding(bottom = 24.dp),
                                verticalArrangement = Arrangement.spacedBy(14.dp),
                        ) {
                                Text(
                                        text = "外观与播放设置",
                                        fontSize = 20.sp,
                                        fontWeight = FontWeight.SemiBold,
                                        color = pal.onSurface,
                                )
                                AppearanceCard(
                                        settings = settings,
                                        pal = pal,
                                        onDarkModeChange = onDarkModeChange,
                                        onSeedSelect = onSeedSelect,
                                        onOpenColorPicker = {
                                                showColorPicker = true
                                        },
                                        onPickWallpaper = onPickWallpaper,
                                        onClearWallpaper = onClearWallpaper,
                                        onAlphaPreview = onAlphaPreview,
                                        onAlphaCommit = onAlphaCommit,
                                )
                                PlaybackExperienceCard(
                                        settings = settings,
                                        sleepRemainingSec = sleepRemainingSec,
                                        sleepSelectedMinutes =
                                                sleepSelectedMinutes,
                                        pal = pal,
                                        onAutoplayChange = onAutoplayChange,
                                        onSpeedChange = onSpeedChange,
                                        onKeepScreenOnChange =
                                                onKeepScreenOnChange,
                                        onSleepTimerSelect = onSleepTimerSelect,
                                )
                                LibraryStorageCard(
                                        trackCount = trackCount,
                                        totalBytes = totalLibraryBytes,
                                        pal = pal,
                                        onImportLocalAudio = onImportLocalAudio,
                                        onClearTempCache = onClearTempCache,
                                )
                                EngineCookiesCard(
                                        pal = pal,
                                        hasCookies = hasCookies,
                                        updatingYtdl = updatingYtdl,
                                        onImportCookies = onImportCookies,
                                        onClearCookies = onClearCookies,
                                        onUpdateYtdl = onUpdateYtdl,
                                )
                                LicenseFooter(pal = pal)
                        }
                }
        }

        if (showColorPicker) {
                CustomColorPickerDialog(
                        initialColor = settings.seedColor,
                        darkMode = settings.darkMode,
                        pal = pal,
                        onConfirm = { rgb ->
                                onSeedSelect(rgb)
                                showColorPicker = false
                        },
                        onDismiss = { showColorPicker = false },
                )
        }
}

@Composable
private fun SettingsCard(
        title: String,
        pal: MonetPalette,
        content: @Composable () -> Unit,
) {
        Surface(
                shape = RoundedCornerShape(20.dp),
                color = pal.surfaceLow,
                border = BorderStroke(
                        1.dp,
                        pal.outlineVariant.copy(alpha = 0.5f),
                ),
                modifier = Modifier.fillMaxWidth(),
        ) {
                Column(
                        modifier = Modifier.padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(14.dp),
                ) {
                        Text(
                                text = title,
                                fontSize = 14.sp,
                                fontWeight = FontWeight.SemiBold,
                                color = pal.primary,
                        )
                        content()
                }
        }
}

@Composable
private fun AppearanceCard(
        settings: LumiSettings,
        pal: MonetPalette,
        onDarkModeChange: (Boolean) -> Unit,
        onSeedSelect: (RgbColor) -> Unit,
        onOpenColorPicker: () -> Unit,
        onPickWallpaper: () -> Unit,
        onClearWallpaper: () -> Unit,
        onAlphaPreview: (Float) -> Unit,
        onAlphaCommit: (Float) -> Unit,
) {
        SettingsCard(title = "外观与 Monet 动态配色", pal = pal) {
                ThemeSegmentedPill(
                        darkMode = settings.darkMode,
                        pal = pal,
                        onSelect = onDarkModeChange,
                )
                MonetSeedRow(
                        current = settings.seedColor,
                        darkMode = settings.darkMode,
                        pal = pal,
                        onSelect = onSeedSelect,
                        onOpenColorPicker = onOpenColorPicker,
                )
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                        Button(
                                onClick = onPickWallpaper,
                                shape = CircleShape,
                                colors = ButtonDefaults.buttonColors(
                                        containerColor = pal.primary,
                                        contentColor = pal.onPrimary,
                                ),
                                modifier = Modifier.weight(1f),
                        ) {
                                Icon(
                                        Icons.Rounded.Image,
                                        contentDescription = null,
                                        modifier = Modifier.size(18.dp),
                                )
                                Spacer(Modifier.width(6.dp))
                                Text("选择壁纸")
                        }
                        OutlinedButton(
                                onClick = onClearWallpaper,
                                enabled = settings.wallpaperPath.isNotEmpty(),
                                shape = CircleShape,
                                border = BorderStroke(1.dp, pal.outlineVariant),
                                colors = ButtonDefaults.outlinedButtonColors(
                                        contentColor = pal.onSurface,
                                ),
                        ) {
                                Icon(
                                        Icons.Rounded.DeleteOutline,
                                        contentDescription = null,
                                        modifier = Modifier.size(18.dp),
                                )
                                Spacer(Modifier.width(4.dp))
                                Text("清除")
                        }
                }
                PanelAlphaSlider(
                        savedAlpha = settings.panelAlpha,
                        pal = pal,
                        onPreview = onAlphaPreview,
                        onCommit = onAlphaCommit,
                )
        }
}

@Composable
private fun PanelAlphaSlider(
        savedAlpha: Float,
        pal: MonetPalette,
        onPreview: (Float) -> Unit,
        onCommit: (Float) -> Unit,
) {
        // 自绘 M3 Expressive 滑块：1:1 跟手、零重组抖动，松手后一次落盘持久化
        var localAlpha by remember(savedAlpha) {
                mutableFloatStateOf(savedAlpha.coerceIn(0.30f, 1.00f))
        }
        var dragging by remember { mutableStateOf(false) }
        val latestPreview by rememberUpdatedState(onPreview)
        val latestCommit by rememberUpdatedState(onCommit)
        val thumbW by animateDpAsState(
                targetValue = if (dragging) 5.dp else 4.dp,
                animationSpec = tween(durationMillis = 120),
                label = "alphaThumbW",
        )
        val thumbH by animateDpAsState(
                targetValue = if (dragging) 30.dp else 26.dp,
                animationSpec = tween(durationMillis = 120),
                label = "alphaThumbH",
        )
        val pct = (localAlpha * 100f).roundToInt()

        fun valueFromX(x: Float, width: Float, pad: Float): Float {
                val span = (width - pad * 2f).coerceAtLeast(1f)
                val frac = ((x - pad) / span).coerceIn(0f, 1f)
                return 0.30f + frac * 0.70f
        }

        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                        Text(
                                text = "面板不透明度",
                                fontSize = 14.sp,
                                color = pal.onSurface,
                        )
                        Text(
                                text = "$pct%",
                                fontSize = 13.sp,
                                color = pal.onSurfaceVariant,
                        )
                }
                Canvas(
                        modifier = Modifier
                                .fillMaxWidth()
                                .height(36.dp)
                                .pointerInput(Unit) {
                                        detectTapGestures { offset ->
                                                val pad = 8.dp.toPx()
                                                val v = valueFromX(
                                                        offset.x,
                                                        size.width.toFloat(),
                                                        pad,
                                                )
                                                localAlpha = v
                                                latestPreview(v)
                                                latestCommit(v)
                                        }
                                }
                                .pointerInput(Unit) {
                                        detectHorizontalDragGestures(
                                                onDragStart = { offset ->
                                                        dragging = true
                                                        val pad = 8.dp.toPx()
                                                        val v = valueFromX(
                                                                offset.x,
                                                                size.width
                                                                        .toFloat(),
                                                                pad,
                                                        )
                                                        localAlpha = v
                                                        latestPreview(v)
                                                },
                                                onHorizontalDrag = { ch, _ ->
                                                        ch.consume()
                                                        val pad = 8.dp.toPx()
                                                        val v = valueFromX(
                                                                ch.position.x,
                                                                size.width
                                                                        .toFloat(),
                                                                pad,
                                                        )
                                                        localAlpha = v
                                                        latestPreview(v)
                                                },
                                                onDragEnd = {
                                                        dragging = false
                                                        latestCommit(localAlpha)
                                                },
                                                onDragCancel = {
                                                        dragging = false
                                                        latestCommit(localAlpha)
                                                },
                                        )
                                },
                ) {
                        val pad = 8.dp.toPx()
                        val cy = size.height * 0.5f
                        val x0 = pad
                        val x1 = size.width - pad
                        val frac = ((localAlpha - 0.30f) / 0.70f)
                                .coerceIn(0f, 1f)
                        val hx = x0 + (x1 - x0) * frac
                        val trackH = 12.dp.toPx()
                        val trackR = trackH * 0.5f
                        val gap = 6.dp.toPx()

                        val leftW = (hx - gap - x0).coerceAtLeast(0f)
                        if (leftW > 0f) {
                                drawRoundRect(
                                        color = pal.primary,
                                        topLeft = Offset(x0, cy - trackR),
                                        size = Size(leftW, trackH),
                                        cornerRadius = CornerRadius(
                                                trackR,
                                                trackR,
                                        ),
                                )
                        }
                        val rightX = hx + gap
                        val rightW = (x1 - rightX).coerceAtLeast(0f)
                        if (rightW > 0f) {
                                drawRoundRect(
                                        color = pal.surfaceHighest,
                                        topLeft = Offset(rightX, cy - trackR),
                                        size = Size(rightW, trackH),
                                        cornerRadius = CornerRadius(
                                                trackR,
                                                trackR,
                                        ),
                                )
                                drawCircle(
                                        color = pal.primary,
                                        radius = 2.2.dp.toPx(),
                                        center = Offset(x1 - trackR, cy),
                                )
                        }
                        val tw = thumbW.toPx()
                        val th = thumbH.toPx()
                        drawRoundRect(
                                color = pal.primary,
                                topLeft = Offset(hx - tw * 0.5f, cy - th * 0.5f),
                                size = Size(tw, th),
                                cornerRadius = CornerRadius(
                                        tw * 0.5f,
                                        tw * 0.5f,
                                ),
                        )
                }
        }
}

@Composable
private fun ThemeSegmentedPill(
        darkMode: Boolean,
        pal: MonetPalette,
        onSelect: (Boolean) -> Unit,
) {
        Surface(
                shape = CircleShape,
                color = pal.surfaceHighest,
                border = BorderStroke(1.dp, pal.outlineVariant),
                modifier = Modifier
                        .fillMaxWidth()
                        .height(42.dp),
        ) {
                Row(modifier = Modifier.fillMaxWidth()) {
                        SegmentHalf(
                                label = "浅色",
                                selected = !darkMode,
                                pal = pal,
                                icon = {
                                        Icon(
                                                Icons.Rounded.LightMode,
                                                contentDescription = null,
                                                modifier = Modifier.size(16.dp),
                                        )
                                },
                                onClick = { onSelect(false) },
                                modifier = Modifier.weight(1f),
                        )
                        SegmentHalf(
                                label = "深色",
                                selected = darkMode,
                                pal = pal,
                                icon = {
                                        Icon(
                                                Icons.Rounded.DarkMode,
                                                contentDescription = null,
                                                modifier = Modifier.size(16.dp),
                                        )
                                },
                                onClick = { onSelect(true) },
                                modifier = Modifier.weight(1f),
                        )
                }
        }
}

@Composable
private fun SegmentHalf(
        label: String,
        selected: Boolean,
        pal: MonetPalette,
        icon: @Composable () -> Unit,
        onClick: () -> Unit,
        modifier: Modifier = Modifier,
) {
        val bg = if (selected) pal.secondaryContainer else Color.Transparent
        val fg = if (selected) {
                pal.onSecondaryContainer
        } else {
                pal.onSurfaceVariant
        }
        Box(
                contentAlignment = Alignment.Center,
                modifier = modifier
                        .fillMaxHeight()
                        .clip(CircleShape)
                        .background(bg)
                        .clickable(onClick = onClick),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                        CompositionLocalProvider(
                                LocalContentColor provides fg,
                        ) {
                                icon()
                                Text(
                                        text = label,
                                        fontSize = 14.sp,
                                        fontWeight = if (selected) {
                                                FontWeight.SemiBold
                                        } else {
                                                FontWeight.Normal
                                        },
                                )
                        }
                }
        }
}

@Composable
private fun MonetSeedRow(
        current: RgbColor,
        darkMode: Boolean,
        pal: MonetPalette,
        onSelect: (RgbColor) -> Unit,
        onOpenColorPicker: () -> Unit,
) {
        val isCustom = MonetEngine.presets.none { it == current }
        val rainbow = remember {
                Brush.sweepGradient(
                        listOf(
                                Color(0xFFFF4B4B),
                                Color(0xFFFFC107),
                                Color(0xFF4CAF50),
                                Color(0xFF00BCD4),
                                Color(0xFF3F51B5),
                                Color(0xFFE040FB),
                                Color(0xFFFF4B4B),
                        ),
                )
        }

        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(
                        text = "主题色种子",
                        fontSize = 14.sp,
                        color = pal.onSurface,
                )
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically,
                ) {
                        MonetEngine.presets.forEach { seed ->
                                val active = current == seed
                                val sw = MonetEngine.swatchColor(seed, darkMode)
                                SeedSwatchBall(
                                        active = active,
                                        pal = pal,
                                        onClick = { onSelect(seed) },
                                ) {
                                        Box(
                                                contentAlignment =
                                                        Alignment.Center,
                                                modifier = Modifier
                                                        .size(30.dp)
                                                        .clip(CircleShape)
                                                        .background(sw),
                                        ) {
                                                if (active) {
                                                        Icon(
                                                                Icons.Rounded.Check,
                                                                contentDescription = null,
                                                                tint = pal.onPrimary,
                                                                modifier = Modifier.size(16.dp),
                                                        )
                                                }
                                        }
                                }
                        }

                        // 第 6 颗彩虹渐变球：点击弹出自定义 HSV 取色盘
                        SeedSwatchBall(
                                active = isCustom,
                                pal = pal,
                                onClick = onOpenColorPicker,
                        ) {
                                Box(
                                        contentAlignment = Alignment.Center,
                                        modifier = Modifier
                                                .size(30.dp)
                                                .clip(CircleShape)
                                                .background(rainbow),
                                ) {
                                        Icon(
                                                imageVector = if (isCustom) {
                                                        Icons.Rounded.Check
                                                } else {
                                                        Icons.Rounded.Palette
                                                },
                                                contentDescription = "自定义色盘",
                                                tint = Color.White,
                                                modifier = Modifier.size(16.dp),
                                        )
                                }
                        }
                }
        }
}

@Composable
private fun SeedSwatchBall(
        active: Boolean,
        pal: MonetPalette,
        onClick: () -> Unit,
        content: @Composable () -> Unit,
) {
        val mod = if (active) {
                Modifier
                        .size(40.dp)
                        .clip(CircleShape)
                        .border(2.5.dp, pal.primary, CircleShape)
                        .clickable(onClick = onClick)
        } else {
                Modifier
                        .size(40.dp)
                        .clip(CircleShape)
                        .clickable(onClick = onClick)
        }
        Box(
                contentAlignment = Alignment.Center,
                modifier = mod,
        ) {
                content()
        }
}

@Composable
private fun PlaybackExperienceCard(
        settings: LumiSettings,
        sleepRemainingSec: Int,
        sleepSelectedMinutes: Int,
        pal: MonetPalette,
        onAutoplayChange: (Boolean) -> Unit,
        onSpeedChange: (Float) -> Unit,
        onKeepScreenOnChange: (Boolean) -> Unit,
        onSleepTimerSelect: (Int) -> Unit,
) {
        val speeds = listOf(0.75f, 1.0f, 1.25f, 1.5f, 2.0f)
        val timers = listOf(0 to "关闭", 15 to "15分", 30 to "30分", 60 to "60分")

        SettingsCard(title = "播放体验", pal = pal) {
                SwitchRow(
                        title = "导入后自动播放",
                        subtitle = "视频转码或本地导入完成后立即播放",
                        checked = settings.autoplayImport,
                        pal = pal,
                        onCheckedChange = onAutoplayChange,
                )
                SwitchRow(
                        title = "保持屏幕常亮",
                        subtitle = "在播放界面展示壁纸与波浪进度时防止熄屏",
                        checked = settings.keepScreenOn,
                        pal = pal,
                        onCheckedChange = onKeepScreenOnChange,
                )
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                        ) {
                                Text(
                                        text = "播放倍速",
                                        fontSize = 14.sp,
                                        color = pal.onSurface,
                                )
                                Text(
                                        text = "${settings.playbackSpeed}x",
                                        fontSize = 13.sp,
                                        fontFamily = FontFamily.Monospace,
                                        color = pal.onSurfaceVariant,
                                )
                        }
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement =
                                        Arrangement.spacedBy(6.dp),
                        ) {
                                speeds.forEach { sp ->
                                        val sel = abs(
                                                settings.playbackSpeed - sp,
                                        ) < 0.02f
                                        OptionPillChip(
                                                label = "${sp}x",
                                                selected = sel,
                                                pal = pal,
                                                onClick = { onSpeedChange(sp) },
                                                modifier = Modifier.weight(1f),
                                        )
                                }
                        }
                }
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                        ) {
                                Text(
                                        text = "睡眠定时关闭",
                                        fontSize = 14.sp,
                                        color = pal.onSurface,
                                )
                                if (sleepRemainingSec > 0) {
                                        val m = sleepRemainingSec / 60
                                        val s = sleepRemainingSec % 60
                                        Text(
                                                text = "剩余 %02d:%02d".format(
                                                        m,
                                                        s,
                                                ),
                                                fontSize = 13.sp,
                                                fontFamily = FontFamily.Monospace,
                                                color = pal.primary,
                                        )
                                }
                        }
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement =
                                        Arrangement.spacedBy(8.dp),
                        ) {
                                timers.forEach { (mins, label) ->
                                        val active = if (mins == 0) {
                                                sleepRemainingSec == 0
                                        } else {
                                                sleepRemainingSec > 0 &&
                                                        sleepSelectedMinutes ==
                                                        mins
                                        }
                                        OptionPillChip(
                                                label = label,
                                                selected = active,
                                                pal = pal,
                                                onClick = {
                                                        onSleepTimerSelect(mins)
                                                },
                                                modifier = Modifier.weight(1f),
                                        )
                                }
                        }
                }
        }
}

@Composable
private fun SwitchRow(
        title: String,
        subtitle: String,
        checked: Boolean,
        pal: MonetPalette,
        onCheckedChange: (Boolean) -> Unit,
) {
        Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
        ) {
                Column(
                        modifier = Modifier
                                .weight(1f)
                                .padding(end = 12.dp),
                ) {
                        Text(
                                text = title,
                                fontSize = 14.sp,
                                color = pal.onSurface,
                        )
                        Text(
                                text = subtitle,
                                fontSize = 12.sp,
                                color = pal.onSurfaceVariant,
                        )
                }
                Switch(
                        checked = checked,
                        onCheckedChange = onCheckedChange,
                        colors = SwitchDefaults.colors(
                                checkedThumbColor = pal.onPrimary,
                                checkedTrackColor = pal.primary,
                                uncheckedThumbColor = pal.outline,
                                uncheckedTrackColor = pal.surfaceHighest,
                                uncheckedBorderColor = pal.outline,
                        ),
                )
        }
}

@Composable
private fun OptionPillChip(
        label: String,
        selected: Boolean,
        pal: MonetPalette,
        onClick: () -> Unit,
        modifier: Modifier = Modifier,
) {
        val bg = if (selected) pal.secondaryContainer else pal.surfaceHighest
        val fg = if (selected) {
                pal.onSecondaryContainer
        } else {
                pal.onSurfaceVariant
        }
        Surface(
                onClick = onClick,
                shape = CircleShape,
                color = bg,
                contentColor = fg,
                border = if (selected) {
                        BorderStroke(1.2.dp, pal.primary)
                } else {
                        BorderStroke(1.dp, pal.outlineVariant.copy(alpha = 0.5f))
                },
                modifier = modifier.height(34.dp),
        ) {
                Box(contentAlignment = Alignment.Center) {
                        Text(
                                text = label,
                                fontSize = 12.sp,
                                fontWeight = if (selected) {
                                        FontWeight.SemiBold
                                } else {
                                        FontWeight.Normal
                                },
                        )
                }
        }
}

@Composable
private fun LibraryStorageCard(
        trackCount: Int,
        totalBytes: Long,
        pal: MonetPalette,
        onImportLocalAudio: () -> Unit,
        onClearTempCache: () -> Unit,
) {
        val mb = "%.1f".format(totalBytes / (1024.0 * 1024.0))
        SettingsCard(title = "本地曲库与存储", pal = pal) {
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                        Text(
                                text = "当前曲库统计",
                                fontSize = 14.sp,
                                color = pal.onSurface,
                        )
                        Text(
                                text = "$trackCount 首 · $mb MB",
                                fontSize = 13.sp,
                                fontFamily = FontFamily.Monospace,
                                color = pal.onSurfaceVariant,
                        )
                }
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                        FilledTonalButton(
                                onClick = onImportLocalAudio,
                                shape = CircleShape,
                                colors = ButtonDefaults.filledTonalButtonColors(
                                        containerColor = pal.secondaryContainer,
                                        contentColor = pal.onSecondaryContainer,
                                ),
                                modifier = Modifier.weight(1f),
                        ) {
                                Icon(
                                        Icons.Rounded.AudioFile,
                                        contentDescription = null,
                                        modifier = Modifier.size(18.dp),
                                )
                                Spacer(Modifier.width(6.dp))
                                Text("导入本地音频")
                        }
                        OutlinedButton(
                                onClick = onClearTempCache,
                                shape = CircleShape,
                                border = BorderStroke(1.dp, pal.outlineVariant),
                                colors = ButtonDefaults.outlinedButtonColors(
                                        contentColor = pal.onSurface,
                                ),
                        ) {
                                Icon(
                                        Icons.Rounded.CleaningServices,
                                        contentDescription = null,
                                        modifier = Modifier.size(17.dp),
                                )
                                Spacer(Modifier.width(4.dp))
                                Text("清缓存")
                        }
                }
        }
}

@Composable
private fun EngineCookiesCard(
        pal: MonetPalette,
        hasCookies: Boolean,
        updatingYtdl: Boolean,
        onImportCookies: () -> Unit,
        onClearCookies: () -> Unit,
        onUpdateYtdl: () -> Unit,
) {
        SettingsCard(title = "解析组件与 Cookies", pal = pal) {
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                        FilledTonalButton(
                                onClick = onImportCookies,
                                shape = CircleShape,
                                colors = ButtonDefaults.filledTonalButtonColors(
                                        containerColor = pal.secondaryContainer,
                                        contentColor = pal.onSecondaryContainer,
                                ),
                                modifier = Modifier.weight(1f),
                        ) {
                                Icon(
                                        Icons.Rounded.Cookie,
                                        contentDescription = null,
                                        modifier = Modifier.size(18.dp),
                                )
                                Spacer(Modifier.width(6.dp))
                                Text(
                                        if (hasCookies) "更换 cookies.txt"
                                        else "导入 cookies.txt",
                                )
                        }
                        if (hasCookies) {
                                OutlinedButton(
                                        onClick = onClearCookies,
                                        shape = CircleShape,
                                        border = BorderStroke(
                                                1.dp,
                                                pal.outlineVariant,
                                        ),
                                        colors = ButtonDefaults
                                                .outlinedButtonColors(
                                                        contentColor = pal.onSurface,
                                                ),
                                ) {
                                        Text("清除")
                                }
                        }
                }
                OutlinedButton(
                        onClick = onUpdateYtdl,
                        enabled = !updatingYtdl,
                        shape = CircleShape,
                        border = BorderStroke(1.dp, pal.outlineVariant),
                        colors = ButtonDefaults.outlinedButtonColors(
                                contentColor = pal.onSurface,
                        ),
                        modifier = Modifier.fillMaxWidth(),
                ) {
                        if (updatingYtdl) {
                                CircularProgressIndicator(
                                        strokeWidth = 2.dp,
                                        color = pal.primary,
                                        modifier = Modifier.size(16.dp),
                                )
                                Spacer(Modifier.width(8.dp))
                                Text("正在更新 yt-dlp 组件…")
                        } else {
                                Icon(
                                        Icons.Rounded.SystemUpdate,
                                        contentDescription = null,
                                        modifier = Modifier.size(18.dp),
                                )
                                Spacer(Modifier.width(6.dp))
                                Text("在线更新 yt-dlp 解析组件")
                        }
                }
        }
}

@Composable
private fun LicenseFooter(pal: MonetPalette) {
        Column(
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(2.dp),
                modifier = Modifier
                        .fillMaxWidth()
                        .padding(top = 6.dp, bottom = 4.dp),
        ) {
                Text(
                        text = "GPL-3.0-only授权许可证",
                        fontSize = 12.sp,
                        color = pal.onSurfaceVariant,
                        textAlign = TextAlign.Center,
                )
                Text(
                        text = "版权归 linus trevian 所有",
                        fontSize = 12.sp,
                        color = pal.onSurfaceVariant.copy(alpha = 0.85f),
                        textAlign = TextAlign.Center,
                )
        }
}
