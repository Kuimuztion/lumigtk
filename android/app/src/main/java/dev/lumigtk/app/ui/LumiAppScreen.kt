/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.gestures.detectDragGesturesAfterLongPress
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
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
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.automirrored.rounded.PlaylistPlay
import androidx.compose.material.icons.automirrored.rounded.QueueMusic
import androidx.compose.material.icons.rounded.Add
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.Download
import androidx.compose.material.icons.rounded.Favorite
import androidx.compose.material.icons.rounded.KeyboardArrowDown
import androidx.compose.material.icons.rounded.KeyboardArrowUp
import androidx.compose.material.icons.rounded.LibraryMusic
import androidx.compose.material.icons.rounded.MoreVert
import androidx.compose.material.icons.rounded.MusicNote
import androidx.compose.material.icons.rounded.Pause
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.Repeat
import androidx.compose.material.icons.rounded.RepeatOne
import androidx.compose.material.icons.rounded.Search
import androidx.compose.material.icons.rounded.Shuffle
import androidx.compose.material.icons.rounded.SkipNext
import androidx.compose.material.icons.rounded.SkipPrevious
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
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
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.zIndex
import coil.compose.AsyncImage
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.data.PlaylistStore
import dev.lumigtk.app.data.TrackStatRecord
import dev.lumigtk.app.model.AppPage
import dev.lumigtk.app.model.CropTarget
import dev.lumigtk.app.model.HomeCardKind
import dev.lumigtk.app.model.PlayMode
import dev.lumigtk.app.model.PlaylistItem
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.model.SmartPlaylistFilter
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.player.LumiUiState
import dev.lumigtk.app.theme.MonetEngine
import dev.lumigtk.app.theme.MonetPalette
import java.io.File

/**
 * LumiGTK Android v1.3.0 主界面（与 Windows v1.3.0 功能和无框通透视觉 1:1 对齐）：
 * - 三大封面入口首页（歌单 / 收藏 / 曲库）+ Shared-Axis 页面过渡；
 * - 列表区与底栏取消多余厚重外框模版，令壁纸完整通透呈现；
 * - 全列表圆形封面头像 + 实时搜索 + 长按三点拖动排序；
 * - 点击底栏封面头像或当前歌词行自底向上丝滑展开全屏沉浸播放页。
 */
