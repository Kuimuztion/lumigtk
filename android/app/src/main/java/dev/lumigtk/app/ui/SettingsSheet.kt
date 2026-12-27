/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.AnimationVector1D
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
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
import androidx.compose.material.icons.rounded.Backup
import androidx.compose.material.icons.rounded.BarChart
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.CleaningServices
import androidx.compose.material.icons.rounded.Cookie
import androidx.compose.material.icons.rounded.DarkMode
import androidx.compose.material.icons.rounded.DeleteOutline
import androidx.compose.material.icons.rounded.FolderOpen
import androidx.compose.material.icons.rounded.Image
import androidx.compose.material.icons.rounded.LightMode
import androidx.compose.material.icons.rounded.Palette
import androidx.compose.material.icons.rounded.Restore
import androidx.compose.material.icons.rounded.Sync
import androidx.compose.material.icons.rounded.SystemUpdate
import androidx.compose.material.icons.rounded.Update
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.SheetState
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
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
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.util.VelocityTracker
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.lumigtk.app.model.EqPresets
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.OptimizationUiState
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.theme.MonetEngine
import dev.lumigtk.app.theme.MonetPalette
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Material Design 3 设置底部抽屉（与 Windows v1.3.0 五张卡片 1:1 对齐）：
 * 外观与 6 球自定义色盘（含随封面取色隔离）、全屏播放页与动效、
 * 播放体验（倍速已整合至播放页，新增记住上次播放位置）、
 * 曲库存储与清理（含自动优化开关、128k/192k/256k 音质与孤立封面清理）、
 * 解析组件与底部 GPL-3.0-only 授权声明。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SettingsSheet(
        settings: LumiSettings,
        pal: MonetPalette,
        trackCount: Int,
        totalLibraryBytes: Long,
        audioDirPath: String,
        tempCacheBytes: Long,
        optState: OptimizationUiState,
        sleepRemainingSec: Int,
        sleepSelectedMinutes: Int,
        hasCookies: Boolean,
        updatingYtdl: Boolean,
        checkingUpdate: Boolean,
        backupBusy: Boolean,
        lanSyncRunning: Boolean,
        onDismiss: () -> Unit,
        onDarkModeChange: (Boolean) -> Unit,
        onSeedSelect: (RgbColor) -> Unit,
        onPickWallpaper: () -> Unit,
        onCropWallpaper: () -> Unit,
        onClearWallpaper: () -> Unit,
        onAlphaPreview: (Float) -> Unit,
        onAlphaCommit: (Float) -> Unit,
        onCoverDynamicColorChange: (Boolean) -> Unit,
        onNowPlayingBlurBgChange: (Boolean) -> Unit,
        onCoverVinylSpinChange: (Boolean) -> Unit,
        onWavyRingEnabledChange: (Boolean) -> Unit,
        onAudioReactiveChange: (Boolean) -> Unit,
        onFloatingLyricBarChange: (Boolean) -> Unit,
        onFloatingLyricLockedChange: (Boolean) -> Unit,
        onAutoplayChange: (Boolean) -> Unit,
        onRememberPlaybackChange: (Boolean) -> Unit,
        onKeepScreenOnChange: (Boolean) -> Unit,
        onReplayGainChange: (Boolean) -> Unit,
        onEqEnabledChange: (Boolean) -> Unit,
        onEqPresetSelect: (Int) -> Unit,
        onCrossfadeMsChange: (Int) -> Unit,
        onSleepTimerSelect: (Int) -> Unit,
        onOptimizeAudioChange: (Boolean) -> Unit,
        onAudioBitrateChange: (Int) -> Unit,
        onImportLocalAudio: () -> Unit,
        onImportLocalFolder: () -> Unit,
        onOpenAudioDir: () -> Unit,
        onRefreshCacheSize: () -> Unit,
        onClearTempCache: () -> Unit,
        onImportCookies: () -> Unit,
        onClearCookies: () -> Unit,
        onUpdateYtdl: () -> Unit,
        onOpenStats: () -> Unit,
        onExportStatsPoster: () -> Unit,
        onOpenLanSync: () -> Unit,
        onExportBackupMeta: () -> Unit,
        onExportBackupFull: () -> Unit,
        onImportBackup: () -> Unit,
        onCheckUpdate: () -> Unit,
) {
        val sheetState = rememberModalBottomSheetState(
                skipPartiallyExpanded = true,
        )
        val scope = rememberCoroutineScope()
        val dragOffsetY = remember { Animatable(0f) }
        var showColorPicker by remember { mutableStateOf(false) }

        // 打开设置页时刷新一次临时缓存大小（后续清理缓存/换封面均走事件驱动刷新，零周期轮询）
        LaunchedEffect(Unit) {
                onRefreshCacheSize()
        }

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
                        SettingsDragHandle(
                                pal = pal,
                                sheetState = sheetState,
                                scope = scope,
                                dragOffsetY = dragOffsetY,
                                onDismiss = onDismiss,
                        )
                        SettingsContentColumn(
                                settings = settings,
                                pal = pal,
                                trackCount = trackCount,
                                totalLibraryBytes = totalLibraryBytes,
                                audioDirPath = audioDirPath,
                                tempCacheBytes = tempCacheBytes,
                                optState = optState,
                                sleepRemainingSec = sleepRemainingSec,
                                sleepSelectedMinutes = sleepSelectedMinutes,
                                hasCookies = hasCookies,
                                updatingYtdl = updatingYtdl,
                                checkingUpdate = checkingUpdate,
                                backupBusy = backupBusy,
                                lanSyncRunning = lanSyncRunning,
                                onDarkModeChange = onDarkModeChange,
                                onSeedSelect = onSeedSelect,
                                onOpenColorPicker = { showColorPicker = true },
                                onPickWallpaper = onPickWallpaper,
                                onCropWallpaper = onCropWallpaper,
                                onClearWallpaper = onClearWallpaper,
                                onAlphaPreview = onAlphaPreview,
                                onAlphaCommit = onAlphaCommit,
                                onCoverDynamicColorChange = onCoverDynamicColorChange,
                                onNowPlayingBlurBgChange = onNowPlayingBlurBgChange,
                                onCoverVinylSpinChange = onCoverVinylSpinChange,
                                onWavyRingEnabledChange = onWavyRingEnabledChange,
                                onAudioReactiveChange = onAudioReactiveChange,
                                onFloatingLyricBarChange = onFloatingLyricBarChange,
                                onFloatingLyricLockedChange = onFloatingLyricLockedChange,
                                onAutoplayChange = onAutoplayChange,
                                onRememberPlaybackChange = onRememberPlaybackChange,
                                onKeepScreenOnChange = onKeepScreenOnChange,
                                onReplayGainChange = onReplayGainChange,
                                onEqEnabledChange = onEqEnabledChange,
                                onEqPresetSelect = onEqPresetSelect,
                                onCrossfadeMsChange = onCrossfadeMsChange,
                                onSleepTimerSelect = onSleepTimerSelect,
                                onOptimizeAudioChange = onOptimizeAudioChange,
                                onAudioBitrateChange = onAudioBitrateChange,
                                onImportLocalAudio = onImportLocalAudio,
                                onImportLocalFolder = onImportLocalFolder,
                                onOpenAudioDir = onOpenAudioDir,
                                onClearTempCache = onClearTempCache,
                                onImportCookies = onImportCookies,
                                onClearCookies = onClearCookies,
                                onUpdateYtdl = onUpdateYtdl,
                                onOpenStats = onOpenStats,
                                onExportStatsPoster = onExportStatsPoster,
                                onOpenLanSync = onOpenLanSync,
                                onExportBackupMeta = onExportBackupMeta,
                                onExportBackupFull = onExportBackupFull,
                                onImportBackup = onImportBackup,
                                onCheckUpdate = onCheckUpdate,
                        )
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

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun SettingsDragHandle(
        pal: MonetPalette,
        sheetState: SheetState,
        scope: CoroutineScope,
        dragOffsetY: Animatable<Float, AnimationVector1D>,
        onDismiss: () -> Unit,
) {
        val density = LocalDensity.current
        val dismissDistPx = with(density) { 88.dp.toPx() }
        val dismissVelPx = with(density) { 900.dp.toPx() }
        val latestDismiss by rememberUpdatedState(onDismiss)

        fun settleSheet(velocityY: Float) {
                val shouldClose = dragOffsetY.value >= dismissDistPx ||
                        velocityY >= dismissVelPx
                scope.launch {
                        if (shouldClose) {
                                sheetState.hide()
                                latestDismiss()
                        } else {
                                dragOffsetY.animateTo(
                                        0f,
                                        spring(stiffness = Spring.StiffnessMediumLow),
                                )
                        }
                }
        }

        // 纯视觉自定义顶部横条：仅此处响应下拉关闭，清除语义与长按提示避免弹出字符
        Box(
                contentAlignment = Alignment.Center,
                modifier = Modifier
                        .fillMaxWidth()
                        .height(34.dp)
                        .clearAndSetSemantics { }
                        .handleVerticalDrag(
                                onDragDelta = { dy ->
                                        val next = (dragOffsetY.value + dy)
                                                .coerceAtLeast(0f)
                                        scope.launch { dragOffsetY.snapTo(next) }
                                },
                                onRelease = ::settleSheet,
                                onCancel = { settleSheet(0f) },
                        ),
        ) {
                Box(
                        modifier = Modifier
                                .width(38.dp)
                                .height(4.dp)
                                .clip(CircleShape)
                                .background(
                                        pal.onSurfaceVariant.copy(alpha = 0.42f),
                                ),
                )
        }
}

private fun Modifier.handleVerticalDrag(
        onDragDelta: (Float) -> Unit,
        onRelease: (Float) -> Unit,
        onCancel: () -> Unit,
): Modifier {
        return pointerInput(Unit) {
                val tracker = VelocityTracker()
                detectVerticalDragGestures(
                        onDragStart = { tracker.resetTracking() },
                        onVerticalDrag = { ch, dy ->
                                ch.consume()
                                tracker.addPosition(ch.uptimeMillis, ch.position)
                                onDragDelta(dy)
                        },
                        onDragEnd = { onRelease(tracker.calculateVelocity().y) },
                        onDragCancel = onCancel,
                )
        }
}

@Composable
private fun SettingsContentColumn(
        settings: LumiSettings,
        pal: MonetPalette,
        trackCount: Int,
        totalLibraryBytes: Long,
        audioDirPath: String,
        tempCacheBytes: Long,
        optState: OptimizationUiState,
        sleepRemainingSec: Int,
        sleepSelectedMinutes: Int,
        hasCookies: Boolean,
        updatingYtdl: Boolean,
        checkingUpdate: Boolean,
        backupBusy: Boolean,
        lanSyncRunning: Boolean,
        onDarkModeChange: (Boolean) -> Unit,
        onSeedSelect: (RgbColor) -> Unit,
        onOpenColorPicker: () -> Unit,
        onPickWallpaper: () -> Unit,
        onCropWallpaper: () -> Unit,
        onClearWallpaper: () -> Unit,
        onAlphaPreview: (Float) -> Unit,
        onAlphaCommit: (Float) -> Unit,
        onCoverDynamicColorChange: (Boolean) -> Unit,
        onNowPlayingBlurBgChange: (Boolean) -> Unit,
        onCoverVinylSpinChange: (Boolean) -> Unit,
        onWavyRingEnabledChange: (Boolean) -> Unit,
        onAudioReactiveChange: (Boolean) -> Unit,
        onFloatingLyricBarChange: (Boolean) -> Unit,
        onFloatingLyricLockedChange: (Boolean) -> Unit,
        onAutoplayChange: (Boolean) -> Unit,
        onRememberPlaybackChange: (Boolean) -> Unit,
        onKeepScreenOnChange: (Boolean) -> Unit,
        onReplayGainChange: (Boolean) -> Unit,
        onEqEnabledChange: (Boolean) -> Unit,
        onEqPresetSelect: (Int) -> Unit,
        onCrossfadeMsChange: (Int) -> Unit,
        onSleepTimerSelect: (Int) -> Unit,
        onOptimizeAudioChange: (Boolean) -> Unit,
        onAudioBitrateChange: (Int) -> Unit,
        onImportLocalAudio: () -> Unit,
        onImportLocalFolder: () -> Unit,
        onOpenAudioDir: () -> Unit,
        onClearTempCache: () -> Unit,
        onImportCookies: () -> Unit,
        onClearCookies: () -> Unit,
        onUpdateYtdl: () -> Unit,
        onOpenStats: () -> Unit,
        onExportStatsPoster: () -> Unit,
        onOpenLanSync: () -> Unit,
        onExportBackupMeta: () -> Unit,
        onExportBackupFull: () -> Unit,
        onImportBackup: () -> Unit,
        onCheckUpdate: () -> Unit,
) {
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
                        onOpenColorPicker = onOpenColorPicker,
                        onPickWallpaper = onPickWallpaper,
                        onCropWallpaper = onCropWallpaper,
                        onClearWallpaper = onClearWallpaper,
                        onAlphaPreview = onAlphaPreview,
                        onAlphaCommit = onAlphaCommit,
                        onCoverDynamicColorChange = onCoverDynamicColorChange,
                )
                NowPlayingVisualCard(
                        settings = settings,
                        pal = pal,
                        onNowPlayingBlurBgChange = onNowPlayingBlurBgChange,
                        onCoverVinylSpinChange = onCoverVinylSpinChange,
                        onWavyRingEnabledChange = onWavyRingEnabledChange,
                        onAudioReactiveChange = onAudioReactiveChange,
                        onFloatingLyricBarChange = onFloatingLyricBarChange,
                        onFloatingLyricLockedChange = onFloatingLyricLockedChange,
                )
                PlaybackExperienceCard(
                        settings = settings,
                        sleepRemainingSec = sleepRemainingSec,
                        sleepSelectedMinutes = sleepSelectedMinutes,
                        pal = pal,
                        onAutoplayChange = onAutoplayChange,
                        onRememberPlaybackChange = onRememberPlaybackChange,
                        onKeepScreenOnChange = onKeepScreenOnChange,
                        onReplayGainChange = onReplayGainChange,
                        onEqEnabledChange = onEqEnabledChange,
                        onEqPresetSelect = onEqPresetSelect,
                        onCrossfadeMsChange = onCrossfadeMsChange,
                        onSleepTimerSelect = onSleepTimerSelect,
                )
                LibraryStorageCard(
                        settings = settings,
                        trackCount = trackCount,
                        totalBytes = totalLibraryBytes,
                        audioDirPath = audioDirPath,
                        tempCacheBytes = tempCacheBytes,
                        optState = optState,
                        pal = pal,
                        onOptimizeAudioChange = onOptimizeAudioChange,
                        onAudioBitrateChange = onAudioBitrateChange,
                        onImportLocalAudio = onImportLocalAudio,
                        onImportLocalFolder = onImportLocalFolder,
                        onOpenAudioDir = onOpenAudioDir,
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
                EcosystemMaintenanceCard(
                        pal = pal,
                        checkingUpdate = checkingUpdate,
                        backupBusy = backupBusy,
                        lanSyncRunning = lanSyncRunning,
                        onOpenStats = onOpenStats,
                        onExportStatsPoster = onExportStatsPoster,
                        onOpenLanSync = onOpenLanSync,
                        onExportBackupMeta = onExportBackupMeta,
                        onExportBackupFull = onExportBackupFull,
                        onImportBackup = onImportBackup,
                        onCheckUpdate = onCheckUpdate,
                )
                LicenseFooter(pal = pal)
        }
}

