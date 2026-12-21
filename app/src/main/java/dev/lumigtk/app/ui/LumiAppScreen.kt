/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.gestures.detectDragGesturesAfterLongPress
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.PlaylistPlay
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.Download
import androidx.compose.material.icons.rounded.KeyboardArrowDown
import androidx.compose.material.icons.rounded.KeyboardArrowUp
import androidx.compose.material.icons.rounded.MoreVert
import androidx.compose.material.icons.rounded.MusicNote
import androidx.compose.material.icons.rounded.Pause
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.Repeat
import androidx.compose.material.icons.rounded.RepeatOne
import androidx.compose.material.icons.rounded.Shuffle
import androidx.compose.material.icons.rounded.SkipNext
import androidx.compose.material.icons.rounded.SkipPrevious
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.zIndex
import coil.compose.AsyncImage
import dev.lumigtk.app.model.PlayMode
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.player.LumiUiState
import dev.lumigtk.app.theme.MonetEngine
import dev.lumigtk.app.theme.MonetPalette
import java.io.File

/**
 * LumiGTK 主界面：全屏壁纸 + 半透明顶栏 + 20dp 曲库卡片 +
 * 24dp M3 Expressive 底部播放卡片（波浪进度条、正圆播放键、M3 模式浮层菜单）。
 */