@Composable
fun LumiAppScreen(
        state: LumiUiState,
        onReadClipboard: () -> String,
        onImportText: (String, Double, Double) -> Boolean,
        onConsumePendingShare: () -> Unit,
        onCancelImport: () -> Unit,
        onPickLocalAudio: () -> Unit,
        onPickLocalFolder: () -> Unit,
        onPickWallpaper: () -> Unit,
        onCropWallpaper: () -> Unit,
        onClearWallpaper: () -> Unit,
        onPickTrackCover: (TrackItem) -> Unit,
        onClearTrackCover: (TrackItem) -> Unit,
        onPickPlaylistCover: (PlaylistItem) -> Unit,
        onCropExistingCover: (CropTarget, String) -> Unit,
        onSetPlaylistCoverNone: (PlaylistItem) -> Unit,
        onClearPlaylistCover: (PlaylistItem) -> Unit,
        onPickHomeCardCover: (HomeCardKind) -> Unit,
        onSetHomeCardCoverNone: (HomeCardKind) -> Unit,
        onClearHomeCardCover: (HomeCardKind) -> Unit,
        onApplyCrop: (Float, Float, Float, Float) -> Unit,
        onDismissCrop: () -> Unit,
        onPickLyricsFile: (TrackItem) -> Unit,
        onFetchOnlineLyrics: (TrackItem) -> Unit,
        onClearLyrics: (TrackItem) -> Unit,
        onImportCookies: () -> Unit,
        onClearCookies: () -> Unit,
        onUpdateYtdl: () -> Unit,
        onNavigate: (AppPage, String) -> Unit,
        onNavigateBack: () -> Unit,
        onOpenNowPlaying: () -> Unit,
        onCloseNowPlaying: () -> Unit,
        onSearchQueryChange: (String) -> Unit,
        onToggleShowLyrics: () -> Unit,
        onPlayInScope: (List<TrackItem>, Int) -> Unit,
        onReorderLibrary: (Int, Int) -> Unit,
        onReorderPlaylist: (String, Int, Int) -> Unit,
        onCreatePlaylist: (String) -> Unit,
        onRenamePlaylist: (String, String) -> Unit,
        onDeletePlaylist: (String) -> Unit,
        onAddTracksToPlaylist: (String, List<String>) -> Unit,
        onRemoveTrackFromPlaylist: (String, String) -> Unit,
        onToggleFavorite: (TrackItem) -> Unit,
        onTogglePlay: () -> Unit,
        onPrev: () -> Unit,
        onNext: () -> Unit,
        onSeekMute: (Boolean) -> Unit,
        onSeekTo: (Long) -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
        onDarkModeChange: (Boolean) -> Unit,
        onSeedSelect: (RgbColor) -> Unit,
        onAlphaChange: (Float) -> Unit,
        onCoverDynamicColorChange: (Boolean) -> Unit,
        onNowPlayingBlurBgChange: (Boolean) -> Unit,
        onCoverVinylSpinChange: (Boolean) -> Unit,
        onWavyRingEnabledChange: (Boolean) -> Unit,
        onAutoplayChange: (Boolean) -> Unit,
        onRememberPlaybackChange: (Boolean) -> Unit,
        onSpeedChange: (Float) -> Unit,
        onKeepScreenOnChange: (Boolean) -> Unit,
        onSleepTimerSelect: (Int) -> Unit,
        onOptimizeAudioChange: (Boolean) -> Unit,
        onAudioBitrateChange: (Int) -> Unit,
        onOpenAudioDir: () -> Unit,
        onRefreshCacheSize: () -> Unit,
        onClearTempCache: () -> Unit,
        onRenameTrack: (TrackItem, String) -> Unit,
        onDeleteTrack: (TrackItem) -> Unit,
        onShareTrack: (TrackItem) -> Unit,
        onShiftLyricsOffset: (Int) -> Unit,
        onPlayNextTrack: (TrackItem) -> Unit,
        onEnqueueTrack: (TrackItem) -> Unit,
        onRemoveUpNext: (Int) -> Unit,
        onClearUpNext: () -> Unit,
        onSetTrackTags: (TrackItem, String) -> Unit,
        onTrimTrack: (TrackItem, Double, Double) -> Unit,
        onReplayGainChange: (Boolean) -> Unit,
        onEqEnabledChange: (Boolean) -> Unit,
        onEqPresetSelect: (Int) -> Unit,
        onAudioReactiveChange: (Boolean) -> Unit,
        onCrossfadeMsChange: (Int) -> Unit,
        onFloatingLyricBarChange: (Boolean) -> Unit,
        onFloatingLyricLockedChange: (Boolean) -> Unit,
        onLoadStats: () -> Unit,
        onDismissStats: () -> Unit,
        onExportLyricsPoster: (MonetPalette) -> Unit,
        onExportStatsPoster: (MonetPalette) -> Unit,
        onSetAbA: () -> Unit,
        onSetAbB: () -> Unit,
        onTrimAb: () -> Unit,
        onCycleSmartFilter: () -> Unit,
        onToggleMultiSelect: () -> Unit,
        onToggleSelectTrack: (String) -> Unit,
        onToggleSelectAllVisible: (List<TrackItem>) -> Unit,
        onBatchAddToPlaylist: (String) -> Unit,
        onBatchSetTags: (String) -> Unit,
        onBatchFetchLyrics: () -> Unit,
        onBatchDelete: () -> Unit,
        onReadCurrentRawLrc: ((String) -> Unit) -> Unit,
        onSaveCurrentRawLrc: (String) -> Unit,
        onDiscoverLanPeers: () -> Unit,
        onToggleLanSyncServer: () -> Unit,
        onPullFromLanPeer: (String, String) -> Unit,
        onExportBackupMeta: () -> Unit,
        onExportBackupFull: () -> Unit,
        onImportBackup: () -> Unit,
        onCheckUpdate: () -> Unit,
        onStartAutoUpdate: () -> Unit,
        onCancelAutoUpdate: () -> Unit,
        onDismissUpdate: () -> Unit,
        onOpenExternalUrl: (String) -> Unit,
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
        val previewAlpha = remember(state.settings.panelAlpha) {
                mutableFloatStateOf(state.settings.panelAlpha)
        }
        val alphaProvider = remember(previewAlpha) {
                { previewAlpha.floatValue.coerceIn(0.3f, 1.0f) }
        }

        var showSettings by remember { mutableStateOf(false) }
        var showImportDialog by remember { mutableStateOf(false) }
        var pendingImportInitial by remember { mutableStateOf("") }
        LaunchedEffect(state.pendingShareText) {
                if (state.pendingShareText.isNotEmpty()) {
                        pendingImportInitial = state.pendingShareText
                        showImportDialog = true
                        onConsumePendingShare()
                }
        }
        var showNewPlaylistDialog by remember { mutableStateOf(false) }
        var actionTrack by remember { mutableStateOf<TrackItem?>(null) }
        var pickPlaylistForTrack by remember { mutableStateOf<TrackItem?>(null) }
        var addTracksTargetPlaylist by remember { mutableStateOf<PlaylistItem?>(null) }
        var actionPlaylist by remember { mutableStateOf<PlaylistItem?>(null) }
        var renamePlaylistTarget by remember { mutableStateOf<PlaylistItem?>(null) }
        var deletePlaylistTarget by remember { mutableStateOf<PlaylistItem?>(null) }
        var actionHomeCard by remember { mutableStateOf<HomeCardKind?>(null) }
        var renameTrackTarget by remember { mutableStateOf<TrackItem?>(null) }
        var deleteTrackTarget by remember { mutableStateOf<TrackItem?>(null) }
        var editTagsTarget by remember { mutableStateOf<TrackItem?>(null) }
        var trimTrackTarget by remember { mutableStateOf<TrackItem?>(null) }
        var showUpNextDialog by remember { mutableStateOf(false) }
        var showLanSyncDialog by remember { mutableStateOf(false) }
        var showLyricsEditor by remember { mutableStateOf(false) }
        var lyricsEditorInitial by remember { mutableStateOf("") }
        var showBatchPlaylistDialog by remember { mutableStateOf(false) }
        var showBatchTagsDialog by remember { mutableStateOf(false) }
        var showBatchDeleteConfirm by remember { mutableStateOf(false) }

        val activePlaylist = remember(state.playlists, state.activePlaylistId) {
                state.playlists.firstOrNull { it.id == state.activePlaylistId }
        }

        MaterialTheme(colorScheme = scheme) {
                Box(modifier = Modifier.fillMaxSize()) {
                        LumiMainScaffold(
                                state = state,
                                activePlaylist = activePlaylist,
                                pal = basePal,
                                alphaProvider = alphaProvider,
                                onOpenSettings = { showSettings = true },
                                onNavigateBack = onNavigateBack,
                                onNavigate = onNavigate,
                                onOpenImportDialog = { showImportDialog = true },
                                onCancelImport = onCancelImport,
                                onOpenHomeCardMenu = { actionHomeCard = it },
                                onOpenNewPlaylist = { showNewPlaylistDialog = true },
                                onOpenPlaylistMenu = { actionPlaylist = it },
                                onPickPlaylistCover = onPickPlaylistCover,
                                onOpenAddTracksToPlaylist = {
                                        addTracksTargetPlaylist = it
                                },
                                onSearchQueryChange = onSearchQueryChange,
                                onPlayInScope = onPlayInScope,
                                onReorderLibrary = onReorderLibrary,
                                onReorderPlaylist = onReorderPlaylist,
                                onOpenTrackMenu = { actionTrack = it },
                                onCycleSmartFilter = onCycleSmartFilter,
                                onToggleMultiSelect = onToggleMultiSelect,
                                onToggleSelectTrack = onToggleSelectTrack,
                                onToggleSelectAllVisible = onToggleSelectAllVisible,
                                onOpenBatchPlaylist = { showBatchPlaylistDialog = true },
                                onOpenBatchTags = { showBatchTagsDialog = true },
                                onBatchFetchLyrics = onBatchFetchLyrics,
                                onOpenBatchDelete = { showBatchDeleteConfirm = true },
                                onOpenNowPlaying = onOpenNowPlaying,
                                onTogglePlay = onTogglePlay,
                                onPrev = onPrev,
                                onNext = onNext,
                                onSeekMute = onSeekMute,
                                onSeekTo = onSeekTo,
                                onPlayModeChange = onPlayModeChange,
                        )

                        // 全屏沉浸播放页（独立封面 Monet 色板，绝不影响下方主页配色）
                        NowPlayingOverlay(
                                visible = state.nowPlayingOpen,
                                state = state,
                                basePal = basePal,
                                onClose = onCloseNowPlaying,
                                onOpenSettings = { showSettings = true },
                                onChangeCover = onPickTrackCover,
                                onToggleFavorite = onToggleFavorite,
                                onTogglePlay = onTogglePlay,
                                onPrev = onPrev,
                                onNext = onNext,
                                onSeekMute = onSeekMute,
                                onSeekTo = onSeekTo,
                                onPlayModeChange = onPlayModeChange,
                                onSpeedChange = onSpeedChange,
                                onToggleLyrics = onToggleShowLyrics,
                                onImportLyrics = onPickLyricsFile,
                                onFetchOnlineLyrics = onFetchOnlineLyrics,
                                onClearLyrics = onClearLyrics,
                                onShiftLyricsOffset = onShiftLyricsOffset,
                                onSetAbA = onSetAbA,
                                onSetAbB = onSetAbB,
                                onTrimAb = onTrimAb,
                                onExportLyricsPoster = onExportLyricsPoster,
                                onOpenLyricsEditor = {
                                        onReadCurrentRawLrc { raw ->
                                                lyricsEditorInitial = raw
                                                showLyricsEditor = true
                                        }
                                },
                        )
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
                                audioDirPath = state.audioDirPath,
                                tempCacheBytes = state.tempCacheBytes,
                                optState = state.optState,
                                sleepRemainingSec = state.sleepRemainingSec,
                                sleepSelectedMinutes = state.sleepSelectedMinutes,
                                hasCookies = state.hasCookies,
                                updatingYtdl = state.updatingYtdl,
                                checkingUpdate = state.checkingUpdate,
                                backupBusy = state.backupBusy,
                                lanSyncRunning = state.lanSyncState.running,
                                onDismiss = { showSettings = false },
                                onDarkModeChange = onDarkModeChange,
                                onSeedSelect = onSeedSelect,
                                onPickWallpaper = onPickWallpaper,
                                onCropWallpaper = onCropWallpaper,
                                onClearWallpaper = onClearWallpaper,
                                onAlphaPreview = { previewAlpha.floatValue = it },
                                onAlphaCommit = { v ->
                                        previewAlpha.floatValue = v
                                        onAlphaChange(v)
                                },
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
                                onImportLocalAudio = {
                                        showSettings = false
                                        onPickLocalAudio()
                                },
                                onImportLocalFolder = {
                                        showSettings = false
                                        onPickLocalFolder()
                                },
                                onOpenAudioDir = onOpenAudioDir,
                                onRefreshCacheSize = onRefreshCacheSize,
                                onClearTempCache = onClearTempCache,
                                onImportCookies = onImportCookies,
                                onClearCookies = onClearCookies,
                                onUpdateYtdl = onUpdateYtdl,
                                onOpenStats = {
                                        showSettings = false
                                        onLoadStats()
                                },
                                onExportStatsPoster = {
                                        showSettings = false
                                        onExportStatsPoster(basePal)
                                },
                                onOpenLanSync = {
                                        showSettings = false
                                        showLanSyncDialog = true
                                },
                                onExportBackupMeta = {
                                        showSettings = false
                                        onExportBackupMeta()
                                },
                                onExportBackupFull = {
                                        showSettings = false
                                        onExportBackupFull()
                                },
                                onImportBackup = {
                                        showSettings = false
                                        onImportBackup()
                                },
                                onCheckUpdate = onCheckUpdate,
                        )
                }

                if (showImportDialog) {
                        ImportLinkDialog(
                                initialText = pendingImportInitial,
                                pal = basePal,
                                onReadClipboard = onReadClipboard,
                                onConfirmUrl = { txt, st, en ->
                                        if (onImportText(txt, st, en)) {
                                                pendingImportInitial = ""
                                                showImportDialog = false
                                        }
                                },
                                onPickLocalAudio = onPickLocalAudio,
                                onDismiss = {
                                        pendingImportInitial = ""
                                        showImportDialog = false
                                },
                        )
                }

                if (showNewPlaylistDialog) {
                        NameInputDialog(
                                title = "新建歌单",
                                initialValue = "",
                                placeholder = "输入歌单名称",
                                confirmLabel = "创建",
                                pal = basePal,
                                onConfirm = { name ->
                                        onCreatePlaylist(name)
                                        showNewPlaylistDialog = false
                                },
                                onDismiss = { showNewPlaylistDialog = false },
                        )
                }

                actionTrack?.let { trk ->
                        val fn = File(trk.path).name
                        val inPl = if (state.page == AppPage.PLAYLIST_DETAIL) {
                                activePlaylist
                        } else {
                                null
                        }
                        TrackActionSheet(
                                track = trk,
                                isFavorite = fn in state.favorites,
                                inPlaylistName = inPl?.name,
                                currentTags = state.trackTags[fn].orEmpty(),
                                pal = basePal,
                                onPlayNext = { onPlayNextTrack(trk) },
                                onEnqueue = { onEnqueueTrack(trk) },
                                onAddToPlaylist = { pickPlaylistForTrack = trk },
                                onToggleFavorite = { onToggleFavorite(trk) },
                                onEditTags = { editTagsTarget = trk },
                                onTrimAudio = { trimTrackTarget = trk },
                                onChangeCover = { onPickTrackCover(trk) },
                                onRestoreCover = { onClearTrackCover(trk) },
                                onImportLyrics = { onPickLyricsFile(trk) },
                                onFetchOnlineLyrics = { onFetchOnlineLyrics(trk) },
                                onRemoveFromPlaylist = inPl?.let { pl ->
                                        { onRemoveTrackFromPlaylist(pl.id, fn) }
                                },
                                onRename = { renameTrackTarget = trk },
                                onShare = { onShareTrack(trk) },
                                onDelete = { deleteTrackTarget = trk },
                                onDismiss = { actionTrack = null },
                        )
                }

                pickPlaylistForTrack?.let { trk ->
                        PickPlaylistDialog(
                                track = trk,
                                playlists = state.playlists,
                                pal = basePal,
                                onSelectPlaylist = { pl ->
                                        onAddTracksToPlaylist(
                                                pl.id,
                                                listOf(File(trk.path).name),
                                        )
                                },
                                onCreateNew = { showNewPlaylistDialog = true },
                                onDismiss = { pickPlaylistForTrack = null },
                        )
                }

                addTracksTargetPlaylist?.let { pl ->
                        AddTracksToPlaylistDialog(
                                playlist = pl,
                                allTracks = state.tracks,
                                trackCovers = state.trackCovers,
                                pal = basePal,
                                onConfirm = { names ->
                                        onAddTracksToPlaylist(pl.id, names)
                                },
                                onDismiss = { addTracksTargetPlaylist = null },
                        )
                }

                actionPlaylist?.let { pl ->
                        val curCov = resolvePlaylistDisplayCover(pl, state.trackCovers)
                        PlaylistActionSheet(
                                playlist = pl,
                                pal = basePal,
                                onRename = { renamePlaylistTarget = pl },
                                onChangeCover = { onPickPlaylistCover(pl) },
                                onCropCurrentCover = {
                                        onCropExistingCover(
                                                CropTarget.PlaylistCover(pl.id),
                                                curCov,
                                        )
                                },
                                onUseBlankCover = { onSetPlaylistCoverNone(pl) },
                                onRestoreAutoCover = { onClearPlaylistCover(pl) },
                                onDelete = { deletePlaylistTarget = pl },
                                onDismiss = { actionPlaylist = null },
                        )
                }

                renamePlaylistTarget?.let { pl ->
                        NameInputDialog(
                                title = "重命名歌单",
                                initialValue = pl.name,
                                placeholder = "输入新歌单名称",
                                confirmLabel = "确定",
                                pal = basePal,
                                onConfirm = { name ->
                                        onRenamePlaylist(pl.id, name)
                                        renamePlaylistTarget = null
                                },
                                onDismiss = { renamePlaylistTarget = null },
                        )
                }

                deletePlaylistTarget?.let { pl ->
                        ConfirmDeleteDialog(
                                title = "删除歌单",
                                message = "确定要删除歌单“${pl.name}”吗？（不会删除曲库原音频）",
                                pal = basePal,
                                onConfirm = {
                                        onDeletePlaylist(pl.id)
                                        deletePlaylistTarget = null
                                },
                                onDismiss = { deletePlaylistTarget = null },
                        )
                }

                actionHomeCard?.let { kind ->
                        val curCov = resolveHomeCardDisplayCover(kind, state)
                        HomeCardActionSheet(
                                kind = kind,
                                pal = basePal,
                                onChangeCover = { onPickHomeCardCover(kind) },
                                onCropCurrentCover = {
                                        onCropExistingCover(
                                                CropTarget.HomeCardCover(kind),
                                                curCov,
                                        )
                                },
                                onUseBlankCover = { onSetHomeCardCoverNone(kind) },
                                onRestoreCover = { onClearHomeCardCover(kind) },
                                onDismiss = { actionHomeCard = null },
                        )
                }

                renameTrackTarget?.let { trk ->
                        NameInputDialog(
                                title = "重命名曲目",
                                initialValue = trk.title,
                                placeholder = "输入新曲目名称",
                                confirmLabel = "确定",
                                pal = basePal,
                                onConfirm = { name ->
                                        onRenameTrack(trk, name)
                                        renameTrackTarget = null
                                },
                                onDismiss = { renameTrackTarget = null },
                        )
                }

                deleteTrackTarget?.let { trk ->
                        ConfirmDeleteDialog(
                                title = "删除曲目",
                                message = "确定要删除“${trk.title}”吗？此操作无法撤销。",
                                pal = basePal,
                                onConfirm = {
                                        onDeleteTrack(trk)
                                        deleteTrackTarget = null
                                },
                                onDismiss = { deleteTrackTarget = null },
                        )
                }

                editTagsTarget?.let { trk ->
                        val fn = File(trk.path).name
                        EditTagsDialog(
                                track = trk,
                                currentTags = state.trackTags[fn].orEmpty(),
                                pal = basePal,
                                onConfirm = { raw -> onSetTrackTags(trk, raw) },
                                onDismiss = { editTagsTarget = null },
                        )
                }

                trimTrackTarget?.let { trk ->
                        TrimTrackDialog(
                                track = trk,
                                pal = basePal,
                                onConfirm = { s, e -> onTrimTrack(trk, s, e) },
                                onDismiss = { trimTrackTarget = null },
                        )
                }

                if (showUpNextDialog) {
                        UpNextQueueDialog(
                                upNextPaths = state.upNextPaths,
                                allTracks = state.tracks,
                                pal = basePal,
                                onRemoveAt = onRemoveUpNext,
                                onClearAll = onClearUpNext,
                                onDismiss = { showUpNextDialog = false },
                        )
                }

                state.statsSummary?.let { summary ->
                        ListeningStatsDialog(
                                summary = summary,
                                pal = basePal,
                                onDismiss = onDismissStats,
                        )
                }

                if (showLanSyncDialog) {
                        LanSyncDialog(
                                serverState = state.lanSyncState,
                                discoveredPeers = state.discoveredPeers,
                                busy = state.lanSyncBusy,
                                pal = basePal,
                                onDiscoverPeers = onDiscoverLanPeers,
                                onToggleServer = onToggleLanSyncServer,
                                onPullFromPeer = onPullFromLanPeer,
                                onDismiss = { showLanSyncDialog = false },
                        )
                }

                if (showLyricsEditor) {
                        val curTitle = state.tracks
                                .firstOrNull { it.path == state.currentTrackPath }
                                ?.title ?: "当前曲目"
                        LyricsEditorDialog(
                                trackTitle = curTitle,
                                initialRawLrc = lyricsEditorInitial,
                                pal = basePal,
                                onSave = { raw ->
                                        onSaveCurrentRawLrc(raw)
                                        showLyricsEditor = false
                                },
                                onDismiss = { showLyricsEditor = false },
                        )
                }

                if (showBatchPlaylistDialog) {
                        BatchTextInputDialog(
                                title = "批量加入歌单 (${state.selectedTrackPaths.size} 首)",
                                placeholder = "输入已有或新建歌单名称",
                                confirmLabel = "加入",
                                pal = basePal,
                                onConfirm = { plName ->
                                        if (plName.isNotBlank()) {
                                                onBatchAddToPlaylist(plName)
                                        }
                                        showBatchPlaylistDialog = false
                                },
                                onDismiss = { showBatchPlaylistDialog = false },
                        )
                }

                if (showBatchTagsDialog) {
                        BatchTextInputDialog(
                                title = "批量设置标签 (${state.selectedTrackPaths.size} 首)",
                                placeholder = "多个标签以逗号分隔，例如：纯音乐, 深夜",
                                confirmLabel = "应用",
                                pal = basePal,
                                onConfirm = { rawTags ->
                                        onBatchSetTags(rawTags)
                                        showBatchTagsDialog = false
                                },
                                onDismiss = { showBatchTagsDialog = false },
                        )
                }

                if (showBatchDeleteConfirm) {
                        ConfirmDeleteDialog(
                                title = "批量删除曲目",
                                message = "确定要永久删除已选中的 ${state.selectedTrackPaths.size} 首本地曲目吗？此操作无法撤销。",
                                pal = basePal,
                                onConfirm = {
                                        onBatchDelete()
                                        showBatchDeleteConfirm = false
                                },
                                onDismiss = { showBatchDeleteConfirm = false },
                        )
                }

                state.updateCheckResult?.let { res ->
                        UpdateCheckDialog(
                                result = res,
                                downloadState = state.updateDownload,
                                pal = basePal,
                                onStartAutoUpdate = onStartAutoUpdate,
                                onCancelAutoUpdate = onCancelAutoUpdate,
                                onOpenSite = onOpenExternalUrl,
                                onDismiss = onDismissUpdate,
                        )
                }

                state.pendingCrop?.let { req ->
                        ImageCropDialog(
                                request = req,
                                pal = basePal,
                                onConfirm = onApplyCrop,
                                onDismiss = onDismissCrop,
                        )
                }
        }
}