@Composable
private fun SettingsCard(
        title: String,
        pal: MonetPalette,
        content: @Composable () -> Unit,
) {
        val borderColor = pal.outlineVariant.copy(alpha = 0.5f)
        Surface(
                shape = RoundedCornerShape(20.dp),
                color = pal.surfaceLow,
                border = BorderStroke(1.dp, borderColor),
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
        onCropWallpaper: () -> Unit,
        onClearWallpaper: () -> Unit,
        onAlphaPreview: (Float) -> Unit,
        onAlphaCommit: (Float) -> Unit,
        onCoverDynamicColorChange: (Boolean) -> Unit,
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
                WallpaperActionRow(
                        hasWallpaper = settings.wallpaperPath.isNotEmpty(),
                        pal = pal,
                        onPickWallpaper = onPickWallpaper,
                        onCropWallpaper = onCropWallpaper,
                        onClearWallpaper = onClearWallpaper,
                )
                PanelAlphaSlider(
                        savedAlpha = settings.panelAlpha,
                        pal = pal,
                        onPreview = onAlphaPreview,
                        onCommit = onAlphaCommit,
                )
                SwitchRow(
                        title = "随封面自动 Monet 取色",
                        subtitle = "仅在歌曲播放页随封面动态变色，不影响曲库主页配色",
                        checked = settings.coverDynamicColor,
                        pal = pal,
                        onCheckedChange = onCoverDynamicColorChange,
                )
        }
}