@Composable
fun LumiAppScreen(
        state: LumiUiState,
        onReadClipboard: () -> String,
        onImportText: (String) -> Boolean,
        onPickLocalAudio: () -> Unit,
        onPickWallpaper: () -> Unit,
        onClearWallpaper: () -> Unit,
        onImportCookies: () -> Unit,
        onClearCookies: () -> Unit,
        onUpdateYtdl: () -> Unit,
        onPlayTrackAt: (Int) -> Unit,
        onReorderTracks: (Int, Int) -> Unit,
        onTogglePlay: () -> Unit,
        onPrev: () -> Unit,
        onNext: () -> Unit,
        onSeekMute: (Boolean) -> Unit,
        onSeekTo: (Long) -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
        onDarkModeChange: (Boolean) -> Unit,
        onSeedSelect: (RgbColor) -> Unit,
        onAlphaChange: (Float) -> Unit,
        onAutoplayChange: (Boolean) -> Unit,
        onSpeedChange: (Float) -> Unit,
        onKeepScreenOnChange: (Boolean) -> Unit,
        onSleepTimerSelect: (Int) -> Unit,
        onClearTempCache: () -> Unit,
        onRenameTrack: (TrackItem, String) -> Unit,
        onDeleteTrack: (TrackItem) -> Unit,
        onShareTrack: (TrackItem) -> Unit,
) {
        val basePal = remember(
                state.settings.darkMode,
                state.settings.seedColor,
        ) {
                MonetEngine.computePalette(state.settings)
        }
        val scheme = remember(basePal, state.settings.darkMode) {
                basePal.toColorScheme(state.settings.darkMode)
        }
        // 使用 lambda 推迟到绘制阶段读取透明度，拖动滑块时整树零重组
        val previewAlpha = remember(state.settings.panelAlpha) {
                mutableFloatStateOf(state.settings.panelAlpha)
        }
        val alphaProvider = remember(previewAlpha) {
                { previewAlpha.floatValue.coerceIn(0.3f, 1.0f) }
        }
        var showSettings by remember { mutableStateOf(false) }
        var showImportDialog by remember { mutableStateOf(false) }
        var actionTrack by remember { mutableStateOf<TrackItem?>(null) }
        var renameTarget by remember { mutableStateOf<TrackItem?>(null) }
        var deleteTarget by remember { mutableStateOf<TrackItem?>(null) }

        MaterialTheme(colorScheme = scheme) {
                Box(
                        modifier = Modifier
                                .fillMaxSize()
                                .background(basePal.surface),
                ) {
                        if (state.settings.wallpaperPath.isNotEmpty()) {
                                AsyncImage(
                                        model = File(
                                                state.settings.wallpaperPath,
                                        ),
                                        contentDescription = null,
                                        contentScale = ContentScale.Crop,
                                        modifier = Modifier.fillMaxSize(),
                                )
                        }

                        Column(modifier = Modifier.fillMaxSize()) {
                                TopBrandBar(
                                        pal = basePal,
                                        alphaProvider = alphaProvider,
                                        importing = state.importState.importing,
                                        onOpenSettings = { showSettings = true },
                                        onQuickImport = {
                                                val clip = onReadClipboard()
                                                val ok = onImportText(clip)
                                                if (!ok) {
                                                        showImportDialog = true
                                                }
                                        },
                                        onOpenImportDialog = {
                                                showImportDialog = true
                                        },
                                )
                                TrackListCard(
                                        tracks = state.tracks,
                                        currentPath = state.currentTrackPath,
                                        pal = basePal,
                                        alphaProvider = alphaProvider,
                                        onPlayTrackAt = onPlayTrackAt,
                                        onReorderTracks = onReorderTracks,
                                        onOpenTrackMenu = { actionTrack = it },
                                        modifier = Modifier
                                                .weight(1f)
                                                .fillMaxWidth()
                                                .padding(
                                                        horizontal = 14.dp,
                                                        vertical = 10.dp,
                                                ),
                                )
                                BottomPlayerCard(
                                        state = state,
                                        pal = basePal,
                                        alphaProvider = alphaProvider,
                                        onTogglePlay = onTogglePlay,
                                        onPrev = onPrev,
                                        onNext = onNext,
                                        onSeekMute = onSeekMute,
                                        onSeekTo = onSeekTo,
                                        onPlayModeChange = onPlayModeChange,
                                )
                        }
                }

                if (showSettings) {
                        val totalBytes = remember(state.tracks) {
                                state.tracks.sumOf { it.sizeBytes }
                        }
                        SettingsSheet(
                                settings = state.settings,
                                pal = basePal,
                                trackCount = state.tracks.size,
                                totalLibraryBytes = totalBytes,
                                sleepRemainingSec = state.sleepRemainingSec,
                                sleepSelectedMinutes =
                                        state.sleepSelectedMinutes,
                                hasCookies = state.hasCookies,
                                updatingYtdl = state.updatingYtdl,
                                onDismiss = { showSettings = false },
                                onDarkModeChange = onDarkModeChange,
                                onSeedSelect = onSeedSelect,
                                onPickWallpaper = onPickWallpaper,
                                onClearWallpaper = onClearWallpaper,
                                onAlphaPreview = {
                                        previewAlpha.floatValue = it
                                },
                                onAlphaCommit = { v ->
                                        previewAlpha.floatValue = v
                                        onAlphaChange(v)
                                },
                                onAutoplayChange = onAutoplayChange,
                                onSpeedChange = onSpeedChange,
                                onKeepScreenOnChange = onKeepScreenOnChange,
                                onSleepTimerSelect = onSleepTimerSelect,
                                onImportLocalAudio = {
                                        showSettings = false
                                        onPickLocalAudio()
                                },
                                onClearTempCache = onClearTempCache,
                                onImportCookies = onImportCookies,
                                onClearCookies = onClearCookies,
                                onUpdateYtdl = onUpdateYtdl,
                        )
                }

                if (showImportDialog) {
                        ImportLinkDialog(
                                initialText = "",
                                pal = basePal,
                                onReadClipboard = onReadClipboard,
                                onConfirmUrl = { txt ->
                                        if (onImportText(txt)) {
                                                showImportDialog = false
                                        }
                                },
                                onPickLocalAudio = onPickLocalAudio,
                                onDismiss = { showImportDialog = false },
                        )
                }

                actionTrack?.let { trk ->
                        TrackActionSheet(
                                track = trk,
                                pal = basePal,
                                onRename = { renameTarget = trk },
                                onShare = { onShareTrack(trk) },
                                onDelete = { deleteTarget = trk },
                                onDismiss = { actionTrack = null },
                        )
                }

                renameTarget?.let { trk ->
                        RenameTrackDialog(
                                track = trk,
                                pal = basePal,
                                onConfirm = { name ->
                                        onRenameTrack(trk, name)
                                        renameTarget = null
                                },
                                onDismiss = { renameTarget = null },
                        )
                }

                deleteTarget?.let { trk ->
                        DeleteTrackDialog(
                                track = trk,
                                pal = basePal,
                                onConfirm = {
                                        onDeleteTrack(trk)
                                        deleteTarget = null
                                },
                                onDismiss = { deleteTarget = null },
                        )
                }
        }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun TopBrandBar(
        pal: MonetPalette,
        alphaProvider: () -> Float,
        importing: Boolean,
        onOpenSettings: () -> Unit,
        onQuickImport: () -> Unit,
        onOpenImportDialog: () -> Unit,
) {
        Box(
                modifier = Modifier
                        .fillMaxWidth()
                        .drawBehind {
                                drawRect(
                                        pal.surfaceContainer.copy(
                                                alpha = alphaProvider(),
                                        ),
                                )
                        },
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier
                                .fillMaxWidth()
                                .statusBarsPadding()
                                .padding(horizontal = 12.dp, vertical = 8.dp),
                ) {
                        // 点击左上角 LumiGTK 品牌区直接打开设置
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement =
                                        Arrangement.spacedBy(10.dp),
                                modifier = Modifier
                                        .clip(CircleShape)
                                        .clickable(onClick = onOpenSettings)
                                        .padding(
                                                start = 4.dp,
                                                end = 12.dp,
                                                top = 4.dp,
                                                bottom = 4.dp,
                                        ),
                        ) {
                                Box(
                                        contentAlignment = Alignment.Center,
                                        modifier = Modifier
                                                .size(34.dp)
                                                .clip(CircleShape)
                                                .background(
                                                        pal.primaryContainer,
                                                ),
                                ) {
                                        Icon(
                                                imageVector =
                                                        Icons.Rounded.MusicNote,
                                                contentDescription = "打开设置",
                                                tint = pal.onPrimaryContainer,
                                                modifier = Modifier.size(19.dp),
                                        )
                                }
                                Text(
                                        text = "LumiGTK",
                                        fontSize = 18.sp,
                                        fontWeight = FontWeight.SemiBold,
                                        color = pal.onSurface,
                                )
                        }

                        // 短按优先读取剪贴板一键导入，长按直接打开导入对话框
                        Surface(
                                shape = CircleShape,
                                color = pal.primary,
                                contentColor = pal.onPrimary,
                                modifier = Modifier
                                        .clip(CircleShape)
                                        .combinedClickable(
                                                enabled = !importing,
                                                onClick = onQuickImport,
                                                onLongClick = onOpenImportDialog,
                                        ),
                        ) {
                                Row(
                                        verticalAlignment =
                                                Alignment.CenterVertically,
                                        horizontalArrangement =
                                                Arrangement.spacedBy(6.dp),
                                        modifier = Modifier.padding(
                                                horizontal = 16.dp,
                                                vertical = 8.dp,
                                        ),
                                ) {
                                        Icon(
                                                imageVector =
                                                        Icons.Rounded.Download,
                                                contentDescription = null,
                                                modifier = Modifier.size(18.dp),
                                        )
                                        Text(
                                                text = if (importing) {
                                                        "导入中"
                                                } else {
                                                        "导入"
                                                },
                                                fontSize = 14.sp,
                                                fontWeight = FontWeight.Medium,
                                        )
                                }
                        }
                }
        }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun TrackListCard(
        tracks: List<TrackItem>,
        currentPath: String,
        pal: MonetPalette,
        alphaProvider: () -> Float,
        onPlayTrackAt: (Int) -> Unit,
        onReorderTracks: (Int, Int) -> Unit,
        onOpenTrackMenu: (TrackItem) -> Unit,
        modifier: Modifier = Modifier,
) {
        val cardShape = RoundedCornerShape(20.dp)
        val listState = rememberLazyListState()
        val haptic = LocalHapticFeedback.current
        var draggedKey by remember { mutableStateOf<String?>(null) }
        var dragDeltaY by remember { mutableFloatStateOf(0f) }
        val latestTracks by rememberUpdatedState(tracks)
        val latestReorder by rememberUpdatedState(onReorderTracks)

        Box(
                modifier = modifier
                        .clip(cardShape)
                        .drawBehind {
                                drawRect(
                                        pal.surfaceLow.copy(
                                                alpha = alphaProvider(),
                                        ),
                                )
                        }
                        .border(
                                1.dp,
                                pal.outlineVariant.copy(alpha = 0.42f),
                                cardShape,
                        ),
        ) {
                if (tracks.isEmpty()) {
                        Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                        .fillMaxSize()
                                        .padding(24.dp),
                        ) {
                                Text(
                                        text = "曲库为空：复制 B 站 / 抖音 / 快手链接后点击右上角“导入”，或在对应 App 中直接分享到 LumiGTK",
                                        color = pal.onSurfaceVariant,
                                        fontSize = 14.sp,
                                        textAlign = TextAlign.Center,
                                        lineHeight = 22.sp,
                                )
                        }
                } else {
                        LazyColumn(
                                state = listState,
                                contentPadding = PaddingValues(10.dp),
                                verticalArrangement = Arrangement.spacedBy(4.dp),
                                modifier = Modifier.fillMaxSize(),
                        ) {
                                itemsIndexed(
                                        items = tracks,
                                        key = { _, item -> item.path },
                                ) { idx, track ->
                                        val active = track.path == currentPath
                                        val isDragged = draggedKey == track.path
                                        TrackRow(
                                                track = track,
                                                active = active,
                                                isDragged = isDragged,
                                                dragOffsetY = if (isDragged) {
                                                        dragDeltaY
                                                } else {
                                                        0f
                                                },
                                                pal = pal,
                                                onClick = { onPlayTrackAt(idx) },
                                                onMenu = {
                                                        onOpenTrackMenu(track)
                                                },
                                                onDragStart = {
                                                        haptic.performHapticFeedback(
                                                                HapticFeedbackType
                                                                        .LongPress,
                                                        )
                                                        draggedKey = track.path
                                                        dragDeltaY = 0f
                                                },
                                                onDragBy = { dy ->
                                                        dragDeltaY += dy
                                                        val info = listState
                                                                .layoutInfo
                                                                .visibleItemsInfo
                                                        val cur = info.firstOrNull {
                                                                it.key ==
                                                                        draggedKey
                                                        } ?: return@TrackRow
                                                        val midY = cur.offset +
                                                                cur.size * 0.5f +
                                                                dragDeltaY
                                                        val target = info
                                                                .firstOrNull {
                                                                        it.key !=
                                                                                cur.key &&
                                                                                midY >=
                                                                                it.offset &&
                                                                                midY <=
                                                                                it.offset +
                                                                                it.size
                                                                }
                                                        if (target != null &&
                                                                cur.index in
                                                                latestTracks.indices &&
                                                                target.index in
                                                                latestTracks.indices
                                                        ) {
                                                                val shift =
                                                                        target.offset -
                                                                                cur.offset
                                                                latestReorder(
                                                                        cur.index,
                                                                        target.index,
                                                                )
                                                                dragDeltaY -=
                                                                        shift.toFloat()
                                                        }
                                                },
                                                onDragEnd = {
                                                        draggedKey = null
                                                        dragDeltaY = 0f
                                                },
                                                modifier = if (isDragged) {
                                                        Modifier
                                                } else {
                                                        Modifier.animateItem()
                                                },
                                        )
                                }
                        }
                }
        }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun TrackRow(
        track: TrackItem,
        active: Boolean,
        isDragged: Boolean,
        dragOffsetY: Float,
        pal: MonetPalette,
        onClick: () -> Unit,
        onMenu: () -> Unit,
        onDragStart: () -> Unit,
        onDragBy: (Float) -> Unit,
        onDragEnd: () -> Unit,
        modifier: Modifier = Modifier,
) {
        val latestMenu by rememberUpdatedState(onMenu)
        val latestStart by rememberUpdatedState(onDragStart)
        val latestBy by rememberUpdatedState(onDragBy)
        val latestEnd by rememberUpdatedState(onDragEnd)

        val bg = when {
                isDragged -> pal.surfaceHigh.copy(alpha = 0.96f)
                active -> pal.secondaryContainer.copy(alpha = 0.90f)
                else -> Color.Transparent
        }
        val fg = if (active && !isDragged) {
                pal.onSecondaryContainer
        } else {
                pal.onSurface
        }

        Row(
                verticalAlignment = Alignment.CenterVertically,
                modifier = modifier
                        .fillMaxWidth()
                        .zIndex(if (isDragged) 2f else 0f)
                        .graphicsLayer {
                                translationY = dragOffsetY
                                val sc = if (isDragged) 1.02f else 1f
                                scaleX = sc
                                scaleY = sc
                        }
                        .clip(CircleShape)
                        .background(bg)
                        .then(
                                if (isDragged) {
                                        Modifier.border(
                                                1.5.dp,
                                                pal.primary,
                                                CircleShape,
                                        )
                                } else {
                                        Modifier
                                },
                        )
                        .combinedClickable(
                                onClick = onClick,
                                onLongClick = onMenu,
                        )
                        .padding(
                                start = 14.dp,
                                end = 4.dp,
                                top = 4.dp,
                                bottom = 4.dp,
                        ),
        ) {
                if (active) {
                        Icon(
                                imageVector = Icons.Rounded.MusicNote,
                                contentDescription = null,
                                tint = fg,
                                modifier = Modifier.size(18.dp),
                        )
                        Spacer(Modifier.width(8.dp))
                }
                Text(
                        text = track.title,
                        color = fg,
                        fontSize = 14.sp,
                        fontWeight = if (active) {
                                FontWeight.SemiBold
                        } else {
                                FontWeight.Normal
                        },
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f),
                )
                // 短按三点打开曲目菜单，长按三点上下拖动调整曲目顺序
                Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                                .size(38.dp)
                                .clip(CircleShape)
                                .pointerInput(track.path) {
                                        detectTapGestures { latestMenu() }
                                }
                                .pointerInput(track.path) {
                                        detectDragGesturesAfterLongPress(
                                                onDragStart = { latestStart() },
                                                onDrag = { ch, amt ->
                                                        ch.consume()
                                                        latestBy(amt.y)
                                                },
                                                onDragEnd = { latestEnd() },
                                                onDragCancel = { latestEnd() },
                                        )
                                },
                ) {
                        Icon(
                                imageVector = Icons.Rounded.MoreVert,
                                contentDescription = "长按拖动排序，点击更多操作",
                                tint = if (isDragged) {
                                        pal.primary
                                } else {
                                        fg.copy(alpha = 0.72f)
                                },
                                modifier = Modifier.size(18.dp),
                        )
                }
        }
}