@Composable
private fun LumiMainScaffold(
        state: LumiUiState,
        activePlaylist: PlaylistItem?,
        pal: MonetPalette,
        alphaProvider: () -> Float,
        onOpenSettings: () -> Unit,
        onNavigateBack: () -> Unit,
        onNavigate: (AppPage, String) -> Unit,
        onOpenImportDialog: () -> Unit,
        onCancelImport: () -> Unit,
        onOpenHomeCardMenu: (HomeCardKind) -> Unit,
        onOpenNewPlaylist: () -> Unit,
        onOpenPlaylistMenu: (PlaylistItem) -> Unit,
        onPickPlaylistCover: (PlaylistItem) -> Unit,
        onOpenAddTracksToPlaylist: (PlaylistItem) -> Unit,
        onSearchQueryChange: (String) -> Unit,
        onPlayInScope: (List<TrackItem>, Int) -> Unit,
        onReorderLibrary: (Int, Int) -> Unit,
        onReorderPlaylist: (String, Int, Int) -> Unit,
        onOpenTrackMenu: (TrackItem) -> Unit,
        onCycleSmartFilter: () -> Unit,
        onToggleMultiSelect: () -> Unit,
        onToggleSelectTrack: (String) -> Unit,
        onToggleSelectAllVisible: (List<TrackItem>) -> Unit,
        onOpenBatchPlaylist: () -> Unit,
        onOpenBatchTags: () -> Unit,
        onBatchFetchLyrics: () -> Unit,
        onOpenBatchDelete: () -> Unit,
        onOpenNowPlaying: () -> Unit,
        onTogglePlay: () -> Unit,
        onPrev: () -> Unit,
        onNext: () -> Unit,
        onSeekMute: (Boolean) -> Unit,
        onSeekTo: (Long) -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
) {
        Box(
                modifier = Modifier
                        .fillMaxSize()
                        .background(pal.surface),
        ) {
                if (state.settings.wallpaperPath.isNotEmpty()) {
                        AsyncImage(
                                model = File(state.settings.wallpaperPath),
                                contentDescription = null,
                                contentScale = ContentScale.Crop,
                                modifier = Modifier.fillMaxSize(),
                        )
                        // 轻柔护眼遮罩：保留无框通透壁纸感，同时保障文字对比度
                        Box(
                                modifier = Modifier
                                        .fillMaxSize()
                                        .drawBehind {
                                                val a = (1f - alphaProvider())
                                                        .coerceIn(0f, 0.7f)
                                                val overlayA = (0.62f - a * 0.42f)
                                                        .coerceIn(0.28f, 0.70f)
                                                drawRect(
                                                        pal.surface.copy(
                                                                alpha = overlayA,
                                                        ),
                                                )
                                        },
                        )
                }

                Column(modifier = Modifier.fillMaxSize()) {
                        TopBrandBar(
                                page = state.page,
                                pal = pal,
                                alphaProvider = alphaProvider,
                                importing = state.importState.importing,
                                onOpenSettings = onOpenSettings,
                                onNavigateBack = onNavigateBack,
                                onOpenImportDialog = onOpenImportDialog,
                                onCancelImport = onCancelImport,
                        )

                        // M3 Shared-Axis 页面平滑切换（首页三大封面入口 / 歌单 / 收藏 / 曲库）
                        AnimatedContent(
                                targetState = Pair(state.page, state.activePlaylistId),
                                transitionSpec = {
                                        val forward = targetState.first.ordinal >=
                                                initialState.first.ordinal
                                        val dir = if (forward) 1 else -1
                                        (slideInHorizontally(
                                                tween(240, easing = FastOutSlowInEasing),
                                        ) { it / 5 * dir } + fadeIn(tween(200)))
                                                .togetherWith(
                                                        slideOutHorizontally(
                                                                tween(
                                                                        200,
                                                                        easing = FastOutSlowInEasing,
                                                                ),
                                                        ) { -it / 6 * dir } + fadeOut(tween(160)),
                                                )
                                },
                                label = "pageTransition",
                                modifier = Modifier
                                        .weight(1f)
                                        .fillMaxWidth(),
                        ) { (page, _) ->
                                when (page) {
                                        AppPage.HOME -> HomeCardsPage(
                                                state = state,
                                                pal = pal,
                                                onNavigate = onNavigate,
                                                onOpenCardMenu = onOpenHomeCardMenu,
                                        )
                                        AppPage.PLAYLISTS -> PlaylistsOverviewPage(
                                                playlists = state.playlists,
                                                trackCovers = state.trackCovers,
                                                pal = pal,
                                                onOpenPlaylist = { pl ->
                                                        onNavigate(
                                                                AppPage.PLAYLIST_DETAIL,
                                                                pl.id,
                                                        )
                                                },
                                                onCreatePlaylist = onOpenNewPlaylist,
                                                onPickPlaylistCover = onPickPlaylistCover,
                                                onOpenPlaylistMenu = onOpenPlaylistMenu,
                                        )
                                        AppPage.PLAYLIST_DETAIL -> PlaylistDetailPage(
                                                playlist = activePlaylist,
                                                allTracks = state.tracks,
                                                trackCovers = state.trackCovers,
                                                currentPath = state.currentTrackPath,
                                                pal = pal,
                                                onPickCover = {
                                                        activePlaylist?.let(onPickPlaylistCover)
                                                },
                                                onAddTracks = {
                                                        activePlaylist?.let(
                                                                onOpenAddTracksToPlaylist,
                                                        )
                                                },
                                                onOpenPlaylistMenu = {
                                                        activePlaylist?.let(onOpenPlaylistMenu)
                                                },
                                                onPlayInScope = onPlayInScope,
                                                onReorder = { from, to ->
                                                        activePlaylist?.let {
                                                                onReorderPlaylist(it.id, from, to)
                                                        }
                                                },
                                                onOpenTrackMenu = onOpenTrackMenu,
                                        )
                                        AppPage.FAVORITES -> FavoritesPage(
                                                state = state,
                                                pal = pal,
                                                onSearchChange = onSearchQueryChange,
                                                onPlayInScope = onPlayInScope,
                                                onOpenTrackMenu = onOpenTrackMenu,
                                        )
                                        AppPage.LIBRARY -> LibraryPage(
                                                state = state,
                                                pal = pal,
                                                onSearchChange = onSearchQueryChange,
                                                onPlayInScope = onPlayInScope,
                                                onReorderLibrary = onReorderLibrary,
                                                onOpenTrackMenu = onOpenTrackMenu,
                                                onCycleSmartFilter = onCycleSmartFilter,
                                                onToggleMultiSelect = onToggleMultiSelect,
                                                onToggleSelectTrack = onToggleSelectTrack,
                                                onToggleSelectAllVisible = onToggleSelectAllVisible,
                                                onOpenBatchPlaylist = onOpenBatchPlaylist,
                                                onOpenBatchTags = onOpenBatchTags,
                                                onBatchFetchLyrics = onBatchFetchLyrics,
                                                onOpenBatchDelete = onOpenBatchDelete,
                                        )
                                }
                        }

                        // 无框通透底部播放栏：点击封面头像或当前歌词行自底向上展开全屏播放页
                        FramelessBottomPlayer(
                                state = state,
                                pal = pal,
                                onOpenNowPlaying = onOpenNowPlaying,
                                onTogglePlay = onTogglePlay,
                                onPrev = onPrev,
                                onNext = onNext,
                                onSeekMute = onSeekMute,
                                onSeekTo = onSeekTo,
                                onPlayModeChange = onPlayModeChange,
                                onCancelImport = onCancelImport,
                        )
                }
        }
}