@Composable
private fun NowPlayingVisualCard(
        settings: LumiSettings,
        pal: MonetPalette,
        onNowPlayingBlurBgChange: (Boolean) -> Unit,
        onCoverVinylSpinChange: (Boolean) -> Unit,
        onWavyRingEnabledChange: (Boolean) -> Unit,
        onAudioReactiveChange: (Boolean) -> Unit,
        onFloatingLyricBarChange: (Boolean) -> Unit,
        onFloatingLyricLockedChange: (Boolean) -> Unit,
) {
        SettingsCard(title = "全屏播放页与动效", pal = pal) {
                SwitchRow(
                        title = "封面氛围模糊背景",
                        subtitle = "在全屏播放页将当前歌曲封面柔化为沉浸光晕底图",
                        checked = settings.nowPlayingBlurBg,
                        pal = pal,
                        onCheckedChange = onNowPlayingBlurBgChange,
                )
                SwitchRow(
                        title = "圆形封面唱片旋转",
                        subtitle = "播放时大圆形封面缓慢旋转，暂停时平滑停住",
                        checked = settings.coverVinylSpin,
                        pal = pal,
                        onCheckedChange = onCoverVinylSpinChange,
                )
                SwitchRow(
                        title = "实时音频能量律动",
                        subtitle = "按 10Hz 离线能量包络实时律动波浪振幅（零麦克风权限、空闲 0% CPU）",
                        checked = settings.audioReactive,
                        pal = pal,
                        onCheckedChange = onAudioReactiveChange,
                )
                SwitchRow(
                        title = "桌面悬浮歌词",
                        subtitle = "在桌面与其他应用上方悬浮纯文字双语歌词（需悬浮窗权限，无背景无阴影）",
                        checked = settings.floatingLyricBar,
                        pal = pal,
                        onCheckedChange = onFloatingLyricBarChange,
                )
                if (settings.floatingLyricBar) {
                        SwitchRow(
                                title = "锁定桌面歌词（触摸穿透）",
                                subtitle = "开启后悬浮歌词不拦截触控，点击直接穿透至底层应用",
                                checked = settings.floatingLyricLocked,
                                pal = pal,
                                onCheckedChange = onFloatingLyricLockedChange,
                        )
                }
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(
                                text = "外圈进度环风格",
                                fontSize = 14.sp,
                                color = pal.onSurface,
                        )
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                                OptionPillChip(
                                        label = "动态波浪",
                                        selected = settings.wavyRingEnabled,
                                        pal = pal,
                                        onClick = { onWavyRingEnabledChange(true) },
                                        modifier = Modifier.weight(1f),
                                )
                                OptionPillChip(
                                        label = "极简圆环",
                                        selected = !settings.wavyRingEnabled,
                                        pal = pal,
                                        onClick = { onWavyRingEnabledChange(false) },
                                        modifier = Modifier.weight(1f),
                                )
                        }
                }
        }
}