@Composable
private fun BottomPlayerCard(
        state: LumiUiState,
        pal: MonetPalette,
        alphaProvider: () -> Float,
        onTogglePlay: () -> Unit,
        onPrev: () -> Unit,
        onNext: () -> Unit,
        onSeekMute: (Boolean) -> Unit,
        onSeekTo: (Long) -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
) {
        val curTrack = state.tracks.firstOrNull {
                it.path == state.currentTrackPath
        }
        var dragPreviewFrac by remember { mutableFloatStateOf(-1f) }
        val dur = state.durationMs
        val pos = if (dragPreviewFrac >= 0f && dur > 0L) {
                (dragPreviewFrac * dur).toLong()
        } else {
                state.positionMs
        }
        val frac = if (dur > 0L) {
                (pos.toFloat() / dur.toFloat()).coerceIn(0f, 1f)
        } else {
                0f
        }
        val cardShape = RoundedCornerShape(24.dp)

        Box(
                modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 14.dp)
                        .navigationBarsPadding()
                        .padding(bottom = 12.dp)
                        .clip(cardShape)
                        .drawBehind {
                                val a = alphaProvider()
                                val botA = if (a < 0.92f) a + 0.06f else a
                                drawRect(pal.surfaceHigh.copy(alpha = botA))
                        }
                        .border(
                                1.dp,
                                pal.outlineVariant.copy(alpha = 0.45f),
                                cardShape,
                        ),
        ) {
                Column(
                        modifier = Modifier.padding(
                                horizontal = 18.dp,
                                vertical = 16.dp,
                        ),
                        verticalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                        NowPlayingHeader(
                                title = curTrack?.title ?: "未播放",
                                hasTrack = curTrack != null,
                                posMs = pos,
                                durMs = dur,
                                pal = pal,
                        )
                        WavyScrubber(
                                fraction = frac,
                                isPlaying = state.isPlaying,
                                enabled = curTrack != null && dur > 0L,
                                activeColor = pal.primary,
                                inactiveColor = pal.surfaceHighest,
                                onDragStart = { onSeekMute(true) },
                                onDragFraction = { dragPreviewFrac = it },
                                onSeekCommit = { f ->
                                        dragPreviewFrac = -1f
                                        if (dur > 0L) {
                                                onSeekTo((f * dur).toLong())
                                        }
                                        onSeekMute(false)
                                },
                        )
                        ControlRow(
                                isPlaying = state.isPlaying,
                                playMode = state.settings.playMode,
                                pal = pal,
                                onPrev = onPrev,
                                onTogglePlay = onTogglePlay,
                                onNext = onNext,
                                onPlayModeChange = onPlayModeChange,
                        )
                        if (state.importState.importing) {
                                ImportProgressStrip(
                                        fraction = state.importState.fraction,
                                        label = state.importState.text,
                                        pal = pal,
                                )
                        }
                        Text(
                                text = state.statusText,
                                color = pal.onSurfaceVariant,
                                fontSize = 12.sp,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                        )
                }
        }
}