@Composable
private fun TopBrandBar(
        page: AppPage,
        pal: MonetPalette,
        alphaProvider: () -> Float,
        importing: Boolean,
        onOpenSettings: () -> Unit,
        onNavigateBack: () -> Unit,
        onOpenImportDialog: () -> Unit,
        onCancelImport: () -> Unit,
) {
        val backLabel = when (page) {
                AppPage.PLAYLIST_DETAIL -> "返回歌单"
                AppPage.PLAYLISTS, AppPage.FAVORITES, AppPage.LIBRARY -> "返回首页"
                AppPage.HOME -> ""
        }
        Box(
                modifier = Modifier
                        .fillMaxWidth()
                        .drawBehind {
                                drawRect(
                                        pal.surfaceContainer.copy(
                                                alpha = (alphaProvider() * 0.72f)
                                                        .coerceIn(0.20f, 0.85f),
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
                        if (page == AppPage.HOME) {
                                BrandSettingsTrigger(pal, onOpenSettings)
                        } else {
                                Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                                        modifier = Modifier
                                                .clip(CircleShape)
                                                .clickable(onClick = onNavigateBack)
                                                .padding(
                                                        horizontal = 8.dp,
                                                        vertical = 6.dp,
                                                ),
                                ) {
                                        Icon(
                                                Icons.AutoMirrored.Rounded.ArrowBack,
                                                contentDescription = backLabel,
                                                tint = pal.onSurface,
                                                modifier = Modifier.size(21.dp),
                                        )
                                        Text(
                                                text = backLabel,
                                                fontSize = 16.sp,
                                                fontWeight = FontWeight.SemiBold,
                                                color = pal.onSurface,
                                        )
                                }
                        }
                        ImportActionPill(
                                pal = pal,
                                importing = importing,
                                onOpenImportDialog = onOpenImportDialog,
                                onCancelImport = onCancelImport,
                        )
                }
        }
}

@Composable
private fun BrandSettingsTrigger(
        pal: MonetPalette,
        onOpenSettings: () -> Unit,
) {
        // 点击左上角 LumiGTK 品牌区直接打开设置
        Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier
                        .clip(CircleShape)
                        .clickable(onClick = onOpenSettings)
                        .padding(start = 4.dp, end = 12.dp, top = 4.dp, bottom = 4.dp),
        ) {
                Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                                .size(34.dp)
                                .clip(CircleShape)
                                .background(pal.primaryContainer),
                ) {
                        Icon(
                                imageVector = Icons.Rounded.MusicNote,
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
}

@Composable
private fun ImportActionPill(
        pal: MonetPalette,
        importing: Boolean,
        onOpenImportDialog: () -> Unit,
        onCancelImport: () -> Unit,
) {
        Surface(
                onClick = {
                        if (importing) onCancelImport() else onOpenImportDialog()
                },
                shape = CircleShape,
                color = if (importing) pal.error else pal.primary,
                contentColor = if (importing) pal.onError else pal.onPrimary,
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier.padding(
                                horizontal = 16.dp,
                                vertical = 8.dp,
                        ),
                ) {
                        Icon(
                                imageVector = if (importing) {
                                        Icons.Rounded.Close
                                } else {
                                        Icons.Rounded.Download
                                },
                                contentDescription = null,
                                modifier = Modifier.size(18.dp),
                        )
                        Text(
                                text = if (importing) "取消" else "导入",
                                fontSize = 14.sp,
                                fontWeight = FontWeight.Medium,
                        )
                }
        }
}

/* ---------- 1. 三大封面入口首页（歌单 / 收藏 / 曲库） ---------- */

private fun resolvePlaylistDisplayCover(
        pl: PlaylistItem,
        trackCovers: Map<String, String>,
): String {
        if (pl.coverPath == PlaylistStore.COVER_NONE) return ""
        if (pl.coverPath.isNotEmpty()) return pl.coverPath
        return pl.trackNames.firstNotNullOfOrNull { trackCovers[it] }.orEmpty()
}

private fun resolveHomeCardDisplayCover(
        kind: HomeCardKind,
        state: LumiUiState,
): String {
        val raw = state.homeCovers[kind].orEmpty()
        if (raw == PlaylistStore.COVER_NONE) return ""
        if (raw.isNotEmpty()) return raw
        return when (kind) {
                HomeCardKind.PLAYLISTS -> state.playlists.firstNotNullOfOrNull { pl ->
                        resolvePlaylistDisplayCover(pl, state.trackCovers).ifEmpty { null }
                }.orEmpty()
                HomeCardKind.FAVORITES -> state.favorites.firstNotNullOfOrNull {
                        state.trackCovers[it]
                }.orEmpty()
                HomeCardKind.LIBRARY -> state.tracks.firstNotNullOfOrNull {
                        state.trackCovers[File(it.path).name]
                }.orEmpty()
        }
}

@Composable
private fun HomeCardsPage(
        state: LumiUiState,
        pal: MonetPalette,
        onNavigate: (AppPage, String) -> Unit,
        onOpenCardMenu: (HomeCardKind) -> Unit,
) {
        val trackNamesSet = remember(state.tracks) {
                state.tracks.mapTo(HashSet()) { File(it.path).name }
        }
        val validFavCount = remember(state.favorites, trackNamesSet) {
                state.favorites.count { it in trackNamesSet }
        }
        val plCover = remember(state.homeCovers, state.playlists, state.trackCovers) {
                resolveHomeCardDisplayCover(HomeCardKind.PLAYLISTS, state)
        }
        val favCover = remember(state.homeCovers, state.favorites, state.trackCovers) {
                resolveHomeCardDisplayCover(HomeCardKind.FAVORITES, state)
        }
        val libCover = remember(state.homeCovers, state.tracks, state.trackCovers) {
                resolveHomeCardDisplayCover(HomeCardKind.LIBRARY, state)
        }

        Column(
                modifier = Modifier
                        .fillMaxSize()
                        .verticalScroll(rememberScrollState())
                        .padding(horizontal = 16.dp, vertical = 14.dp),
                verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
                HomeEntryCoverCard(
                        kind = HomeCardKind.PLAYLISTS,
                        title = "歌单",
                        subtitle = "${state.playlists.size} 个自定义歌单",
                        coverPath = plCover,
                        icon = Icons.AutoMirrored.Rounded.QueueMusic,
                        tint = pal.primaryContainer,
                        onTint = pal.onPrimaryContainer,
                        pal = pal,
                        onClick = { onNavigate(AppPage.PLAYLISTS, "") },
                        onOpenMenu = { onOpenCardMenu(HomeCardKind.PLAYLISTS) },
                )
                HomeEntryCoverCard(
                        kind = HomeCardKind.FAVORITES,
                        title = "收藏",
                        subtitle = "$validFavCount 首喜爱曲目",
                        coverPath = favCover,
                        icon = Icons.Rounded.Favorite,
                        tint = pal.tertiaryContainer,
                        onTint = pal.onTertiaryContainer,
                        pal = pal,
                        onClick = { onNavigate(AppPage.FAVORITES, "") },
                        onOpenMenu = { onOpenCardMenu(HomeCardKind.FAVORITES) },
                )
                HomeEntryCoverCard(
                        kind = HomeCardKind.LIBRARY,
                        title = "曲库",
                        subtitle = "${state.tracks.size} 首本地曲目",
                        coverPath = libCover,
                        icon = Icons.Rounded.LibraryMusic,
                        tint = pal.secondaryContainer,
                        onTint = pal.onSecondaryContainer,
                        pal = pal,
                        onClick = { onNavigate(AppPage.LIBRARY, "") },
                        onOpenMenu = { onOpenCardMenu(HomeCardKind.LIBRARY) },
                )
        }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun HomeEntryCoverCard(
        kind: HomeCardKind,
        title: String,
        subtitle: String,
        coverPath: String,
        icon: ImageVector,
        tint: Color,
        onTint: Color,
        pal: MonetPalette,
        onClick: () -> Unit,
        onOpenMenu: () -> Unit,
) {
        val shape = RoundedCornerShape(24.dp)
        val hasCover = coverPath.isNotEmpty()

        Box(
                modifier = Modifier
                        .fillMaxWidth()
                        .height(142.dp)
                        .clip(shape)
                        .background(tint.copy(alpha = 0.75f))
                        .border(
                                1.dp,
                                pal.outlineVariant.copy(alpha = 0.42f),
                                shape,
                        )
                        .combinedClickable(
                                onClick = onClick,
                                onLongClick = onOpenMenu,
                        ),
        ) {
                if (hasCover) {
                        AsyncImage(
                                model = File(coverPath),
                                contentDescription = title,
                                contentScale = ContentScale.Crop,
                                modifier = Modifier.fillMaxSize(),
                        )
                        Box(
                                modifier = Modifier
                                        .fillMaxSize()
                                        .background(
                                                Brush.verticalGradient(
                                                        listOf(
                                                                Color.Black.copy(alpha = 0.12f),
                                                                Color.Black.copy(alpha = 0.68f),
                                                        ),
                                                ),
                                        ),
                        )
                } else {
                        Box(
                                contentAlignment = Alignment.CenterEnd,
                                modifier = Modifier
                                        .fillMaxSize()
                                        .padding(end = 26.dp),
                        ) {
                                Icon(
                                        imageVector = icon,
                                        contentDescription = null,
                                        tint = onTint.copy(alpha = 0.22f),
                                        modifier = Modifier.size(84.dp),
                                )
                        }
                }

                // 右上角三点自定义入口封面按钮
                Surface(
                        onClick = onOpenMenu,
                        shape = CircleShape,
                        color = Color.Black.copy(alpha = if (hasCover) 0.34f else 0.16f),
                        contentColor = if (hasCover) Color.White else onTint,
                        modifier = Modifier
                                .align(Alignment.TopEnd)
                                .padding(10.dp)
                                .size(34.dp),
                ) {
                        Box(contentAlignment = Alignment.Center) {
                                Icon(
                                        Icons.Rounded.MoreVert,
                                        contentDescription = "${kind.label} 封面菜单",
                                        modifier = Modifier.size(18.dp),
                                )
                        }
                }

                // 左下角标题与实时统计
                Column(
                        modifier = Modifier
                                .align(Alignment.BottomStart)
                                .padding(horizontal = 20.dp, vertical = 16.dp),
                ) {
                        Text(
                                text = title,
                                color = if (hasCover) Color.White else onTint,
                                fontSize = 22.sp,
                                fontWeight = FontWeight.Bold,
                        )
                        Text(
                                text = subtitle,
                                color = if (hasCover) {
                                        Color.White.copy(alpha = 0.84f)
                                } else {
                                        onTint.copy(alpha = 0.82f)
                                },
                                fontSize = 13.sp,
                        )
                }
        }
}

/* ---------- 2. 歌单总览页 ---------- */

@Composable
private fun PlaylistsOverviewPage(
        playlists: List<PlaylistItem>,
        trackCovers: Map<String, String>,
        pal: MonetPalette,
        onOpenPlaylist: (PlaylistItem) -> Unit,
        onCreatePlaylist: () -> Unit,
        onPickPlaylistCover: (PlaylistItem) -> Unit,
        onOpenPlaylistMenu: (PlaylistItem) -> Unit,
) {
        Column(
                modifier = Modifier
                        .fillMaxSize()
                        .padding(horizontal = 14.dp, vertical = 8.dp),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 4.dp, vertical = 6.dp),
                ) {
                        Text(
                                text = "我的歌单 (${playlists.size})",
                                color = pal.onSurface,
                                fontSize = 18.sp,
                                fontWeight = FontWeight.Bold,
                        )
                        Surface(
                                onClick = onCreatePlaylist,
                                shape = CircleShape,
                                color = pal.primary,
                                contentColor = pal.onPrimary,
                        ) {
                                Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(4.dp),
                                        modifier = Modifier.padding(
                                                horizontal = 14.dp,
                                                vertical = 8.dp,
                                        ),
                                ) {
                                        Icon(
                                                Icons.Rounded.Add,
                                                contentDescription = null,
                                                modifier = Modifier.size(16.dp),
                                        )
                                        Text(
                                                text = "添加新歌单",
                                                fontSize = 13.sp,
                                                fontWeight = FontWeight.Medium,
                                        )
                                }
                        }
                }

                if (playlists.isEmpty()) {
                        Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                        .weight(1f)
                                        .fillMaxWidth(),
                        ) {
                                Text(
                                        text = "暂无歌单，点击右上角“添加新歌单”创建",
                                        color = pal.onSurfaceVariant,
                                        fontSize = 14.sp,
                                        textAlign = TextAlign.Center,
                                )
                        }
                        return
                }

                LazyColumn(
                        contentPadding = PaddingValues(vertical = 6.dp),
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier
                                .weight(1f)
                                .fillMaxWidth(),
                ) {
                        items(playlists, key = { it.id }) { pl ->
                                val cov = resolvePlaylistDisplayCover(pl, trackCovers)
                                Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                                        modifier = Modifier
                                                .fillMaxWidth()
                                                .clip(RoundedCornerShape(16.dp))
                                                .clickable { onOpenPlaylist(pl) }
                                                .padding(
                                                        horizontal = 10.dp,
                                                        vertical = 8.dp,
                                                ),
                                ) {
                                        CircleCoverAvatar(
                                                coverPath = cov,
                                                size = 48.dp,
                                                pal = pal,
                                                onClick = { onPickPlaylistCover(pl) },
                                        )
                                        Column(modifier = Modifier.weight(1f)) {
                                                Text(
                                                        text = pl.name,
                                                        color = pal.onSurface,
                                                        fontSize = 15.sp,
                                                        fontWeight = FontWeight.SemiBold,
                                                        maxLines = 1,
                                                        overflow = TextOverflow.Ellipsis,
                                                )
                                                Text(
                                                        text = "${pl.trackNames.size} 首曲目",
                                                        color = pal.onSurfaceVariant,
                                                        fontSize = 12.sp,
                                                )
                                        }
                                        // 收口到右侧三点菜单（重命名 / 换封面 / 删除）
                                        Box(
                                                contentAlignment = Alignment.Center,
                                                modifier = Modifier
                                                        .size(38.dp)
                                                        .clip(CircleShape)
                                                        .clickable {
                                                                onOpenPlaylistMenu(pl)
                                                        },
                                        ) {
                                                Icon(
                                                        Icons.Rounded.MoreVert,
                                                        contentDescription = "歌单菜单",
                                                        tint = pal.onSurfaceVariant,
                                                        modifier = Modifier.size(20.dp),
                                                )
                                        }
                                }
                        }
                }
        }
}