@Composable
private fun WallpaperActionRow(
        hasWallpaper: Boolean,
        pal: MonetPalette,
        onPickWallpaper: () -> Unit,
        onCropWallpaper: () -> Unit,
        onClearWallpaper: () -> Unit,
) {
        val primaryColors = ButtonDefaults.buttonColors(
                containerColor = pal.primary,
                contentColor = pal.onPrimary,
        )
        val outlinedColors = ButtonDefaults.outlinedButtonColors(
                contentColor = pal.onSurface,
        )
        val compactPad = PaddingValues(horizontal = 10.dp, vertical = 0.dp)
        Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically,
        ) {
                Button(
                        onClick = onPickWallpaper,
                        shape = CircleShape,
                        colors = primaryColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .weight(1.35f)
                                .height(42.dp),
                ) {
                        Icon(
                                Icons.Rounded.Image,
                                contentDescription = null,
                                modifier = Modifier.size(16.dp),
                        )
                        Spacer(Modifier.width(4.dp))
                        Text(
                                text = "选择壁纸",
                                fontSize = 13.sp,
                                maxLines = 1,
                                softWrap = false,
                        )
                }
                OutlinedButton(
                        onClick = onCropWallpaper,
                        enabled = hasWallpaper,
                        shape = CircleShape,
                        border = BorderStroke(1.dp, pal.outlineVariant),
                        colors = outlinedColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .weight(0.75f)
                                .height(42.dp),
                ) {
                        Text(
                                text = "裁剪",
                                fontSize = 13.sp,
                                maxLines = 1,
                                softWrap = false,
                        )
                }
                OutlinedButton(
                        onClick = onClearWallpaper,
                        enabled = hasWallpaper,
                        shape = CircleShape,
                        border = BorderStroke(1.dp, pal.outlineVariant),
                        colors = outlinedColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .weight(0.9f)
                                .height(42.dp),
                ) {
                        Icon(
                                Icons.Rounded.DeleteOutline,
                                contentDescription = null,
                                modifier = Modifier.size(16.dp),
                        )
                        Spacer(Modifier.width(3.dp))
                        Text(
                                text = "清除",
                                fontSize = 13.sp,
                                maxLines = 1,
                                softWrap = false,
                        )
                }
        }
}

@Composable
private fun PanelAlphaSlider(
        savedAlpha: Float,
        pal: MonetPalette,
        onPreview: (Float) -> Unit,
        onCommit: (Float) -> Unit,
) {
        // 自绘 M3 Expressive 滑块：1:1 跟手、零重组抖动，松手后一次落盘持久化；
        // 不用 savedAlpha 作 remember key，避免首次提交后 pointerInput(Unit) 持有过期状态导致滑块冻结
        var localAlpha by remember {
                mutableFloatStateOf(savedAlpha.coerceIn(0.30f, 1.00f))
        }
        var dragging by remember { mutableStateOf(false) }
        LaunchedEffect(savedAlpha) {
                if (!dragging) {
                        localAlpha = savedAlpha.coerceIn(0.30f, 1.00f)
                }
        }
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
                val startCb by rememberUpdatedState<(Float) -> Unit>({ v ->
                        dragging = true
                        localAlpha = v
                        latestPreview(v)
                })
                val dragCb by rememberUpdatedState<(Float) -> Unit>({ v ->
                        localAlpha = v
                        latestPreview(v)
                })
                val finishCb by rememberUpdatedState<(Float) -> Unit>({ v ->
                        dragging = false
                        localAlpha = v
                        latestPreview(v)
                        latestCommit(v)
                })
                Canvas(
                        modifier = Modifier
                                .fillMaxWidth()
                                .height(36.dp)
                                .alphaSliderPointer(
                                        onStart = { v -> startCb(v) },
                                        onDrag = { v -> dragCb(v) },
                                        onFinish = { v -> finishCb(v) },
                                ),
                ) {
                        drawAlphaSliderTrack(
                                alpha = localAlpha,
                                thumbW = thumbW,
                                thumbH = thumbH,
                                pal = pal,
                        )
                }
        }
}

private fun Modifier.alphaSliderPointer(
        onStart: (Float) -> Unit,
        onDrag: (Float) -> Unit,
        onFinish: (Float) -> Unit,
): Modifier {
        return pointerInput(Unit) {
                val pad = 8.dp.toPx()
                awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        down.consume()
                        val w = size.width.toFloat()
                        var cur = alphaFromX(down.position.x, w, pad)
                        onStart(cur)
                        try {
                                while (true) {
                                        val ev = awaitPointerEvent()
                                        val ch = ev.changes.firstOrNull {
                                                it.id == down.id
                                        } ?: break
                                        if (!ch.pressed) {
                                                ch.consume()
                                                break
                                        }
                                        val next = alphaFromX(
                                                ch.position.x,
                                                w,
                                                pad,
                                        )
                                        if (abs(next - cur) > 0.001f) {
                                                cur = next
                                                onDrag(cur)
                                        }
                                        ch.consume()
                                }
                        } finally {
                                onFinish(cur)
                        }
                }
        }
}

private fun alphaFromX(x: Float, width: Float, pad: Float): Float {
        val span = (width - pad * 2f).coerceAtLeast(1f)
        val frac = ((x - pad) / span).coerceIn(0f, 1f)
        return 0.30f + frac * 0.70f
}