@Composable
private fun NowPlayingHeader(
        title: String,
        hasTrack: Boolean,
        posMs: Long,
        durMs: Long,
        pal: MonetPalette,
) {
        Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
                modifier = Modifier.fillMaxWidth(),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.weight(1f),
                ) {
                        if (hasTrack) {
                                Box(
                                        modifier = Modifier
                                                .size(8.dp)
                                                .clip(CircleShape)
                                                .background(pal.primary),
                                )
                        }
                        Text(
                                text = title,
                                color = pal.onSurface,
                                fontSize = 15.sp,
                                fontWeight = FontWeight.SemiBold,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                        )
                }
                Spacer(Modifier.width(10.dp))
                Text(
                        text = "${formatMmSs(posMs)} / ${formatMmSs(durMs)}",
                        color = pal.onSurfaceVariant,
                        fontSize = 12.sp,
                        fontFamily = FontFamily.Monospace,
                )
        }
}

@Composable
private fun ControlRow(
        isPlaying: Boolean,
        playMode: PlayMode,
        pal: MonetPalette,
        onPrev: () -> Unit,
        onTogglePlay: () -> Unit,
        onNext: () -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
) {
        Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
                modifier = Modifier
                        .fillMaxWidth()
                        .padding(vertical = 2.dp),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                        // 上一首正圆 Tonal 按钮
                        Surface(
                                onClick = onPrev,
                                shape = CircleShape,
                                color = pal.secondaryContainer,
                                contentColor = pal.onSecondaryContainer,
                                modifier = Modifier.size(42.dp),
                        ) {
                                Box(contentAlignment = Alignment.Center) {
                                        Icon(
                                                Icons.Rounded.SkipPrevious,
                                                contentDescription = "上一首",
                                                modifier = Modifier.size(22.dp),
                                        )
                                }
                        }
                        // 主播放正圆 Primary FAB
                        Surface(
                                onClick = onTogglePlay,
                                shape = CircleShape,
                                color = pal.primary,
                                contentColor = pal.onPrimary,
                                modifier = Modifier.size(50.dp),
                        ) {
                                Box(contentAlignment = Alignment.Center) {
                                        Icon(
                                                imageVector = if (isPlaying) {
                                                        Icons.Rounded.Pause
                                                } else {
                                                        Icons.Rounded.PlayArrow
                                                },
                                                contentDescription = "播放或暂停",
                                                modifier = Modifier.size(27.dp),
                                        )
                                }
                        }
                        // 下一首正圆 Tonal 按钮
                        Surface(
                                onClick = onNext,
                                shape = CircleShape,
                                color = pal.secondaryContainer,
                                contentColor = pal.onSecondaryContainer,
                                modifier = Modifier.size(42.dp),
                        ) {
                                Box(contentAlignment = Alignment.Center) {
                                        Icon(
                                                Icons.Rounded.SkipNext,
                                                contentDescription = "下一首",
                                                modifier = Modifier.size(22.dp),
                                        )
                                }
                        }
                }

                ModeSelectorPill(
                        current = playMode,
                        pal = pal,
                        onSelect = onPlayModeChange,
                )
        }
}