/* ---------- 3. 歌单详情页 ---------- */

@Composable
private fun PlaylistDetailPage(
        playlist: PlaylistItem?,
        allTracks: List<TrackItem>,
        trackCovers: Map<String, String>,
        currentPath: String,
        pal: MonetPalette,
        onPickCover: () -> Unit,
        onAddTracks: () -> Unit,
        onOpenPlaylistMenu: () -> Unit,
        onPlayInScope: (List<TrackItem>, Int) -> Unit,
        onReorder: (Int, Int) -> Unit,
        onOpenTrackMenu: (TrackItem) -> Unit,
) {
        if (playlist == null) {
                Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier.fillMaxSize(),
                ) {
                        Text("歌单不存在", color = pal.onSurfaceVariant)
                }
                return
        }
        val byName = remember(allTracks) {
                allTracks.associateBy { File(it.path).name }
        }
        val scopedTracks = remember(playlist, byName) {
                playlist.trackNames.mapNotNull { byName[it] }
        }
        val coverPath = resolvePlaylistDisplayCover(playlist, trackCovers)

        Column(
                modifier = Modifier
                        .fillMaxSize()
                        .padding(horizontal = 14.dp, vertical = 6.dp),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                        modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 4.dp, vertical = 6.dp),
                ) {
                        CircleCoverAvatar(
                                coverPath = coverPath,
                                size = 54.dp,
                                pal = pal,
                                onClick = onPickCover,
                        )
                        Column(modifier = Modifier.weight(1f)) {
                                val shadow = wallpaperTextShadow(pal)
                                Text(
                                        text = playlist.name,
                                        color = pal.onSurface,
                                        fontSize = 18.sp,
                                        fontWeight = FontWeight.Bold,
                                        style = TextStyle(shadow = shadow),
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis,
                                )
                                Text(
                                        text = "共 ${scopedTracks.size} 首曲目",
                                        color = pal.onSurfaceVariant,
                                        fontSize = 13.sp,
                                        fontWeight = FontWeight.Medium,
                                        style = TextStyle(shadow = shadow),
                                )
                        }
                        Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                        .size(36.dp)
                                        .clip(CircleShape)
                                        .clickable(onClick = onOpenPlaylistMenu),
                        ) {
                                Icon(
                                        Icons.Rounded.MoreVert,
                                        contentDescription = "歌单选项",
                                        tint = pal.onSurfaceVariant,
                                        modifier = Modifier.size(20.dp),
                                )
                        }
                }

                Row(
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 4.dp, vertical = 6.dp),
                ) {
                        Surface(
                                onClick = {
                                        if (scopedTracks.isNotEmpty()) {
                                                onPlayInScope(scopedTracks, 0)
                                        }
                                },
                                enabled = scopedTracks.isNotEmpty(),
                                shape = CircleShape,
                                color = pal.primary,
                                contentColor = pal.onPrimary,
                        ) {
                                Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(5.dp),
                                        modifier = Modifier.padding(
                                                horizontal = 16.dp,
                                                vertical = 8.dp,
                                        ),
                                ) {
                                        Icon(
                                                Icons.Rounded.PlayArrow,
                                                contentDescription = null,
                                                modifier = Modifier.size(18.dp),
                                        )
                                        Text(
                                                text = "播放全部",
                                                fontSize = 13.sp,
                                                fontWeight = FontWeight.Medium,
                                        )
                                }
                        }
                        Surface(
                                onClick = onAddTracks,
                                shape = CircleShape,
                                color = pal.secondaryContainer,
                                contentColor = pal.onSecondaryContainer,
                        ) {
                                Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(5.dp),
                                        modifier = Modifier.padding(
                                                horizontal = 16.dp,
                                                vertical = 8.dp,
                                        ),
                                ) {
                                        Icon(
                                                Icons.Rounded.Add,
                                                contentDescription = null,
                                                modifier = Modifier.size(17.dp),
                                        )
                                        Text(
                                                text = "添加歌曲",
                                                fontSize = 13.sp,
                                                fontWeight = FontWeight.Medium,
                                        )
                                }
                        }
                }

                FramelessTrackList(
                        tracks = scopedTracks,
                        trackCovers = trackCovers,
                        currentPath = currentPath,
                        emptyText = "歌单还没有歌曲，点击上方“+ 添加歌曲”从曲库直接挑选",
                        pal = pal,
                        allowDragReorder = true,
                        onPlayTrackAt = { idx -> onPlayInScope(scopedTracks, idx) },
                        onReorderTracks = { from, to ->
                                val fromName = scopedTracks.getOrNull(from)
                                        ?.let { File(it.path).name }
                                val toName = scopedTracks.getOrNull(to)
                                        ?.let { File(it.path).name }
                                val rawFrom = if (fromName != null) {
                                        playlist.trackNames.indexOf(fromName)
                                } else {
                                        -1
                                }
                                val rawTo = if (toName != null) {
                                        playlist.trackNames.indexOf(toName)
                                } else {
                                        -1
                                }
                                if (rawFrom >= 0 && rawTo >= 0 && rawFrom != rawTo) {
                                        onReorder(rawFrom, rawTo)
                                }
                        },
                        onOpenTrackMenu = onOpenTrackMenu,
                        modifier = Modifier
                                .weight(1f)
                                .fillMaxWidth(),
                )
        }
}