private fun DrawScope.drawAlphaSliderTrack(
        alpha: Float,
        thumbW: Dp,
        thumbH: Dp,
        pal: MonetPalette,
) {
        val pad = 8.dp.toPx()
        val cy = size.height * 0.5f
        val x0 = pad
        val x1 = size.width - pad
        val frac = ((alpha - 0.30f) / 0.70f).coerceIn(0f, 1f)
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
                        cornerRadius = CornerRadius(trackR, trackR),
                )
        }
        val rightX = hx + gap
        val rightW = (x1 - rightX).coerceAtLeast(0f)
        if (rightW > 0f) {
                drawRoundRect(
                        color = pal.surfaceHighest,
                        topLeft = Offset(rightX, cy - trackR),
                        size = Size(rightW, trackH),
                        cornerRadius = CornerRadius(trackR, trackR),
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
                cornerRadius = CornerRadius(tw * 0.5f, tw * 0.5f),
        )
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
                                icon = Icons.Rounded.LightMode,
                                onClick = { onSelect(false) },
                                modifier = Modifier.weight(1f),
                        )
                        SegmentHalf(
                                label = "深色",
                                selected = darkMode,
                                pal = pal,
                                icon = Icons.Rounded.DarkMode,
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
        icon: ImageVector,
        onClick: () -> Unit,
        modifier: Modifier = Modifier,
) {
        val bg = if (selected) pal.secondaryContainer else Color.Transparent
        val fg = if (selected) pal.onSecondaryContainer else pal.onSurfaceVariant
        val weight = if (selected) FontWeight.SemiBold else FontWeight.Normal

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
                        CompositionLocalProvider(LocalContentColor provides fg) {
                                Icon(
                                        imageVector = icon,
                                        contentDescription = null,
                                        modifier = Modifier.size(16.dp),
                                )
                                Text(text = label, fontSize = 14.sp, fontWeight = weight)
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
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(text = "主题色种子", fontSize = 14.sp, color = pal.onSurface)
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically,
                ) {
                        MonetEngine.presets.forEach { seed ->
                                PresetSeedSwatch(
                                        color = MonetEngine.swatchColor(seed, darkMode),
                                        active = current == seed,
                                        pal = pal,
                                        onClick = { onSelect(seed) },
                                )
                        }
                        RainbowSeedSwatch(
                                active = isCustom,
                                pal = pal,
                                onClick = onOpenColorPicker,
                        )
                }
        }
}

@Composable
private fun PresetSeedSwatch(
        color: Color,
        active: Boolean,
        pal: MonetPalette,
        onClick: () -> Unit,
) {
        SeedSwatchBall(active = active, pal = pal, onClick = onClick) {
                Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                                .size(30.dp)
                                .clip(CircleShape)
                                .background(color),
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

@Composable
private fun RainbowSeedSwatch(
        active: Boolean,
        pal: MonetPalette,
        onClick: () -> Unit,
) {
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
        val icon = if (active) Icons.Rounded.Check else Icons.Rounded.Palette
        // 第 6 颗彩虹渐变球：点击弹出自定义 HSV 取色盘
        SeedSwatchBall(active = active, pal = pal, onClick = onClick) {
                Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                                .size(30.dp)
                                .clip(CircleShape)
                                .background(rainbow),
                ) {
                        Icon(
                                imageVector = icon,
                                contentDescription = "自定义色盘",
                                tint = Color.White,
                                modifier = Modifier.size(16.dp),
                        )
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
        val ring = if (active) {
                Modifier.border(2.5.dp, pal.primary, CircleShape)
        } else {
                Modifier
        }
        Box(
                contentAlignment = Alignment.Center,
                modifier = Modifier
                        .size(40.dp)
                        .clip(CircleShape)
                        .then(ring)
                        .clickable(onClick = onClick),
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
        onRememberPlaybackChange: (Boolean) -> Unit,
        onKeepScreenOnChange: (Boolean) -> Unit,
        onReplayGainChange: (Boolean) -> Unit,
        onEqEnabledChange: (Boolean) -> Unit,
        onEqPresetSelect: (Int) -> Unit,
        onCrossfadeMsChange: (Int) -> Unit,
        onSleepTimerSelect: (Int) -> Unit,
) {
        val fades = listOf(0 to "关闭", 600 to "0.6s", 1500 to "1.5s", 3000 to "3.0s")
        SettingsCard(title = "播放体验", pal = pal) {
                SwitchRow(
                        title = "响度均衡 (ReplayGain)",
                        subtitle = "自动测算每首歌响度并统一音量基准，不同来源切歌不再忽大忽小",
                        checked = settings.replayGain,
                        pal = pal,
                        onCheckedChange = onReplayGainChange,
                )
                SwitchRow(
                        title = "原生 5 段均衡器 (EQ)",
                        subtitle = "直连系统 AudioEffect 均衡器，6 种音效预设即时生效",
                        checked = settings.eqEnabled,
                        pal = pal,
                        onCheckedChange = onEqEnabledChange,
                )
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                        ) {
                                EqPresets.labels.take(3).forEachIndexed { idx, lbl ->
                                        OptionPillChip(
                                                label = lbl,
                                                selected = settings.eqEnabled && settings.eqPreset == idx,
                                                pal = pal,
                                                onClick = { onEqPresetSelect(idx) },
                                                modifier = Modifier.weight(1f),
                                        )
                                }
                        }
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                        ) {
                                EqPresets.labels.drop(3).forEachIndexed { idx, lbl ->
                                        val pi = idx + 3
                                        OptionPillChip(
                                                label = lbl,
                                                selected = settings.eqEnabled && settings.eqPreset == pi,
                                                pal = pal,
                                                onClick = { onEqPresetSelect(pi) },
                                                modifier = Modifier.weight(1f),
                                        )
                                }
                        }
                }
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(text = "切歌柔和淡入", fontSize = 14.sp, color = pal.onSurface)
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                                fades.forEach { (ms, label) ->
                                        OptionPillChip(
                                                label = label,
                                                selected = settings.crossfadeMs == ms,
                                                pal = pal,
                                                onClick = { onCrossfadeMsChange(ms) },
                                                modifier = Modifier.weight(1f),
                                        )
                                }
                        }
                }
                SwitchRow(
                        title = "导入后自动播放",
                        subtitle = "视频转码或本地导入完成后立即播放",
                        checked = settings.autoplayImport,
                        pal = pal,
                        onCheckedChange = onAutoplayChange,
                )
                SwitchRow(
                        title = "记住上次播放位置",
                        subtitle = "重启应用时自动定位到上次聆听的曲目与进度",
                        checked = settings.rememberPlayback,
                        pal = pal,
                        onCheckedChange = onRememberPlaybackChange,
                )
                SwitchRow(
                        title = "保持屏幕常亮",
                        subtitle = "在播放界面展示壁纸与波浪进度时防止熄屏",
                        checked = settings.keepScreenOn,
                        pal = pal,
                        onCheckedChange = onKeepScreenOnChange,
                )
                SleepTimerSection(
                        sleepRemainingSec = sleepRemainingSec,
                        sleepSelectedMinutes = sleepSelectedMinutes,
                        pal = pal,
                        onSleepTimerSelect = onSleepTimerSelect,
                )
        }
}