@Composable
private fun ModeSelectorPill(
        current: PlayMode,
        pal: MonetPalette,
        onSelect: (PlayMode) -> Unit,
) {
        var expanded by remember { mutableStateOf(false) }
        val bg = if (expanded) {
                pal.secondaryContainer
        } else {
                pal.surfaceHighest.copy(alpha = 0.85f)
        }
        val fg = if (expanded) pal.onSecondaryContainer else pal.onSurface
        val bdr = if (expanded) pal.primary else pal.outlineVariant

        Box {
                Surface(
                        onClick = { expanded = !expanded },
                        shape = CircleShape,
                        color = bg,
                        contentColor = fg,
                        border = BorderStroke(
                                if (expanded) 1.5.dp else 1.dp,
                                bdr,
                        ),
                        modifier = Modifier.height(40.dp),
                ) {
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement =
                                        Arrangement.spacedBy(6.dp),
                                modifier = Modifier.padding(horizontal = 14.dp),
                        ) {
                                Icon(
                                        imageVector = modeIcon(current),
                                        contentDescription = null,
                                        modifier = Modifier.size(17.dp),
                                )
                                Text(
                                        text = current.label,
                                        fontSize = 13.sp,
                                        fontWeight = FontWeight.Medium,
                                )
                                Icon(
                                        imageVector = if (expanded) {
                                                Icons.Rounded.KeyboardArrowUp
                                        } else {
                                                Icons.Rounded.KeyboardArrowDown
                                        },
                                        contentDescription = null,
                                        modifier = Modifier.size(16.dp),
                                )
                        }
                }

                DropdownMenu(
                        expanded = expanded,
                        onDismissRequest = { expanded = false },
                        shape = RoundedCornerShape(16.dp),
                        containerColor = pal.menuBg,
                        border = BorderStroke(
                                1.dp,
                                pal.outlineVariant.copy(alpha = 0.6f),
                        ),
                ) {
                        PlayMode.entries.forEach { mode ->
                                val active = mode == current
                                val itemBg = if (active) {
                                        pal.secondaryContainer
                                } else {
                                        Color.Transparent
                                }
                                val itemFg = if (active) {
                                        pal.onSecondaryContainer
                                } else {
                                        pal.onSurface
                                }
                                Surface(
                                        onClick = {
                                                onSelect(mode)
                                                expanded = false
                                        },
                                        shape = CircleShape,
                                        color = itemBg,
                                        contentColor = itemFg,
                                        modifier = Modifier
                                                .fillMaxWidth()
                                                .padding(
                                                        horizontal = 8.dp,
                                                        vertical = 2.dp,
                                                ),
                                ) {
                                        Row(
                                                verticalAlignment =
                                                        Alignment.CenterVertically,
                                                horizontalArrangement =
                                                        Arrangement.spacedBy(
                                                                10.dp,
                                                        ),
                                                modifier = Modifier.padding(
                                                        horizontal = 12.dp,
                                                        vertical = 9.dp,
                                                ),
                                        ) {
                                                Icon(
                                                        imageVector =
                                                                modeIcon(mode),
                                                        contentDescription = null,
                                                        modifier =
                                                                Modifier.size(
                                                                        18.dp,
                                                                ),
                                                )
                                                Text(
                                                        text = mode.label,
                                                        fontSize = 14.sp,
                                                        fontWeight = if (active) {
                                                                FontWeight.SemiBold
                                                        } else {
                                                                FontWeight.Normal
                                                        },
                                                        modifier = Modifier
                                                                .weight(1f),
                                                )
                                                if (active) {
                                                        Icon(
                                                                Icons.Rounded.Check,
                                                                contentDescription = null,
                                                                modifier = Modifier.size(16.dp),
                                                        )
                                                }
                                        }
                                }
                        }
                }
        }
}

@Composable
private fun ImportProgressStrip(
        fraction: Float,
        label: String,
        pal: MonetPalette,
) {
        Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(
                        text = label,
                        color = pal.primary,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.Medium,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                )
                LinearProgressIndicator(
                        progress = { fraction.coerceIn(0f, 1f) },
                        color = pal.primary,
                        trackColor = pal.surfaceHighest,
                        strokeCap = StrokeCap.Round,
                        modifier = Modifier
                                .fillMaxWidth()
                                .height(6.dp),
                )
        }
}

private fun modeIcon(mode: PlayMode): ImageVector {
        return when (mode) {
                PlayMode.SEQUENTIAL -> Icons.AutoMirrored.Rounded.PlaylistPlay
                PlayMode.LOOP -> Icons.Rounded.Repeat
                PlayMode.REPEAT_ONE -> Icons.Rounded.RepeatOne
                PlayMode.SHUFFLE -> Icons.Rounded.Shuffle
        }
}

private fun formatMmSs(ms: Long): String {
        val totalSec = (ms / 1000L).coerceAtLeast(0L)
        val m = totalSec / 60L
        val s = totalSec % 60L
        return "%02d:%02d".format(m, s)
}