/* ---------- 4. 我的收藏页 ---------- */

@Composable
private fun FavoritesPage(
        state: LumiUiState,
        pal: MonetPalette,
        onSearchChange: (String) -> Unit,
        onPlayInScope: (List<TrackItem>, Int) -> Unit,
        onOpenTrackMenu: (TrackItem) -> Unit,
) {
        val byName = remember(state.tracks) {
                state.tracks.associateBy { File(it.path).name }
        }
        val allFavs = remember(state.favorites, byName) {
                state.favorites.mapNotNull { byName[it] }
        }
        val shown = remember(allFavs, state.searchQuery, state.trackTags) {
                filterTracksByQueryAndTag(allFavs, state.searchQuery, state.trackTags)
        }

        Column(
                modifier = Modifier
                        .fillMaxSize()
                        .padding(horizontal = 14.dp, vertical = 6.dp),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 4.dp, vertical = 4.dp),
                ) {
                        Text(
                                text = "我的收藏 (${allFavs.size})",
                                color = pal.onSurface,
                                fontSize = 18.sp,
                                fontWeight = FontWeight.Bold,
                        )
                        if (allFavs.isNotEmpty()) {
                                Surface(
                                        onClick = { onPlayInScope(allFavs, 0) },
                                        shape = CircleShape,
                                        color = pal.primary,
                                        contentColor = pal.onPrimary,
                                ) {
                                        Row(
                                                verticalAlignment = Alignment.CenterVertically,
                                                horizontalArrangement = Arrangement.spacedBy(4.dp),
                                                modifier = Modifier.padding(
                                                        horizontal = 14.dp,
                                                        vertical = 7.dp,
                                                ),
                                        ) {
                                                Icon(
                                                        Icons.Rounded.PlayArrow,
                                                        contentDescription = null,
                                                        modifier = Modifier.size(17.dp),
                                                )
                                                Text("播放全部", fontSize = 13.sp)
                                        }
                                }
                        }
                }
                CompactSearchBar(
                        query = state.searchQuery,
                        placeholder = "搜索收藏歌曲或 #标签…",
                        pal = pal,
                        onQueryChange = onSearchChange,
                )
                FramelessTrackList(
                        tracks = shown,
                        trackCovers = state.trackCovers,
                        currentPath = state.currentTrackPath,
                        emptyText = "暂无收藏曲目：在播放页点亮心形或通过曲目三点菜单加入收藏",
                        pal = pal,
                        allowDragReorder = false,
                        onPlayTrackAt = { idx -> onPlayInScope(shown, idx) },
                        onReorderTracks = { _, _ -> },
                        onOpenTrackMenu = onOpenTrackMenu,
                        modifier = Modifier
                                .weight(1f)
                                .fillMaxWidth(),
                )
        }
}

/* ---------- 5. 曲库页 ---------- */

@Composable
private fun LibraryPage(
        state: LumiUiState,
        pal: MonetPalette,
        onSearchChange: (String) -> Unit,
        onPlayInScope: (List<TrackItem>, Int) -> Unit,
        onReorderLibrary: (Int, Int) -> Unit,
        onOpenTrackMenu: (TrackItem) -> Unit,
        onCycleSmartFilter: () -> Unit,
        onToggleMultiSelect: () -> Unit,
        onToggleSelectTrack: (String) -> Unit,
        onToggleSelectAllVisible: (List<TrackItem>) -> Unit,
        onOpenBatchPlaylist: () -> Unit,
        onOpenBatchTags: () -> Unit,
        onBatchFetchLyrics: () -> Unit,
        onOpenBatchDelete: () -> Unit,
) {
        val searching = state.searchQuery.trim().isNotEmpty()
        val smartOrdered = remember(state.tracks, state.smartFilter, state.trackStats) {
                applySmartPlaylistFilter(state.tracks, state.smartFilter, state.trackStats)
        }
        val shown = remember(smartOrdered, state.searchQuery, state.trackTags) {
                filterTracksByQueryAndTag(smartOrdered, state.searchQuery, state.trackTags)
        }
        val allowDrag = !searching &&
                state.smartFilter == SmartPlaylistFilter.ALL &&
                !state.multiSelectMode

        Column(
                modifier = Modifier
                        .fillMaxSize()
                        .padding(horizontal = 14.dp, vertical = 6.dp),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 4.dp, vertical = 4.dp),
                ) {
                        Text(
                                text = "本地曲库 (${shown.size})",
                                color = pal.onSurface,
                                fontSize = 18.sp,
                                fontWeight = FontWeight.Bold,
                        )
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                                Surface(
                                        onClick = onCycleSmartFilter,
                                        shape = CircleShape,
                                        color = if (state.smartFilter == SmartPlaylistFilter.ALL) {
                                                pal.surfaceContainer.copy(alpha = 0.72f)
                                        } else {
                                                pal.secondaryContainer
                                        },
                                        contentColor = if (state.smartFilter == SmartPlaylistFilter.ALL) {
                                                pal.onSurface
                                        } else {
                                                pal.onSecondaryContainer
                                        },
                                ) {
                                        Text(
                                                text = state.smartFilter.label,
                                                fontSize = 12.sp,
                                                fontWeight = FontWeight.Medium,
                                                modifier = Modifier.padding(
                                                        horizontal = 12.dp,
                                                        vertical = 6.dp,
                                                ),
                                        )
                                }
                                Surface(
                                        onClick = onToggleMultiSelect,
                                        shape = CircleShape,
                                        color = if (state.multiSelectMode) {
                                                pal.primary
                                        } else {
                                                pal.surfaceContainer.copy(alpha = 0.72f)
                                        },
                                        contentColor = if (state.multiSelectMode) {
                                                pal.onPrimary
                                        } else {
                                                pal.onSurface
                                        },
                                ) {
                                        Text(
                                                text = if (state.multiSelectMode) "完成" else "多选",
                                                fontSize = 12.sp,
                                                fontWeight = FontWeight.Medium,
                                                modifier = Modifier.padding(
                                                        horizontal = 12.dp,
                                                        vertical = 6.dp,
                                                ),
                                        )
                                }
                        }
                }
                if (state.multiSelectMode) {
                        val hasSel = state.selectedTrackPaths.isNotEmpty()
                        Row(
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                                modifier = Modifier
                                        .fillMaxWidth()
                                        .horizontalScroll(rememberScrollState())
                                        .padding(vertical = 4.dp),
                        ) {
                                BatchActionPill(
                                        label = "全选 (${state.selectedTrackPaths.size}/${shown.size})",
                                        enabled = shown.isNotEmpty(),
                                        bg = pal.secondaryContainer,
                                        fg = pal.onSecondaryContainer,
                                        onClick = { onToggleSelectAllVisible(shown) },
                                )
                                BatchActionPill(
                                        label = "+歌单",
                                        enabled = hasSel,
                                        bg = pal.surfaceContainer,
                                        fg = pal.onSurface,
                                        onClick = onOpenBatchPlaylist,
                                )
                                BatchActionPill(
                                        label = "+标签",
                                        enabled = hasSel,
                                        bg = pal.surfaceContainer,
                                        fg = pal.onSurface,
                                        onClick = onOpenBatchTags,
                                )
                                BatchActionPill(
                                        label = "匹词",
                                        enabled = hasSel,
                                        bg = pal.surfaceContainer,
                                        fg = pal.onSurface,
                                        onClick = onBatchFetchLyrics,
                                )
                                BatchActionPill(
                                        label = "删除",
                                        enabled = hasSel,
                                        bg = pal.error.copy(alpha = 0.18f),
                                        fg = pal.error,
                                        onClick = onOpenBatchDelete,
                                )
                        }
                }
                CompactSearchBar(
                        query = state.searchQuery,
                        placeholder = "搜索曲库歌曲或 #标签…",
                        pal = pal,
                        onQueryChange = onSearchChange,
                )
                FramelessTrackList(
                        tracks = shown,
                        trackCovers = state.trackCovers,
                        currentPath = state.currentTrackPath,
                        emptyText = "曲库为空：复制 B 站 / 抖音 / 快手 / YouTube / TikTok 链接后点击右上角“导入”，或在对应 App 中直接分享到 LumiGTK",
                        pal = pal,
                        allowDragReorder = allowDrag,
                        multiSelectMode = state.multiSelectMode,
                        selectedPaths = state.selectedTrackPaths,
                        onToggleSelect = onToggleSelectTrack,
                        onPlayTrackAt = { idx -> onPlayInScope(shown, idx) },
                        onReorderTracks = onReorderLibrary,
                        onOpenTrackMenu = onOpenTrackMenu,
                        modifier = Modifier
                                .weight(1f)
                                .fillMaxWidth(),
                )
        }
}

@Composable
private fun BatchActionPill(
        label: String,
        enabled: Boolean,
        bg: Color,
        fg: Color,
        onClick: () -> Unit,
) {
        Surface(
                onClick = onClick,
                enabled = enabled,
                shape = CircleShape,
                color = if (enabled) bg else bg.copy(alpha = 0.4f),
                contentColor = if (enabled) fg else fg.copy(alpha = 0.45f),
        ) {
                Text(
                        text = label,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.Medium,
                        modifier = Modifier.padding(horizontal = 12.dp, vertical = 6.dp),
                )
        }
}

private fun applySmartPlaylistFilter(
        tracks: List<TrackItem>,
        filter: SmartPlaylistFilter,
        stats: Map<String, TrackStatRecord>,
): List<TrackItem> {
        return when (filter) {
                SmartPlaylistFilter.ALL -> tracks
                SmartPlaylistFilter.MOST_PLAYED -> tracks
                        .filter { (stats[File(it.path).name]?.playCount ?: 0) > 0 }
                        .sortedByDescending { stats[File(it.path).name]?.playCount ?: 0 }
                SmartPlaylistFilter.RECENTLY_PLAYED -> tracks
                        .filter { (stats[File(it.path).name]?.lastPlayedEpoch ?: 0L) > 0L }
                        .sortedByDescending { stats[File(it.path).name]?.lastPlayedEpoch ?: 0L }
                SmartPlaylistFilter.RECENTLY_ADDED -> tracks.asReversed()
                SmartPlaylistFilter.NEVER_PLAYED -> tracks
                        .filter { (stats[File(it.path).name]?.playCount ?: 0) == 0 }
        }
}