@Composable
private fun SleepTimerSection(
        sleepRemainingSec: Int,
        sleepSelectedMinutes: Int,
        pal: MonetPalette,
        onSleepTimerSelect: (Int) -> Unit,
) {
        val timers = listOf(0 to "关闭", -1 to "播完本首", 15 to "15分", 30 to "30分", 60 to "60分")
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                        Text(text = "睡眠定时关闭", fontSize = 14.sp, color = pal.onSurface)
                        if (sleepSelectedMinutes == -1) {
                                Text(
                                        text = "播完本首暂停",
                                        fontSize = 13.sp,
                                        color = pal.primary,
                                )
                        } else if (sleepRemainingSec > 0) {
                                val m = sleepRemainingSec / 60
                                val s = sleepRemainingSec % 60
                                Text(
                                        text = "剩余 %02d:%02d".format(m, s),
                                        fontSize = 13.sp,
                                        fontFamily = FontFamily.Monospace,
                                        color = pal.primary,
                                )
                        }
                }
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                        timers.forEach { (mins, label) ->
                                val active = when (mins) {
                                        0 -> sleepRemainingSec == 0 && sleepSelectedMinutes == 0
                                        -1 -> sleepSelectedMinutes == -1
                                        else -> sleepRemainingSec > 0 && sleepSelectedMinutes == mins
                                }
                                OptionPillChip(
                                        label = label,
                                        selected = active,
                                        pal = pal,
                                        onClick = { onSleepTimerSelect(mins) },
                                        modifier = Modifier.weight(1f),
                                )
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
        val colors = SwitchDefaults.colors(
                checkedThumbColor = pal.onPrimary,
                checkedTrackColor = pal.primary,
                uncheckedThumbColor = pal.outline,
                uncheckedTrackColor = pal.surfaceHighest,
                uncheckedBorderColor = pal.outline,
        )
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
                        Text(text = title, fontSize = 14.sp, color = pal.onSurface)
                        Text(
                                text = subtitle,
                                fontSize = 12.sp,
                                color = pal.onSurfaceVariant,
                        )
                }
                Switch(
                        checked = checked,
                        onCheckedChange = onCheckedChange,
                        colors = colors,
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
        val fg = if (selected) pal.onSecondaryContainer else pal.onSurfaceVariant
        val border = if (selected) {
                BorderStroke(1.2.dp, pal.primary)
        } else {
                BorderStroke(1.dp, pal.outlineVariant.copy(alpha = 0.5f))
        }
        val weight = if (selected) FontWeight.SemiBold else FontWeight.Normal

        Surface(
                onClick = onClick,
                shape = CircleShape,
                color = bg,
                contentColor = fg,
                border = border,
                modifier = modifier.height(34.dp),
        ) {
                Box(contentAlignment = Alignment.Center) {
                        Text(text = label, fontSize = 12.sp, fontWeight = weight)
                }
        }
}

@Composable
private fun LibraryStorageCard(
        settings: LumiSettings,
        trackCount: Int,
        totalBytes: Long,
        audioDirPath: String,
        tempCacheBytes: Long,
        optState: OptimizationUiState,
        pal: MonetPalette,
        onOptimizeAudioChange: (Boolean) -> Unit,
        onAudioBitrateChange: (Int) -> Unit,
        onImportLocalAudio: () -> Unit,
        onImportLocalFolder: () -> Unit,
        onOpenAudioDir: () -> Unit,
        onClearTempCache: () -> Unit,
) {
        val liveBytes = if (optState.running) {
                (totalBytes - optState.inFlightSavedBytes).coerceAtLeast(0L)
        } else {
                totalBytes
        }
        val mb = "%.1f".format(liveBytes / (1024.0 * 1024.0))
        val bitrates = listOf(
                128 to "128k 省空间",
                192 to "192k 均衡",
                256 to "256k 高音质",
        )

        SettingsCard(title = "本地曲库与存储", pal = pal) {
                LibraryStatsHeader(trackCount, mb, audioDirPath, pal)
                SwitchRow(
                        title = "自动优化曲库体积",
                        subtitle = "将大体积无损自动转码为高兼容 M4A（已优化曲目不重复处理）",
                        checked = settings.optimizeAudio,
                        pal = pal,
                        onCheckedChange = onOptimizeAudioChange,
                )
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(
                                text = "压缩目标音质",
                                fontSize = 14.sp,
                                color = pal.onSurface,
                        )
                        Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                        ) {
                                bitrates.forEach { (kbps, label) ->
                                        OptionPillChip(
                                                label = label,
                                                selected = settings.audioBitrateKbps == kbps,
                                                pal = pal,
                                                onClick = { onAudioBitrateChange(kbps) },
                                                modifier = Modifier.weight(1f),
                                        )
                                }
                        }
                }
                if (optState.running && optState.totalCount > 0) {
                        OptimizationProgressBlock(optState, pal)
                }
                StorageActionButtons(
                        pal = pal,
                        tempCacheBytes = tempCacheBytes,
                        onImportLocalAudio = onImportLocalAudio,
                        onImportLocalFolder = onImportLocalFolder,
                        onOpenAudioDir = onOpenAudioDir,
                        onClearTempCache = onClearTempCache,
                )
        }
}

@Composable
private fun LibraryStatsHeader(
        trackCount: Int,
        sizeMbText: String,
        audioDirPath: String,
        pal: MonetPalette,
) {
        Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                        Text(text = "当前曲库统计", fontSize = 14.sp, color = pal.onSurface)
                        Text(
                                text = "$trackCount 首 · $sizeMbText MB",
                                fontSize = 13.sp,
                                fontFamily = FontFamily.Monospace,
                                color = pal.onSurfaceVariant,
                        )
                }
                if (audioDirPath.isNotEmpty()) {
                        Text(
                                text = audioDirPath,
                                fontSize = 11.sp,
                                color = pal.onSurfaceVariant,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                        )
                }
        }
}