@Composable
private fun CompactSearchBar(
        query: String,
        placeholder: String,
        pal: MonetPalette,
        onQueryChange: (String) -> Unit,
) {
        OutlinedTextField(
                value = query,
                onValueChange = onQueryChange,
                placeholder = { Text(placeholder, fontSize = 13.sp) },
                leadingIcon = {
                        Icon(
                                Icons.Rounded.Search,
                                contentDescription = null,
                                tint = pal.onSurfaceVariant,
                                modifier = Modifier.size(18.dp),
                        )
                },
                trailingIcon = if (query.isNotEmpty()) {
                        {
                                Box(
                                        contentAlignment = Alignment.Center,
                                        modifier = Modifier
                                                .size(32.dp)
                                                .clip(CircleShape)
                                                .clickable { onQueryChange("") },
                                ) {
                                        Icon(
                                                Icons.Rounded.Close,
                                                contentDescription = "清除搜索",
                                                tint = pal.onSurfaceVariant,
                                                modifier = Modifier.size(16.dp),
                                        )
                                }
                        }
                } else {
                        null
                },
                singleLine = true,
                shape = CircleShape,
                colors = OutlinedTextFieldDefaults.colors(
                        focusedBorderColor = pal.primary,
                        unfocusedBorderColor = pal.outlineVariant.copy(alpha = 0.55f),
                        focusedContainerColor = pal.surfaceContainer.copy(alpha = 0.45f),
                        unfocusedContainerColor = pal.surfaceContainer.copy(alpha = 0.32f),
                        focusedTextColor = pal.onSurface,
                        unfocusedTextColor = pal.onSurface,
                ),
                modifier = Modifier
                        .fillMaxWidth()
                        .padding(vertical = 4.dp),
        )
}

/* ---------- 通用无框通透曲目列表（带圆形封面头像与长按三点拖拽排序） ---------- */

private data class DragSwapTarget(
        val fromIndex: Int,
        val toIndex: Int,
        val offsetShift: Int,
)

private fun findDragSwapTarget(
        listState: LazyListState,
        draggedKey: String?,
        dragDeltaY: Float,
        trackCount: Int,
): DragSwapTarget? {
        val visible = listState.layoutInfo.visibleItemsInfo
        val cur = visible.firstOrNull { it.key == draggedKey } ?: return null
        val midY = cur.offset + cur.size * 0.5f + dragDeltaY
        val target = visible.firstOrNull { item ->
                item.key != cur.key &&
                        midY >= item.offset &&
                        midY <= item.offset + item.size
        } ?: return null
        if (cur.index !in 0 until trackCount ||
                target.index !in 0 until trackCount
        ) {
                return null
        }
        return DragSwapTarget(cur.index, target.index, target.offset - cur.offset)
}

@Composable
private fun FramelessTrackList(
        tracks: List<TrackItem>,
        trackCovers: Map<String, String>,
        currentPath: String,
        emptyText: String,
        pal: MonetPalette,
        allowDragReorder: Boolean,
        multiSelectMode: Boolean = false,
        selectedPaths: Set<String> = emptySet(),
        onToggleSelect: (String) -> Unit = {},
        onPlayTrackAt: (Int) -> Unit,
        onReorderTracks: (Int, Int) -> Unit,
        onOpenTrackMenu: (TrackItem) -> Unit,
        modifier: Modifier = Modifier,
) {
        val listState = rememberLazyListState()
        val haptic = LocalHapticFeedback.current
        var draggedKey by remember { mutableStateOf<String?>(null) }
        var dragDeltaY by remember { mutableFloatStateOf(0f) }
        val latestTracks by rememberUpdatedState(tracks)
        val latestReorder by rememberUpdatedState(onReorderTracks)

        fun handleDragBy(dy: Float) {
                dragDeltaY += dy
                val swap = findDragSwapTarget(
                        listState = listState,
                        draggedKey = draggedKey,
                        dragDeltaY = dragDeltaY,
                        trackCount = latestTracks.size,
                ) ?: return
                latestReorder(swap.fromIndex, swap.toIndex)
                dragDeltaY -= swap.offsetShift.toFloat()
        }

        if (tracks.isEmpty()) {
                Box(
                        contentAlignment = Alignment.Center,
                        modifier = modifier.padding(24.dp),
                ) {
                        Text(
                                text = emptyText,
                                color = pal.onSurfaceVariant,
                                fontSize = 14.sp,
                                textAlign = TextAlign.Center,
                                lineHeight = 22.sp,
                        )
                }
                return
        }

        LazyColumn(
                state = listState,
                contentPadding = PaddingValues(vertical = 4.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp),
                modifier = modifier,
        ) {
                itemsIndexed(
                        items = tracks,
                        key = { _, item -> item.path },
                ) { idx, track ->
                        val isDragged = draggedKey == track.path
                        val cov = trackCovers[File(track.path).name].orEmpty()
                        val isSelected = multiSelectMode && track.path in selectedPaths
                        TrackRow(
                                track = track,
                                coverPath = cov,
                                active = track.path == currentPath,
                                multiSelectMode = multiSelectMode,
                                selected = isSelected,
                                isDragged = isDragged,
                                dragOffsetY = if (isDragged) dragDeltaY else 0f,
                                allowDragReorder = allowDragReorder && !multiSelectMode,
                                pal = pal,
                                onClick = {
                                        if (multiSelectMode) {
                                                onToggleSelect(track.path)
                                        } else {
                                                onPlayTrackAt(idx)
                                        }
                                },
                                onMenu = {
                                        if (multiSelectMode) {
                                                onToggleSelect(track.path)
                                        } else {
                                                onOpenTrackMenu(track)
                                        }
                                },
                                onDragStart = {
                                        haptic.performHapticFeedback(
                                                HapticFeedbackType.LongPress,
                                        )
                                        draggedKey = track.path
                                        dragDeltaY = 0f
                                },
                                onDragBy = ::handleDragBy,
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

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun TrackRow(
        track: TrackItem,
        coverPath: String,
        active: Boolean,
        multiSelectMode: Boolean = false,
        selected: Boolean = false,
        isDragged: Boolean,
        dragOffsetY: Float,
        allowDragReorder: Boolean,
        pal: MonetPalette,
        onClick: () -> Unit,
        onMenu: () -> Unit,
        onDragStart: () -> Unit,
        onDragBy: (Float) -> Unit,
        onDragEnd: () -> Unit,
        modifier: Modifier = Modifier,
) {
        val bg = when {
                isDragged -> pal.surfaceHigh.copy(alpha = 0.92f)
                selected -> pal.primaryContainer.copy(alpha = 0.72f)
                active -> pal.secondaryContainer.copy(alpha = 0.78f)
                else -> Color.Transparent
        }
        val fg = when {
                selected -> pal.onPrimaryContainer
                active && !isDragged -> pal.onSecondaryContainer
                else -> pal.onSurface
        }
        val dragBorder = if (isDragged) {
                Modifier.border(1.5.dp, pal.primary, CircleShape)
        } else {
                Modifier
        }

        Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp),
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
                        .then(dragBorder)
                        .combinedClickable(onClick = onClick, onLongClick = onMenu)
                        .padding(start = 8.dp, end = 4.dp, top = 5.dp, bottom = 5.dp),
        ) {
                if (multiSelectMode) {
                        Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                        .size(22.dp)
                                        .clip(CircleShape)
                                        .background(
                                                if (selected) pal.primary else Color.Transparent,
                                        )
                                        .border(
                                                1.5.dp,
                                                if (selected) pal.primary else pal.outlineVariant,
                                                CircleShape,
                                        ),
                        ) {
                                if (selected) {
                                        Icon(
                                                imageVector = Icons.Rounded.Check,
                                                contentDescription = "已选中",
                                                tint = pal.onPrimary,
                                                modifier = Modifier.size(14.dp),
                                        )
                                }
                        }
                }
                CircleCoverAvatar(
                        coverPath = coverPath,
                        size = 38.dp,
                        pal = pal,
                        onClick = null,
                )
                Text(
                        text = track.title,
                        color = fg,
                        fontSize = 14.sp,
                        fontWeight = if (active) {
                                FontWeight.SemiBold
                        } else {
                                FontWeight.Medium
                        },
                        style = if (!active && !isDragged) {
                                TextStyle(shadow = wallpaperTextShadow(pal))
                        } else {
                                TextStyle.Default
                        },
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f),
                )
                TrackDragMenuHandle(
                        trackKey = track.path,
                        allowDrag = allowDragReorder,
                        tint = if (isDragged) pal.primary else fg.copy(alpha = 0.72f),
                        onMenu = onMenu,
                        onDragStart = onDragStart,
                        onDragBy = onDragBy,
                        onDragEnd = onDragEnd,
                )
        }
}

@Composable
private fun CircleCoverAvatar(
        coverPath: String,
        size: Dp,
        pal: MonetPalette,
        onClick: (() -> Unit)?,
) {
        val clickableMod = if (onClick != null) {
                Modifier.clickable(onClick = onClick)
        } else {
                Modifier
        }
        Box(
                contentAlignment = Alignment.Center,
                modifier = Modifier
                        .size(size)
                        .clip(CircleShape)
                        .background(pal.primaryContainer.copy(alpha = 0.85f))
                        .then(clickableMod),
        ) {
                if (coverPath.isNotEmpty()) {
                        AsyncImage(
                                model = File(coverPath),
                                contentDescription = null,
                                contentScale = ContentScale.Crop,
                                modifier = Modifier.fillMaxSize(),
                        )
                } else {
                        Icon(
                                imageVector = Icons.Rounded.MusicNote,
                                contentDescription = null,
                                tint = pal.onPrimaryContainer,
                                modifier = Modifier.size(size * 0.48f),
                        )
                }
        }
}

@Composable
private fun TrackDragMenuHandle(
        trackKey: String,
        allowDrag: Boolean,
        tint: Color,
        onMenu: () -> Unit,
        onDragStart: () -> Unit,
        onDragBy: (Float) -> Unit,
        onDragEnd: () -> Unit,
) {
        val latestMenu by rememberUpdatedState(onMenu)
        val latestStart by rememberUpdatedState(onDragStart)
        val latestBy by rememberUpdatedState(onDragBy)
        val latestEnd by rememberUpdatedState(onDragEnd)

        val dragMod = if (allowDrag) {
                Modifier.pointerInput(trackKey) {
                        detectDragGesturesAfterLongPress(
                                onDragStart = { latestStart() },
                                onDrag = { ch, amt ->
                                        ch.consume()
                                        latestBy(amt.y)
                                },
                                onDragEnd = { latestEnd() },
                                onDragCancel = { latestEnd() },
                        )
                }
        } else {
                Modifier
        }

        Box(
                contentAlignment = Alignment.Center,
                modifier = Modifier
                        .size(38.dp)
                        .clip(CircleShape)
                        .pointerInput(trackKey) {
                                detectTapGestures { latestMenu() }
                        }
                        .then(dragMod),
        ) {
                Icon(
                        imageVector = Icons.Rounded.MoreVert,
                        contentDescription = "长按拖动排序，点击更多操作",
                        tint = tint,
                        modifier = Modifier.size(18.dp),
                )
        }
}

/* ---------- 无框通透底部播放栏（点击头像或歌词展开全屏播放页） ---------- */

@Composable
private fun FramelessBottomPlayer(
        state: LumiUiState,
        pal: MonetPalette,
        onOpenNowPlaying: () -> Unit,
        onTogglePlay: () -> Unit,
        onPrev: () -> Unit,
        onNext: () -> Unit,
        onSeekMute: (Boolean) -> Unit,
        onSeekTo: (Long) -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
        onCancelImport: () -> Unit,
) {
        val curTrack = state.tracks.firstOrNull {
                it.path == state.currentTrackPath
        }
        val coverPath = curTrack?.let {
                state.trackCovers[File(it.path).name]
        }.orEmpty()
        var dragPreviewFrac by remember { mutableFloatStateOf(-1f) }
        val dur = state.durationMs
        LaunchedEffect(state.currentTrackPath) {
                dragPreviewFrac = -1f
                onSeekMute(false)
        }
        DisposableEffect(Unit) {
                onDispose { onSeekMute(false) }
        }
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
        val activeLyric = remember(state.currentLyrics, pos) {
                val idx = LyricsManager.activeIndex(state.currentLyrics, pos)
                if (idx in state.currentLyrics.indices) {
                        state.currentLyrics[idx].text
                } else {
                        ""
                }
        }

        Column(
                modifier = Modifier
                        .fillMaxWidth()
                        .navigationBarsPadding()
                        .padding(horizontal = 16.dp, vertical = 10.dp),
                verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
                // 歌曲封面头像 + 标题 + 当前歌词行（点击进入全屏沉浸播放页）
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        modifier = Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(14.dp))
                                .clickable(onClick = onOpenNowPlaying)
                                .padding(vertical = 2.dp),
                ) {
                        CircleCoverAvatar(
                                coverPath = coverPath,
                                size = 40.dp,
                                pal = pal,
                                onClick = onOpenNowPlaying,
                        )
                        val shadow = wallpaperTextShadow(pal)
                        Column(modifier = Modifier.weight(1f)) {
                                Text(
                                        text = curTrack?.title ?: "未播放",
                                        color = pal.onSurface,
                                        fontSize = 15.sp,
                                        fontWeight = FontWeight.SemiBold,
                                        style = TextStyle(shadow = shadow),
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis,
                                )
                                Text(
                                        text = if (activeLyric.isNotEmpty()) {
                                                activeLyric
                                        } else {
                                                state.statusText
                                        },
                                        color = if (activeLyric.isNotEmpty()) {
                                                pal.primary
                                        } else {
                                                pal.onSurfaceVariant
                                        },
                                        fontSize = 13.sp,
                                        fontWeight = FontWeight.Medium,
                                        style = TextStyle(shadow = shadow),
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis,
                                )
                        }
                        Text(
                                text = "${formatMmSs(pos)} / ${formatMmSs(dur)}",
                                color = pal.onSurfaceVariant,
                                fontSize = 12.sp,
                                fontWeight = FontWeight.Medium,
                                fontFamily = FontFamily.Monospace,
                                style = TextStyle(shadow = shadow),
                        )
                }

                val waveArr = remember(state.waveformBars) {
                        if (state.waveformBars.isNotEmpty()) {
                                state.waveformBars.toFloatArray()
                        } else {
                                null
                        }
                }
                val abAF = if (dur > 0L && state.abAMs >= 0L) {
                        (state.abAMs.toFloat() / dur.toFloat()).coerceIn(0f, 1f)
                } else {
                        -1f
                }
                val abBF = if (dur > 0L && state.abBMs > state.abAMs) {
                        (state.abBMs.toFloat() / dur.toFloat()).coerceIn(0f, 1f)
                } else {
                        -1f
                }

                WavyScrubber(
                        fraction = frac,
                        isPlaying = state.isPlaying && !state.nowPlayingOpen,
                        enabled = curTrack != null && dur > 0L,
                        activeColor = pal.primary,
                        inactiveColor = pal.onSurface.copy(alpha = 0.22f),
                        waveformBars = waveArr,
                        abAFraction = abAF,
                        abBFraction = abBF,
                        abAccentColor = pal.tertiary,
                        audioReactive = state.settings.audioReactive,
                        energy = state.currentEnergy,
                        onDragStart = { onSeekMute(true) },
                        onDragFraction = { dragPreviewFrac = it },
                        onSeekCommit = { f ->
                                dragPreviewFrac = -1f
                                if (dur > 0L) {
                                        onSeekTo((f * dur).toLong())
                                }
                                onSeekMute(false)
                        },
                        onSeekCancel = {
                                dragPreviewFrac = -1f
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
                                onCancel = onCancelImport,
                        )
                }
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
        val playIcon = if (isPlaying) Icons.Rounded.Pause else Icons.Rounded.PlayArrow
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
                        CircleIconButton(
                                icon = Icons.Rounded.SkipPrevious,
                                description = "上一首",
                                buttonSize = 42.dp,
                                iconSize = 22.dp,
                                bg = pal.secondaryContainer.copy(alpha = 0.88f),
                                fg = pal.onSecondaryContainer,
                                onClick = onPrev,
                        )
                        CircleIconButton(
                                icon = playIcon,
                                description = "播放或暂停",
                                buttonSize = 50.dp,
                                iconSize = 27.dp,
                                bg = pal.primary,
                                fg = pal.onPrimary,
                                onClick = onTogglePlay,
                        )
                        CircleIconButton(
                                icon = Icons.Rounded.SkipNext,
                                description = "下一首",
                                buttonSize = 42.dp,
                                iconSize = 22.dp,
                                bg = pal.secondaryContainer.copy(alpha = 0.88f),
                                fg = pal.onSecondaryContainer,
                                onClick = onNext,
                        )
                }
                ModeSelectorPill(
                        current = playMode,
                        pal = pal,
                        onSelect = onPlayModeChange,
                )
        }
}

@Composable
private fun CircleIconButton(
        icon: ImageVector,
        description: String,
        buttonSize: Dp,
        iconSize: Dp,
        bg: Color,
        fg: Color,
        onClick: () -> Unit,
) {
        Surface(
                onClick = onClick,
                shape = CircleShape,
                color = bg,
                contentColor = fg,
                modifier = Modifier.size(buttonSize),
        ) {
                Box(contentAlignment = Alignment.Center) {
                        Icon(
                                imageVector = icon,
                                contentDescription = description,
                                modifier = Modifier.size(iconSize),
                        )
                }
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
                pal.surfaceHighest.copy(alpha = 0.68f)
        }
        val fg = if (expanded) pal.onSecondaryContainer else pal.onSurface
        val bdr = if (expanded) pal.primary else pal.outlineVariant
        val arrow = if (expanded) {
                Icons.Rounded.KeyboardArrowUp
        } else {
                Icons.Rounded.KeyboardArrowDown
        }

        Box {
                Surface(
                        onClick = { expanded = !expanded },
                        shape = CircleShape,
                        color = bg,
                        contentColor = fg,
                        border = BorderStroke(if (expanded) 1.5.dp else 1.dp, bdr),
                        modifier = Modifier.height(40.dp),
                ) {
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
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
                                        imageVector = arrow,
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
                                ModeMenuItem(
                                        mode = mode,
                                        active = mode == current,
                                        pal = pal,
                                        onClick = {
                                                onSelect(mode)
                                                expanded = false
                                        },
                                )
                        }
                }
        }
}

@Composable
private fun ModeMenuItem(
        mode: PlayMode,
        active: Boolean,
        pal: MonetPalette,
        onClick: () -> Unit,
) {
        val bg = if (active) pal.secondaryContainer else Color.Transparent
        val fg = if (active) pal.onSecondaryContainer else pal.onSurface
        Surface(
                onClick = onClick,
                shape = CircleShape,
                color = bg,
                contentColor = fg,
                modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 8.dp, vertical = 2.dp),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        modifier = Modifier.padding(
                                horizontal = 12.dp,
                                vertical = 9.dp,
                        ),
                ) {
                        Icon(
                                imageVector = modeIcon(mode),
                                contentDescription = null,
                                modifier = Modifier.size(18.dp),
                        )
                        Text(
                                text = mode.label,
                                fontSize = 14.sp,
                                fontWeight = if (active) {
                                        FontWeight.SemiBold
                                } else {
                                        FontWeight.Normal
                                },
                                modifier = Modifier.weight(1f),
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

@Composable
private fun ImportProgressStrip(
        fraction: Float,
        label: String,
        pal: MonetPalette,
        onCancel: () -> Unit,
) {
        Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth(),
                ) {
                        Text(
                                text = label,
                                color = pal.primary,
                                fontSize = 12.sp,
                                fontWeight = FontWeight.Medium,
                                style = TextStyle(shadow = wallpaperTextShadow(pal)),
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                                modifier = Modifier.weight(1f),
                        )
                        Surface(
                                onClick = onCancel,
                                shape = CircleShape,
                                color = pal.error.copy(alpha = 0.18f),
                                contentColor = pal.error,
                        ) {
                                Text(
                                        text = "取消",
                                        fontSize = 11.sp,
                                        fontWeight = FontWeight.SemiBold,
                                        modifier = Modifier.padding(
                                                horizontal = 10.dp,
                                                vertical = 3.dp,
                                        ),
                                )
                        }
                }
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

private fun wallpaperTextShadow(pal: MonetPalette): Shadow {
        val isDark = (pal.surface.red + pal.surface.green + pal.surface.blue) < 1.5f
        return Shadow(
                color = if (isDark) Color(0x9E000000) else Color(0xBAFFFFFF),
                offset = Offset(0f, 1.5f),
                blurRadius = 4f,
        )
}

private fun modeIcon(mode: PlayMode): ImageVector {
        return when (mode) {
                PlayMode.SEQUENTIAL -> Icons.AutoMirrored.Rounded.PlaylistPlay
                PlayMode.LOOP -> Icons.Rounded.Repeat
                PlayMode.REPEAT_ONE -> Icons.Rounded.RepeatOne
                PlayMode.SHUFFLE -> Icons.Rounded.Shuffle
        }
}

private fun filterTracksByQueryAndTag(
        tracks: List<TrackItem>,
        query: String,
        trackTags: Map<String, String>,
): List<TrackItem> {
        val raw = query.trim().lowercase()
        if (raw.isEmpty()) {
                return tracks
        }
        if (raw.startsWith("#")) {
                val tag = raw.removePrefix("#").trim()
                if (tag.isEmpty()) {
                        return tracks
                }
                return tracks.filter { t ->
                        val csv = trackTags[File(t.path).name].orEmpty().lowercase()
                        csv.isNotEmpty() && csv.split(',').any { it.trim().contains(tag) }
                }
        }
        return tracks.filter { t ->
                t.title.lowercase().contains(raw) ||
                        trackTags[File(t.path).name].orEmpty().lowercase().contains(raw)
        }
}

private fun formatMmSs(ms: Long): String {
        val totalSec = (ms / 1000L).coerceAtLeast(0L)
        val m = totalSec / 60L
        val s = totalSec % 60L
        return "%02d:%02d".format(m, s)
}