@Composable
private fun OptimizationProgressBlock(
        optState: OptimizationUiState,
        pal: MonetPalette,
) {
        val overall = ((optState.doneCount + optState.currentFraction) /
                optState.totalCount.toFloat()).coerceIn(0f, 1f)
        val savedMb = "%.1f".format(optState.bytesSaved / (1024.0 * 1024.0))
        val curIdx = (optState.doneCount + 1).coerceAtMost(optState.totalCount)

        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                        Text(
                                text = "正在优化体积 ($curIdx/${optState.totalCount}): ${optState.currentTitle}",
                                fontSize = 12.sp,
                                color = pal.primary,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                                modifier = Modifier
                                        .weight(1f)
                                        .padding(end = 8.dp),
                        )
                        Text(
                                text = "已省 $savedMb MB",
                                fontSize = 12.sp,
                                fontFamily = FontFamily.Monospace,
                                color = pal.primary,
                        )
                }
                LinearProgressIndicator(
                        progress = { overall },
                        color = pal.primary,
                        trackColor = pal.surfaceHighest,
                        strokeCap = StrokeCap.Round,
                        modifier = Modifier
                                .fillMaxWidth()
                                .height(6.dp)
                                .clip(CircleShape),
                )
        }
}

@Composable
private fun StorageActionButtons(
        pal: MonetPalette,
        tempCacheBytes: Long,
        onImportLocalAudio: () -> Unit,
        onImportLocalFolder: () -> Unit,
        onOpenAudioDir: () -> Unit,
        onClearTempCache: () -> Unit,
) {
        val tonalColors = ButtonDefaults.filledTonalButtonColors(
                containerColor = pal.secondaryContainer,
                contentColor = pal.onSecondaryContainer,
        )
        val outlinedColors = ButtonDefaults.outlinedButtonColors(
                contentColor = pal.onSurface,
        )
        val border = BorderStroke(1.dp, pal.outlineVariant)
        val cacheSizeText = formatCacheSize(tempCacheBytes)
        val compactPad = PaddingValues(horizontal = 10.dp, vertical = 0.dp)

        Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
                FilledTonalButton(
                        onClick = onImportLocalAudio,
                        shape = CircleShape,
                        colors = tonalColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .weight(1f)
                                .height(42.dp),
                ) {
                        Icon(
                                Icons.Rounded.AudioFile,
                                contentDescription = null,
                                modifier = Modifier.size(16.dp),
                        )
                        Spacer(Modifier.width(4.dp))
                        Text("导入单曲", fontSize = 13.sp, maxLines = 1, softWrap = false)
                }
                FilledTonalButton(
                        onClick = onImportLocalFolder,
                        shape = CircleShape,
                        colors = tonalColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .weight(1f)
                                .height(42.dp),
                ) {
                        Icon(
                                Icons.Rounded.FolderOpen,
                                contentDescription = null,
                                modifier = Modifier.size(16.dp),
                        )
                        Spacer(Modifier.width(4.dp))
                        Text("整夹扫描导入", fontSize = 13.sp, maxLines = 1, softWrap = false)
                }
        }
        Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
                OutlinedButton(
                        onClick = onOpenAudioDir,
                        shape = CircleShape,
                        border = border,
                        colors = outlinedColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .weight(0.92f)
                                .height(42.dp),
                ) {
                        Icon(
                                Icons.Rounded.FolderOpen,
                                contentDescription = null,
                                modifier = Modifier.size(16.dp),
                        )
                        Spacer(Modifier.width(4.dp))
                        Text(
                                text = "打开目录",
                                fontSize = 13.sp,
                                maxLines = 1,
                                softWrap = false,
                        )
                }
                OutlinedButton(
                        onClick = onClearTempCache,
                        shape = CircleShape,
                        border = border,
                        colors = outlinedColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .weight(1.08f)
                                .height(42.dp),
                ) {
                        Icon(
                                Icons.Rounded.CleaningServices,
                                contentDescription = null,
                                modifier = Modifier.size(16.dp),
                        )
                        Spacer(Modifier.width(4.dp))
                        Text(
                                text = "清缓存 ($cacheSizeText)",
                                fontSize = 13.sp,
                                maxLines = 1,
                                softWrap = false,
                                overflow = TextOverflow.Ellipsis,
                        )
                }
        }
}

internal fun formatCacheSize(bytes: Long): String {
        val safe = bytes.coerceAtLeast(0L)
        if (safe == 0L) {
                return "0 B"
        }
        if (safe < 1024L) {
                return "$safe B"
        }
        if (safe < 1024L * 1024L) {
                return "%.1f KB".format(safe / 1024.0)
        }
        if (safe < 1024L * 1024L * 1024L) {
                return "%.1f MB".format(safe / (1024.0 * 1024.0))
        }
        return "%.2f GB".format(safe / (1024.0 * 1024.0 * 1024.0))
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
                CookiesActionRow(
                        pal = pal,
                        hasCookies = hasCookies,
                        onImportCookies = onImportCookies,
                        onClearCookies = onClearCookies,
                )
                UpdateYtdlButton(
                        pal = pal,
                        updatingYtdl = updatingYtdl,
                        onUpdateYtdl = onUpdateYtdl,
                )
        }
}

@Composable
private fun CookiesActionRow(
        pal: MonetPalette,
        hasCookies: Boolean,
        onImportCookies: () -> Unit,
        onClearCookies: () -> Unit,
) {
        val tonalColors = ButtonDefaults.filledTonalButtonColors(
                containerColor = pal.secondaryContainer,
                contentColor = pal.onSecondaryContainer,
        )
        val outlinedColors = ButtonDefaults.outlinedButtonColors(
                contentColor = pal.onSurface,
        )
        val label = if (hasCookies) "更换 cookies.txt" else "导入 cookies.txt"

        val compactPad = PaddingValues(horizontal = 12.dp, vertical = 0.dp)
        Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
                FilledTonalButton(
                        onClick = onImportCookies,
                        shape = CircleShape,
                        colors = tonalColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .weight(1f)
                                .height(42.dp),
                ) {
                        Icon(
                                Icons.Rounded.Cookie,
                                contentDescription = null,
                                modifier = Modifier.size(17.dp),
                        )
                        Spacer(Modifier.width(5.dp))
                        Text(
                                text = label,
                                fontSize = 13.sp,
                                maxLines = 1,
                                softWrap = false,
                        )
                }
                if (hasCookies) {
                        OutlinedButton(
                                onClick = onClearCookies,
                                shape = CircleShape,
                                border = BorderStroke(1.dp, pal.outlineVariant),
                                colors = outlinedColors,
                                contentPadding = compactPad,
                                modifier = Modifier.height(42.dp),
                        ) {
                                Text(
                                        text = "清除",
                                        fontSize = 13.sp,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                }
        }
}

@Composable
private fun UpdateYtdlButton(
        pal: MonetPalette,
        updatingYtdl: Boolean,
        onUpdateYtdl: () -> Unit,
) {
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
                        return@OutlinedButton
                }
                Icon(
                        Icons.Rounded.SystemUpdate,
                        contentDescription = null,
                        modifier = Modifier.size(18.dp),
                )
                Spacer(Modifier.width(6.dp))
                Text("在线更新 yt-dlp 解析组件")
        }
}

@Composable
private fun EcosystemMaintenanceCard(
        pal: MonetPalette,
        checkingUpdate: Boolean,
        backupBusy: Boolean,
        lanSyncRunning: Boolean,
        onOpenStats: () -> Unit,
        onExportStatsPoster: () -> Unit,
        onOpenLanSync: () -> Unit,
        onExportBackupMeta: () -> Unit,
        onExportBackupFull: () -> Unit,
        onImportBackup: () -> Unit,
        onCheckUpdate: () -> Unit,
) {
        val tonalColors = ButtonDefaults.filledTonalButtonColors(
                containerColor = pal.secondaryContainer,
                contentColor = pal.onSecondaryContainer,
        )
        val outlinedColors = ButtonDefaults.outlinedButtonColors(
                contentColor = pal.onSurface,
        )
        val border = BorderStroke(1.dp, pal.outlineVariant)

        val compactPad = PaddingValues(horizontal = 10.dp, vertical = 0.dp)

        SettingsCard(title = "跨端生态、统计与维护", pal = pal) {
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                        FilledTonalButton(
                                onClick = onOpenStats,
                                shape = CircleShape,
                                colors = tonalColors,
                                contentPadding = compactPad,
                                modifier = Modifier
                                        .weight(1f)
                                        .height(42.dp),
                        ) {
                                Icon(
                                        Icons.Rounded.BarChart,
                                        contentDescription = null,
                                        modifier = Modifier.size(16.dp),
                                )
                                Spacer(Modifier.width(4.dp))
                                Text(
                                        text = "听歌足迹",
                                        fontSize = 12.sp,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                        FilledTonalButton(
                                onClick = onExportStatsPoster,
                                shape = CircleShape,
                                colors = tonalColors,
                                contentPadding = compactPad,
                                modifier = Modifier
                                        .weight(1f)
                                        .height(42.dp),
                        ) {
                                Text(
                                        text = "足迹海报",
                                        fontSize = 12.sp,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                        FilledTonalButton(
                                onClick = onOpenLanSync,
                                shape = CircleShape,
                                colors = tonalColors,
                                contentPadding = compactPad,
                                modifier = Modifier
                                        .weight(1f)
                                        .height(42.dp),
                        ) {
                                Icon(
                                        Icons.Rounded.Sync,
                                        contentDescription = null,
                                        modifier = Modifier.size(16.dp),
                                )
                                Spacer(Modifier.width(4.dp))
                                Text(
                                        text = if (lanSyncRunning) "同步中" else "局域网同步",
                                        fontSize = 12.sp,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                }
                Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                        OutlinedButton(
                                onClick = onExportBackupMeta,
                                enabled = !backupBusy,
                                shape = CircleShape,
                                border = border,
                                colors = outlinedColors,
                                contentPadding = compactPad,
                                modifier = Modifier
                                        .weight(1f)
                                        .height(42.dp),
                        ) {
                                Icon(
                                        Icons.Rounded.Backup,
                                        contentDescription = null,
                                        modifier = Modifier.size(16.dp),
                                )
                                Spacer(Modifier.width(4.dp))
                                Text(
                                        text = "轻量备份",
                                        fontSize = 13.sp,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                        OutlinedButton(
                                onClick = onExportBackupFull,
                                enabled = !backupBusy,
                                shape = CircleShape,
                                border = border,
                                colors = outlinedColors,
                                contentPadding = compactPad,
                                modifier = Modifier
                                        .weight(1f)
                                        .height(42.dp),
                        ) {
                                Icon(
                                        Icons.Rounded.Backup,
                                        contentDescription = null,
                                        modifier = Modifier.size(16.dp),
                                )
                                Spacer(Modifier.width(4.dp))
                                Text(
                                        text = "完整备份",
                                        fontSize = 13.sp,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                }
                OutlinedButton(
                        onClick = onImportBackup,
                        enabled = !backupBusy,
                        shape = CircleShape,
                        border = border,
                        colors = outlinedColors,
                        contentPadding = compactPad,
                        modifier = Modifier
                                .fillMaxWidth()
                                .height(42.dp),
                ) {
                        Icon(
                                Icons.Rounded.Restore,
                                contentDescription = null,
                                modifier = Modifier.size(17.dp),
                        )
                        Spacer(Modifier.width(6.dp))
                        Text(
                                text = "从 .lumibak 恢复备份",
                                fontSize = 13.sp,
                                maxLines = 1,
                                softWrap = false,
                        )
                }
                OutlinedButton(
                        onClick = onCheckUpdate,
                        enabled = !checkingUpdate,
                        shape = CircleShape,
                        border = border,
                        colors = outlinedColors,
                        modifier = Modifier.fillMaxWidth(),
                ) {
                        if (checkingUpdate) {
                                CircularProgressIndicator(
                                        strokeWidth = 2.dp,
                                        color = pal.primary,
                                        modifier = Modifier.size(16.dp),
                                )
                                Spacer(Modifier.width(8.dp))
                                Text("正在检测官方服务器版本…")
                        } else {
                                Icon(
                                        Icons.Rounded.Update,
                                        contentDescription = null,
                                        modifier = Modifier.size(18.dp),
                                )
                                Spacer(Modifier.width(6.dp))
                                Text("检查官方服务器更新")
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
