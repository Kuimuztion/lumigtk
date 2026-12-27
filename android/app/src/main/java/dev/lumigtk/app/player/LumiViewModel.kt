/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.player

import android.app.Application
import android.content.ComponentName
import android.graphics.Bitmap
import android.net.Uri
import android.os.SystemClock
import android.provider.DocumentsContract
import androidx.compose.ui.graphics.toArgb
import androidx.core.content.ContextCompat
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import androidx.media3.common.MediaItem
import androidx.media3.common.Player
import androidx.media3.session.MediaController
import androidx.media3.session.SessionToken
import com.google.common.util.concurrent.ListenableFuture
import dev.lumigtk.app.data.AudioFxEngine
import dev.lumigtk.app.data.AudioOptimizer
import dev.lumigtk.app.data.BackupAndUpdateManager
import dev.lumigtk.app.data.CoverStore
import dev.lumigtk.app.data.LanSyncManager
import dev.lumigtk.app.data.LanSyncPeer
import dev.lumigtk.app.data.LanSyncServerState
import dev.lumigtk.app.data.ListeningStatsSummary
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.data.PlaylistStore
import dev.lumigtk.app.data.PosterGenerator
import dev.lumigtk.app.data.SafeFileOps
import dev.lumigtk.app.data.SettingsStore
import dev.lumigtk.app.data.TrackLibrary
import dev.lumigtk.app.data.TrackMetaStore
import dev.lumigtk.app.data.TrackStatRecord
import dev.lumigtk.app.data.UpdateCheckResult
import dev.lumigtk.app.importer.VideoImporter
import dev.lumigtk.app.model.AppPage
import dev.lumigtk.app.model.CropTarget
import dev.lumigtk.app.model.EqPresets
import dev.lumigtk.app.model.HomeCardKind
import dev.lumigtk.app.model.ImportUiState
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.LyricLine
import dev.lumigtk.app.model.OptimizationUiState
import dev.lumigtk.app.model.PendingCropRequest
import dev.lumigtk.app.model.PlayMode
import dev.lumigtk.app.model.PlaylistItem
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.model.SmartPlaylistFilter
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.model.UpdateDownloadState
import dev.lumigtk.app.theme.MonetEngine
import dev.lumigtk.app.theme.MonetPalette
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File

/**
 * 主界面完整 UI 状态快照（与 Windows v1.3.0 能力 1:1 对齐）。
 */
data class LumiUiState(
        val settings: LumiSettings = LumiSettings(),
        val page: AppPage = AppPage.HOME,
        val activePlaylistId: String = "",
        val nowPlayingOpen: Boolean = false,
        val searchQuery: String = "",
        val tracks: List<TrackItem> = emptyList(),
        val playlists: List<PlaylistItem> = emptyList(),
        val favorites: List<String> = emptyList(),
        val homeCovers: Map<HomeCardKind, String> = emptyMap(),
        val trackCovers: Map<String, String> = emptyMap(),
        val currentTrackPath: String = "",
        val isPlaying: Boolean = false,
        val positionMs: Long = 0L,
        val durationMs: Long = 0L,
        val nowPlayingBlurBitmap: Bitmap? = null,
        val nowPlayingSeedColor: RgbColor? = null,
        val currentLyrics: List<LyricLine> = emptyList(),
        val currentLyricOffsetMs: Int = 0,
        val currentEnergy: Float = 0f,
        val waveformBars: List<Float> = emptyList(),
        val abAMs: Long = -1L,
        val abBMs: Long = -1L,
        val abTrackPath: String = "",
        val smartFilter: SmartPlaylistFilter = SmartPlaylistFilter.ALL,
        val multiSelectMode: Boolean = false,
        val selectedTrackPaths: Set<String> = emptySet(),
        val trackStats: Map<String, TrackStatRecord> = emptyMap(),
        val discoveredPeers: List<LanSyncPeer> = emptyList(),
        val generatedPosterPath: String = "",
        val showLyricsInNowPlaying: Boolean = true,
        val fetchingLyrics: Boolean = false,
        val upNextPaths: List<String> = emptyList(),
        val trackTags: Map<String, String> = emptyMap(),
        val lanSyncState: LanSyncServerState = LanSyncServerState(),
        val lanSyncBusy: Boolean = false,
        val statsSummary: ListeningStatsSummary? = null,
        val updateCheckResult: UpdateCheckResult? = null,
        val updateDownload: UpdateDownloadState = UpdateDownloadState(),
        val checkingUpdate: Boolean = false,
        val pendingCrop: PendingCropRequest? = null,
        val backupBusy: Boolean = false,
        val statusText: String = "就绪",
        val importState: ImportUiState = ImportUiState(),
        val optState: OptimizationUiState = OptimizationUiState(),
        val audioDirPath: String = "",
        val tempCacheBytes: Long = 0L,
        val hasCookies: Boolean = false,
        val updatingYtdl: Boolean = false,
        val sleepRemainingSec: Int = 0,
        val sleepSelectedMinutes: Int = 0,
        val pendingShareText: String = "",
)

/**
 * LumiGTK 主视图模型：统一编排三大封面首页、歌单、收藏、曲库、
 * 全屏沉浸播放页（独立封面取色隔离/模糊底图/同步歌词）、
 * 封面孤立清理、版本化音频优化、导入裁剪与 Media3 后台播放。
 */
class LumiViewModel(app: Application) : AndroidViewModel(app) {
        private val store = SettingsStore(app)
        private val library = TrackLibrary(app)
        private val optimizer = AudioOptimizer(app)
        private val coverStore = CoverStore(app)
        private val playlistStore = PlaylistStore(app)
        private val lyricsManager = LyricsManager(app)
        private val audioFx = AudioFxEngine(app)
        private val metaStore = TrackMetaStore(app)
        private val backupManager = BackupAndUpdateManager(
                context = app,
                library = library,
                coverStore = coverStore,
                lyricsManager = lyricsManager,
        )
        private val lanSync = LanSyncManager(
                context = app,
                library = library,
                coverStore = coverStore,
                lyricsManager = lyricsManager,
                metaStore = metaStore,
                playlistStore = playlistStore,
        )
        private val importer = VideoImporter(
                context = app,
                optimizer = optimizer,
                coverStore = coverStore,
                lyricsManager = lyricsManager,
        )
        private val nav = PlaybackRuntime.navigator

        private val _uiState = MutableStateFlow(LumiUiState())
        @Volatile
        private var updateDownloadCancelled = false
        private var updateDownloadJob: Job? = null
        val uiState: StateFlow<LumiUiState> = _uiState.asStateFlow()

        private var controllerFuture: ListenableFuture<MediaController>? = null
        private var controller: MediaController? = null
        private var savedVolume = 1.0f
        private var currentGainLinear = 1.0f
        private var currentFadeFactor = 1.0f
        private var seekMuted = false
        private var sleepJob: Job? = null
        private var optJob: Job? = null
        private var importJob: Job? = null
        private var coverLoadJob: Job? = null
        private var fxJob: Job? = null
        private var fadeJob: Job? = null
        private var progressJob: Job? = null
        private var lastSavedPosMs = 0L
        private var restoredLastPlayback = false
        private var suppressingTransitionPersist = false
        private var retryOptAfterPlay = false
        private var statsTrackName = ""
        private var statsAccumMs = 0L
        private var statsPlayCounted = false
        private var lastPollRealtimeMs = 0L
        private var activeQueueScope: String = "library"
        @Volatile
        private var optRescanRequested = false

        private val playerListener = object : Player.Listener {
                override fun onIsPlayingChanged(isPlaying: Boolean) {
                        _uiState.update {
                                it.copy(
                                        isPlaying = isPlaying,
                                        currentEnergy = if (isPlaying) it.currentEnergy else 0f,
                                )
                        }
                        if (isPlaying) {
                                lastPollRealtimeMs = SystemClock.elapsedRealtime()
                        } else {
                                flushListeningStats()
                        }
                        syncProgressTicker(isPlaying)
                        if (!isPlaying) {
                                pollPlayerProgress()
                                persistPlaybackCheckpoint()
                        }
                }

                override fun onMediaItemTransition(
                        mediaItem: MediaItem?,
                        reason: Int,
                ) {
                        handleMediaTransition(mediaItem?.mediaId.orEmpty())
                }

                override fun onPlaybackStateChanged(playbackState: Int) {
                        handlePlaybackStateChanged(playbackState)
                }
        }

        init {
                PlaybackRuntime.coverResolver = { name ->
                        coverStore.getCoverPath(name)
                }
                PlaybackRuntime.onSleepTick = { remSec, selMin, afterTrack ->
                        _uiState.update {
                                it.copy(
                                        sleepRemainingSec = remSec,
                                        sleepSelectedMinutes = if (afterTrack) -1 else selMin,
                                )
                        }
                }
                val cfg = store.load()
                optimizer.setTargetBitrateKbps(cfg.audioBitrateKbps)
                nav.setPlayMode(cfg.playMode)
                PlaybackRuntime.updateEqState(
                        cfg.eqEnabled,
                        cfg.eqPreset,
                        cfg.eqBands.toIntArray(),
                )
                _uiState.value = LumiUiState(
                        settings = cfg,
                        audioDirPath = library.audioDir().absolutePath,
                        statusText = "正在加载曲库…",
                        hasCookies = store.hasCookies(),
                )
                syncDesktopLyricsThemeAndConfig(cfg, null)
                viewModelScope.launch {
                        val boot = withContext(Dispatchers.IO) {
                                val tr = library.scanTracks(store.loadTrackOrder())
                                val pl = playlistStore.loadPlaylists()
                                val fv = playlistStore.loadFavorites()
                                val hc = playlistStore.loadHomeCovers()
                                val tc = coverStore.snapshotMap()
                                val tg = metaStore.loadAllTagsMap()
                                BootstrapData(tr, pl, fv, hc, tc, tg)
                        }
                        val stMap = withContext(Dispatchers.IO) {
                                metaStore.loadAllStatsMap()
                        }
                        val tracks = boot.tracks
                        nav.updateTracks(tracks)
                        val status = if (tracks.isEmpty()) {
                                "曲库为空，点击右上角“导入”添加音乐"
                        } else {
                                "共 ${tracks.size} 首曲目"
                        }
                        _uiState.update {
                                it.copy(
                                        tracks = tracks,
                                        playlists = boot.playlists,
                                        favorites = boot.favorites,
                                        homeCovers = boot.homeCovers,
                                        trackCovers = boot.trackCovers,
                                        trackTags = boot.trackTags,
                                        trackStats = stMap,
                                        statusText = status,
                                )
                        }
                        connectMediaController()
                        refreshTempCacheSize()
                        scanMissingEmbeddedCovers(tracks)
                        if (cfg.optimizeAudio) {
                                scheduleLibraryOptimization()
                        }
                }
        }

        private data class BootstrapData(
                val tracks: List<TrackItem>,
                val playlists: List<PlaylistItem>,
                val favorites: List<String>,
                val homeCovers: Map<HomeCardKind, String>,
                val trackCovers: Map<String, String>,
                val trackTags: Map<String, String>,
        )

        private fun scanMissingEmbeddedCovers(tracks: List<TrackItem>) {
                if (tracks.isEmpty()) {
                        return
                }
                viewModelScope.launch(Dispatchers.IO) {
                        var changed = false
                        for (t in tracks) {
                                val fname = File(t.path).name
                                if (coverStore.getCoverPath(fname).isEmpty()) {
                                        val hit = coverStore
                                                .extractEmbeddedCoverIfMissing(
                                                        t.path,
                                                        fname,
                                                )
                                        if (hit != null) {
                                                changed = true
                                        }
                                }
                        }
                        if (changed) {
                                val snap = coverStore.snapshotMap()
                                _uiState.update { it.copy(trackCovers = snap) }
                        }
                }
        }

        private fun handleMediaTransition(path: String) {
                flushListeningStats()
                if (path.isNotEmpty()) {
                        nav.onTrackSelected(path)
                        beginListeningStatsFor(path)
                }
                val mc = controller
                val dur = mc?.duration?.coerceAtLeast(0L) ?: 0L
                val curPos = mc?.currentPosition?.coerceAtLeast(0L) ?: 0L
                val prevPath = _uiState.value.currentTrackPath
                val trackChanged = path != prevPath
                if (suppressingTransitionPersist) {
                        _uiState.update {
                                it.copy(
                                        currentTrackPath = path,
                                        durationMs = dur,
                                        upNextPaths = nav.upNextSnapshot(),
                                        abAMs = if (trackChanged) -1L else it.abAMs,
                                        abBMs = if (trackChanged) -1L else it.abBMs,
                                        abTrackPath = if (trackChanged) "" else it.abTrackPath,
                                )
                        }
                        refreshCurrentTrackVisualsAndLyrics(path)
                        prepareTrackAudioFx(path)
                        return
                }
                _uiState.update {
                        it.copy(
                                currentTrackPath = path,
                                positionMs = curPos,
                                durationMs = dur,
                                upNextPaths = nav.upNextSnapshot(),
                                abAMs = if (trackChanged) -1L else it.abAMs,
                                abBMs = if (trackChanged) -1L else it.abBMs,
                                abTrackPath = if (trackChanged) "" else it.abTrackPath,
                        )
                }
                refreshCurrentTrackVisualsAndLyrics(path)
                prepareTrackAudioFx(path)
                if (mc?.isPlaying == true) {
                        triggerCrossfadeIn()
                }
                persistPlaybackCheckpoint(curPos)
        }

        private fun refreshCurrentTrackVisualsAndLyrics(trackPath: String) {
                coverLoadJob?.cancel()
                if (trackPath.isEmpty()) {
                        _uiState.update {
                                it.copy(
                                        nowPlayingBlurBitmap = null,
                                        nowPlayingSeedColor = null,
                                        currentLyrics = emptyList(),
                                        currentLyricOffsetMs = 0,
                                )
                        }
                        DesktopLyricsOverlay.updateTrackLyrics(
                                getApplication(),
                                "",
                                "LumiGTK",
                                emptyList(),
                        )
                        syncDesktopLyricsThemeAndConfig(
                                _uiState.value.settings,
                                null,
                        )
                        return
                }
                coverLoadJob = viewModelScope.launch {
                        val fname = File(trackPath).name
                        val (coverPath, backdrop, seed, lyrics, offsetMs) =
                                withContext(Dispatchers.IO) {
                                        val cp = coverStore.getCoverPath(fname)
                                                .ifEmpty {
                                                        coverStore
                                                                .extractEmbeddedCoverIfMissing(
                                                                        trackPath,
                                                                        fname,
                                                                ).orEmpty()
                                                }
                                        val (bmp, sd) = coverStore
                                                .loadBackdropAndSeed(cp)
                                        val lrc = lyricsManager.loadLyrics(
                                                trackPath,
                                                fname,
                                        )
                                        val off = lyricsManager.readOffsetMs(
                                                trackPath,
                                                fname,
                                        )
                                        Quint(cp, bmp, sd, lrc, off)
                                }
                        if (_uiState.value.currentTrackPath != trackPath) {
                                backdrop?.recycle()
                                return@launch
                        }
                        val snap = if (coverPath.isNotEmpty()) {
                                coverStore.snapshotMap()
                        } else {
                                _uiState.value.trackCovers
                        }
                        _uiState.update {
                                it.copy(
                                        trackCovers = snap,
                                        nowPlayingBlurBitmap = backdrop,
                                        nowPlayingSeedColor = seed,
                                        currentLyrics = lyrics,
                                        currentLyricOffsetMs = offsetMs,
                                )
                        }
                        val stNow = _uiState.value
                        val title = stNow.tracks.firstOrNull {
                                it.path == trackPath
                        }?.title ?: File(trackPath).nameWithoutExtension
                        DesktopLyricsOverlay.updateTrackLyrics(
                                getApplication(),
                                trackPath,
                                title,
                                lyrics,
                        )
                        DesktopLyricsOverlay.updatePosition(
                                getApplication(),
                                stNow.positionMs,
                        )
                        syncDesktopLyricsThemeAndConfig(stNow.settings, seed)
                }
        }

        private data class Quint<A, B, C, D, E>(
                val first: A,
                val second: B,
                val third: C,
                val fourth: D,
                val fifth: E,
        )

        private data class Quad<A, B, C, D>(
                val first: A,
                val second: B,
                val third: C,
                val fourth: D,
        )

        private fun handlePlaybackStateChanged(playbackState: Int) {
                val mc = controller ?: return
                if (playbackState == Player.STATE_ENDED) {
                        handlePlaybackEnded()
                        return
                }
                if (playbackState == Player.STATE_READY) {
                        val dur = mc.duration.coerceAtLeast(0L)
                        _uiState.update { it.copy(durationMs = dur) }
                }
        }

        private fun handlePlaybackEnded() {
                val st = _uiState.value
                val q = nav.getTracks()
                val isSeqEnd = q.size > 1 &&
                        st.settings.playMode == PlayMode.SEQUENTIAL &&
                        q.lastOrNull()?.path == st.currentTrackPath
                if (!isSeqEnd) {
                        return
                }
                _uiState.update {
                        it.copy(isPlaying = false, statusText = "播放结束")
                }
        }

        /* ---------- 导航与搜索 ---------- */

        fun navigateTo(page: AppPage, playlistId: String = "") {
                _uiState.update {
                        it.copy(
                                page = page,
                                activePlaylistId = if (page == AppPage.PLAYLIST_DETAIL) {
                                        playlistId
                                } else {
                                        it.activePlaylistId
                                },
                                searchQuery = "",
                        )
                }
        }

        fun navigateBack(): Boolean {
                val st = _uiState.value
                if (st.nowPlayingOpen) {
                        _uiState.update { it.copy(nowPlayingOpen = false) }
                        return true
                }
                return when (st.page) {
                        AppPage.PLAYLIST_DETAIL -> {
                                navigateTo(AppPage.PLAYLISTS)
                                true
                        }
                        AppPage.PLAYLISTS, AppPage.FAVORITES, AppPage.LIBRARY -> {
                                navigateTo(AppPage.HOME)
                                true
                        }
                        AppPage.HOME -> false
                }
        }

        fun openNowPlaying() {
                if (_uiState.value.currentTrackPath.isEmpty()) {
                        if (_uiState.value.tracks.isNotEmpty()) {
                                playTrackInScope(_uiState.value.tracks, 0)
                        } else {
                                setStatus("曲库为空，请先导入音乐")
                                return
                        }
                }
                _uiState.update { it.copy(nowPlayingOpen = true) }
        }

        fun closeNowPlaying() {
                _uiState.update { it.copy(nowPlayingOpen = false) }
        }

        fun setSearchQuery(query: String) {
                _uiState.update { it.copy(searchQuery = query) }
        }

        fun toggleShowLyrics() {
                _uiState.update {
                        it.copy(
                                showLyricsInNowPlaying = !it.showLyricsInNowPlaying,
                        )
                }
        }

        /* ---------- 音频优化后台循环 ---------- */

        private fun scheduleLibraryOptimization() {
                if (!_uiState.value.settings.optimizeAudio) {
                        return
                }
                if (optJob?.isActive == true) {
                        optRescanRequested = true
                        return
                }
                optRescanRequested = false
                optJob = viewModelScope.launch {
                        runOptimizationLoop()
                }
        }

        private suspend fun runOptimizationLoop() {
                var totalOpt = 0
                var totalSkipped = 0
                var totalFailed = 0
                var totalSaved = 0L

                do {
                        optRescanRequested = false
                        val part = withContext(Dispatchers.IO) {
                                optimizer.optimizeLibrary(
                                        audioDir = library.audioDir(),
                                        currentPlayingPath = {
                                                _uiState.value.currentTrackPath
                                        },
                                        isCancelled = { !isActive },
                                        onProgress = ::handleOptProgress,
                                )
                        }
                        totalOpt += part.optimizedCount
                        totalSkipped += part.skippedBusyCount
                        totalFailed += part.failedCount
                        totalSaved += part.bytesSaved
                } while (optRescanRequested && _uiState.value.settings.optimizeAudio)

                val summary = AudioOptimizer.OptSummary(
                        optimizedCount = totalOpt,
                        skippedBusyCount = totalSkipped,
                        failedCount = totalFailed,
                        bytesSaved = totalSaved,
                )
                finishLibraryOptimization(summary)
                if (optRescanRequested && _uiState.value.settings.optimizeAudio) {
                        scheduleLibraryOptimization()
                }
        }

        private fun handleOptProgress(prog: AudioOptimizer.OptProgress) {
                val nextOpt = OptimizationUiState(
                        running = true,
                        doneCount = prog.doneCount,
                        totalCount = prog.totalCount,
                        currentTitle = prog.currentTitle,
                        currentFraction = prog.currentFraction,
                        bytesSaved = prog.bytesSaved,
                        inFlightSavedBytes = prog.inFlightSavedBytes,
                )
                if (prog.libraryChanged) {
                        syncReferencesOnTrackRename(prog.oldName, prog.newName)
                        val order = syncOrderAfterOptimize(
                                prog.oldName,
                                prog.newName,
                        )
                        val refreshed = library.scanTracks(order)
                        syncNavigatorPreservingScope(refreshed)
                        val snap = coverStore.snapshotMap()
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        trackCovers = snap,
                                        optState = nextOpt,
                                )
                        }
                        return
                }
                _uiState.update { st ->
                        val status = prog.statusText.ifEmpty { st.statusText }
                        st.copy(optState = nextOpt, statusText = status)
                }
        }

        private fun syncReferencesOnTrackRename(
                oldName: String,
                newName: String,
        ) {
                if (oldName.isEmpty() || newName.isEmpty() || oldName == newName) {
                        return
                }
                coverStore.onTrackRename(oldName, newName)
                lyricsManager.onTrackRename(oldName, newName)
                audioFx.onTrackRenamed(oldName, newName)
                metaStore.onTrackRenamed(oldName, newName)
                val (nextPl, nextFav) = playlistStore.onTrackRename(
                        _uiState.value.playlists,
                        _uiState.value.favorites,
                        oldName,
                        newName,
                )
                val nextTags = metaStore.loadAllTagsMap()
                _uiState.update {
                        it.copy(
                                playlists = nextPl,
                                favorites = nextFav,
                                trackTags = nextTags,
                        )
                }
        }

        private fun syncOrderAfterOptimize(
                oldName: String,
                newName: String,
        ): List<String> {
                val saved = store.loadTrackOrder()
                if (oldName.isEmpty() || newName.isEmpty() ||
                        oldName == newName || saved.isEmpty()
                ) {
                        return saved
                }
                val mapped = saved.map { if (it == oldName) newName else it }
                store.saveTrackOrder(mapped)
                return mapped
        }

        private suspend fun finishLibraryOptimization(
                summary: AudioOptimizer.OptSummary,
        ) {
                if (summary.skippedBusyCount > 0) {
                        retryOptAfterPlay = true
                }
                if (summary.optimizedCount <= 0) {
                        _uiState.update {
                                it.copy(optState = OptimizationUiState())
                        }
                        return
                }
                val refreshed = withContext(Dispatchers.IO) {
                        library.scanTracks(store.loadTrackOrder())
                }
                syncNavigatorPreservingScope(refreshed)
                val mb = "%.1f".format(summary.bytesSaved / (1024.0 * 1024.0))
                val msg = "曲库体积优化完成：优化 ${summary.optimizedCount} 首，释放 $mb MB"
                _uiState.update {
                        it.copy(
                                tracks = refreshed,
                                optState = OptimizationUiState(),
                                statusText = msg,
                        )
                }
                refreshTempCacheSize()
        }

        /* ---------- MediaController 连接与进度轮询 ---------- */

        @androidx.annotation.OptIn(androidx.media3.common.util.UnstableApi::class)
        private fun connectMediaController() {
                val ctx = getApplication<Application>()
                val token = SessionToken(
                        ctx,
                        ComponentName(ctx, PlaybackService::class.java),
                )
                val future = MediaController.Builder(ctx, token).buildAsync()
                controllerFuture = future
                future.addListener(
                        { onControllerReady(future) },
                        ContextCompat.getMainExecutor(ctx),
                )
        }

        private fun onControllerReady(
                future: ListenableFuture<MediaController>,
        ) {
                val mc = runCatching { future.get() }.getOrNull() ?: return
                controller = mc
                mc.addListener(playerListener)
                mc.setPlaybackSpeed(_uiState.value.settings.playbackSpeed)
                if (!syncFromActivePlayer(mc)) {
                        restoreLastPlaybackIfNeeded(mc)
                }
        }

        private fun syncFromActivePlayer(mc: MediaController): Boolean {
                val curPath = mc.currentMediaItem?.mediaId.orEmpty()
                if (curPath.isEmpty()) {
                        return false
                }
                nav.onTrackSelected(curPath)
                _uiState.update {
                        it.copy(
                                currentTrackPath = curPath,
                                isPlaying = mc.isPlaying,
                                positionMs = mc.currentPosition.coerceAtLeast(0L),
                                durationMs = mc.duration.coerceAtLeast(0L),
                        )
                }
                syncProgressTicker(mc.isPlaying)
                refreshCurrentTrackVisualsAndLyrics(curPath)
                return true
        }

        private fun restoreLastPlaybackIfNeeded(mc: MediaController) {
                if (restoredLastPlayback) {
                        return
                }
                restoredLastPlayback = true
                val cfg = _uiState.value.settings
                if (!cfg.rememberPlayback || cfg.lastTrackName.isEmpty()) {
                        return
                }
                val track = _uiState.value.tracks.firstOrNull {
                        File(it.path).name == cfg.lastTrackName
                } ?: return
                nav.onTrackSelected(track.path)
                val cover = coverStore.getCoverPath(cfg.lastTrackName)
                suppressingTransitionPersist = true
                try {
                        mc.setMediaItem(PlaybackRuntime.buildMediaItem(track, cover))
                        mc.setPlaybackSpeed(cfg.playbackSpeed)
                        mc.prepare()
                        if (cfg.lastPositionMs > 0L) {
                                mc.seekTo(cfg.lastPositionMs)
                        }
                        mc.pause()
                } finally {
                        suppressingTransitionPersist = false
                }
                lastSavedPosMs = cfg.lastPositionMs
                _uiState.update {
                        it.copy(
                                currentTrackPath = track.path,
                                isPlaying = false,
                                positionMs = cfg.lastPositionMs,
                                statusText = "已恢复上次播放位置",
                        )
                }
                refreshCurrentTrackVisualsAndLyrics(track.path)
        }

        private fun syncProgressTicker(playing: Boolean) {
                if (!playing) {
                        progressJob?.cancel()
                        progressJob = null
                        return
                }
                if (progressJob?.isActive == true) {
                        return
                }
                progressJob = viewModelScope.launch {
                        lastPollRealtimeMs = SystemClock.elapsedRealtime()
                        while (isActive) {
                                pollPlayerProgress()
                                val step = if (_uiState.value.settings.audioReactive) {
                                        100L
                                } else {
                                        200L
                                }
                                delay(step)
                        }
                }
        }

        private fun pollPlayerProgress() {
                val mc = controller ?: return
                if (mc.mediaItemCount == 0) {
                        return
                }
                val pos = mc.currentPosition.coerceAtLeast(0L)
                val dur = mc.duration.coerceAtLeast(0L)
                val playing = mc.isPlaying
                val stAb = _uiState.value
                if (playing && stAb.abAMs >= 0L && stAb.abBMs > stAb.abAMs + 300L &&
                        pos >= stAb.abBMs
                ) {
                        mc.seekTo(stAb.abAMs)
                }
                val nowRt = SystemClock.elapsedRealtime()
                if (playing && statsTrackName.isNotEmpty()) {
                        val dt = if (lastPollRealtimeMs > 0L) {
                                (nowRt - lastPollRealtimeMs).coerceIn(0L, 1000L)
                        } else {
                                0L
                        }
                        statsAccumMs += dt
                        if (!statsPlayCounted && statsAccumMs >= 15_000L) {
                                statsPlayCounted = true
                                val fn = statsTrackName
                                viewModelScope.launch(Dispatchers.IO) {
                                        metaStore.recordPlay(fn, addPlay = true, addSec = 0L)
                                }
                        }
                }
                lastPollRealtimeMs = nowRt
                if (playing && kotlin.math.abs(pos - lastSavedPosMs) >= 5000L) {
                        persistPlaybackCheckpoint(pos)
                }
                val energy = if (playing && _uiState.value.settings.audioReactive) {
                        audioFx.sampleEnergy(pos)
                } else {
                        0f
                }
                _uiState.update { st ->
                        if (st.positionMs == pos && st.durationMs == dur &&
                                st.isPlaying == playing &&
                                kotlin.math.abs(st.currentEnergy - energy) < 0.015f
                        ) {
                                return@update st
                        }
                        st.copy(
                                positionMs = pos,
                                durationMs = dur,
                                isPlaying = playing,
                                currentEnergy = energy,
                        )
                }
        }

        private fun beginListeningStatsFor(trackPath: String) {
                statsTrackName = if (trackPath.isNotEmpty()) File(trackPath).name else ""
                statsAccumMs = 0L
                statsPlayCounted = false
                lastPollRealtimeMs = SystemClock.elapsedRealtime()
        }

        private fun flushListeningStats() {
                val fn = statsTrackName
                val sec = statsAccumMs / 1000L
                statsAccumMs %= 1000L
                if (fn.isEmpty() || sec <= 0L) {
                        return
                }
                viewModelScope.launch(Dispatchers.IO) {
                        metaStore.recordPlay(fn, addPlay = false, addSec = sec)
                }
        }

        private fun applyEffectiveVolume() {
                val mc = controller ?: return
                if (seekMuted) {
                        mc.volume = 0f
                        return
                }
                val gain = if (_uiState.value.settings.replayGain) {
                        currentGainLinear
                } else {
                        1.0f
                }
                mc.volume = (savedVolume * gain * currentFadeFactor).coerceIn(0f, 1.0f)
        }

        private fun prepareTrackAudioFx(trackPath: String) {
                fxJob?.cancel()
                audioFx.clearActiveEnvelope()
                currentGainLinear = 1.0f
                applyEffectiveVolume()
                _uiState.update { it.copy(waveformBars = emptyList()) }
                if (trackPath.isEmpty()) {
                        return
                }
                val fname = File(trackPath).name
                fxJob = viewModelScope.launch {
                        val (gainDb, envSnap) = withContext(Dispatchers.IO) {
                                var env = audioFx.readEnvelopeSnapshot(fname)
                                var cachedDb = audioFx.getGainDb(fname)
                                if (cachedDb == null || env == null) {
                                        val measured = audioFx.analyzeTrack(trackPath, fname)
                                        if (measured != null) cachedDb = measured
                                        env = audioFx.readEnvelopeSnapshot(fname)
                                }
                                Pair(cachedDb, env)
                        }
                        if (_uiState.value.currentTrackPath != trackPath) {
                                return@launch
                        }
                        audioFx.commitActiveEnvelope(fname, envSnap)
                        val wf = if (envSnap != null) {
                                audioFx.sampleWaveform(64).toList()
                        } else {
                                emptyList()
                        }
                        if (gainDb != null) {
                                currentGainLinear = AudioFxEngine.dbToLinear(gainDb)
                                applyEffectiveVolume()
                        }
                        _uiState.update { it.copy(waveformBars = wf) }
                }
        }

        private fun triggerCrossfadeIn() {
                fadeJob?.cancel()
                val fadeMs = _uiState.value.settings.crossfadeMs
                if (fadeMs <= 0) {
                        currentFadeFactor = 1.0f
                        applyEffectiveVolume()
                        return
                }
                currentFadeFactor = 0.05f
                applyEffectiveVolume()
                fadeJob = viewModelScope.launch {
                        val startRt = SystemClock.elapsedRealtime()
                        while (isActive) {
                                val elapsed = SystemClock.elapsedRealtime() - startRt
                                if (elapsed >= fadeMs) {
                                        break
                                }
                                currentFadeFactor = (0.05f + 0.95f * (elapsed.toFloat() / fadeMs))
                                        .coerceIn(0.05f, 1.0f)
                                applyEffectiveVolume()
                                delay(30L)
                        }
                        currentFadeFactor = 1.0f
                        applyEffectiveVolume()
                }
        }

        private fun persistPlaybackCheckpoint(posOverride: Long = -1L) {
                val st = _uiState.value
                if (!st.settings.rememberPlayback || st.currentTrackPath.isEmpty()) {
                        return
                }
                val fname = File(st.currentTrackPath).name
                val pos = if (posOverride >= 0L) posOverride else st.positionMs
                lastSavedPosMs = pos
                store.saveLastPlayback(fname, pos)
        }

        /* ---------- 播放控制与队列作用域 ---------- */

        private fun startPlayingTrack(track: TrackItem) {
                val mc = controller
                if (mc == null) {
                        setStatus("播放引擎正在启动，请稍候")
                        return
                }
                flushListeningStats()
                nav.onTrackSelected(track.path)
                beginListeningStatsFor(track.path)
                val cover = coverStore.getCoverPath(File(track.path).name)
                mc.setMediaItem(PlaybackRuntime.buildMediaItem(track, cover))
                mc.setPlaybackSpeed(_uiState.value.settings.playbackSpeed)
                mc.prepare()
                mc.play()
                _uiState.update {
                        it.copy(
                                currentTrackPath = track.path,
                                isPlaying = true,
                                positionMs = 0L,
                                abAMs = -1L,
                                abBMs = -1L,
                                abTrackPath = "",
                                upNextPaths = nav.upNextSnapshot(),
                                statusText = "正在播放",
                        )
                }
                syncProgressTicker(true)
                refreshCurrentTrackVisualsAndLyrics(track.path)
                prepareTrackAudioFx(track.path)
                triggerCrossfadeIn()
                persistPlaybackCheckpoint(0L)
                if (retryOptAfterPlay) {
                        retryOptAfterPlay = false
                        scheduleLibraryOptimization()
                }
        }

        private fun syncNavigatorPreservingScope(
                allTracks: List<TrackItem>,
                playlists: List<PlaylistItem> = _uiState.value.playlists,
                favorites: List<String> = _uiState.value.favorites,
        ) {
                val byName = allTracks.associateBy { File(it.path).name }
                nav.updateLibraryLookup(allTracks)
                val scoped: List<TrackItem> = when {
                        activeQueueScope == "favorites" -> {
                                favorites.mapNotNull { byName[it] }
                        }
                        activeQueueScope.startsWith("pl:") -> {
                                val pid = activeQueueScope.removePrefix("pl:")
                                val pl = playlists.firstOrNull { it.id == pid }
                                pl?.trackNames?.mapNotNull { byName[it] }.orEmpty()
                        }
                        else -> allTracks
                }
                nav.updateTracks(if (scoped.isNotEmpty()) scoped else allTracks)
        }

        /**
         * 在指定列表作用域（曲库 / 收藏 / 具体歌单）中播放指定下标曲目。
         */
        fun playTrackInScope(
                scopeTracks: List<TrackItem>,
                index: Int,
                scopeKey: String = "",
        ) {
                if (index !in scopeTracks.indices) {
                        return
                }
                if (scopeKey.isNotEmpty()) {
                        activeQueueScope = scopeKey
                } else {
                        val st = _uiState.value
                        activeQueueScope = when (st.page) {
                                AppPage.FAVORITES -> "favorites"
                                AppPage.PLAYLIST_DETAIL -> "pl:${st.activePlaylistId}"
                                else -> "library"
                        }
                }
                nav.updateTracks(scopeTracks)
                startPlayingTrack(scopeTracks[index])
        }

        fun playTrackAt(index: Int) {
                playTrackInScope(_uiState.value.tracks, index)
        }

        fun togglePlayPause() {
                val mc = controller ?: return
                val st = _uiState.value
                if (st.currentTrackPath.isEmpty() || mc.mediaItemCount == 0) {
                        if (st.tracks.isNotEmpty()) {
                                playTrackAt(0)
                        } else {
                                setStatus("曲库为空，请先复制链接再导入")
                        }
                        return
                }
                if (mc.isPlaying) {
                        mc.pause()
                        persistPlaybackCheckpoint()
                        setStatus("已暂停")
                        return
                }
                if (mc.playbackState == Player.STATE_ENDED) {
                        mc.seekTo(0L)
                }
                mc.play()
                setStatus("正在播放")
        }

        fun playPrev() {
                if (nav.getTracks().isEmpty()) {
                        nav.updateTracks(_uiState.value.tracks)
                }
                val prev = nav.prevTrack() ?: return
                startPlayingTrack(prev)
        }

        fun playNext() {
                if (nav.getTracks().isEmpty()) {
                        nav.updateTracks(_uiState.value.tracks)
                }
                val next = nav.nextTrack(naturalEnd = false)
                if (next == null) {
                        setStatus("已经是最后一首")
                        return
                }
                startPlayingTrack(next)
        }

        fun reorderTracks(fromIndex: Int, toIndex: Int) {
                val cur = _uiState.value.tracks
                if (fromIndex !in cur.indices || toIndex !in cur.indices ||
                        fromIndex == toIndex
                ) {
                        return
                }
                val mutable = cur.toMutableList()
                mutable.add(toIndex, mutable.removeAt(fromIndex))
                nav.updateTracks(mutable)
                store.saveTrackOrder(mutable.map { File(it.path).name })
                _uiState.update { it.copy(tracks = mutable) }
        }

        fun setSeekMute(muted: Boolean) {
                seekMuted = muted
                applyEffectiveVolume()
        }

        /* ---------- 待播队列（下一首播放 / 加入队列） ---------- */

        fun playNextTrack(track: TrackItem) {
                if (nav.playNext(track.path)) {
                        _uiState.update {
                                it.copy(
                                        upNextPaths = nav.upNextSnapshot(),
                                        statusText = "已设为下一首播放：${track.title}",
                                )
                        }
                }
        }

        fun enqueueTrack(track: TrackItem) {
                if (nav.enqueue(track.path)) {
                        _uiState.update {
                                it.copy(
                                        upNextPaths = nav.upNextSnapshot(),
                                        statusText = "已加入待播队列：${track.title}",
                                )
                        }
                }
        }

        fun removeUpNextAt(index: Int) {
                nav.removeUpNext(index)
                _uiState.update { it.copy(upNextPaths = nav.upNextSnapshot()) }
        }

        fun clearUpNextQueue() {
                nav.clearUpNext()
                _uiState.update {
                        it.copy(
                                upNextPaths = emptyList(),
                                statusText = "已清空待播队列",
                        )
                }
        }

        /* ---------- 歌词时间轴微调 ---------- */

        fun shiftCurrentLyricsOffset(deltaMs: Int) {
                val path = _uiState.value.currentTrackPath
                if (path.isEmpty()) {
                        return
                }
                viewModelScope.launch {
                        val fname = File(path).name
                        val newOff = withContext(Dispatchers.IO) {
                                lyricsManager.shiftOffset(path, fname, deltaMs)
                        }
                        if (newOff == null) {
                                setStatus("当前曲目没有可微调的歌词文件")
                                return@launch
                        }
                        val reloaded = withContext(Dispatchers.IO) {
                                lyricsManager.loadLyrics(path, fname)
                        }
                        val label = if (newOff == 0) {
                                "歌词时间轴偏移已归零"
                        } else {
                                val sec = newOff / 1000.0
                                "歌词偏移已调至 %+.1fs".format(sec)
                        }
                        _uiState.update {
                                it.copy(
                                        currentLyrics = reloaded,
                                        currentLyricOffsetMs = newOff,
                                        statusText = label,
                                )
                        }
                        val stNow = _uiState.value
                        val title = stNow.tracks.firstOrNull {
                                it.path == path
                        }?.title ?: File(path).nameWithoutExtension
                        DesktopLyricsOverlay.updateTrackLyrics(
                                getApplication(),
                                path,
                                title,
                                reloaded,
                        )
                        DesktopLyricsOverlay.updatePosition(
                                getApplication(),
                                stNow.positionMs,
                        )
                }
        }

        /* ---------- 标签 / 无损裁剪 / 听歌统计 / 局域网同步 / 迁移备份 / 更新检测 ---------- */

        fun setTrackTags(track: TrackItem, rawTags: String) {
                viewModelScope.launch {
                        val fname = File(track.path).name
                        val updatedMap = withContext(Dispatchers.IO) {
                                metaStore.setTags(fname, rawTags)
                                metaStore.loadAllTagsMap()
                        }
                        val saved = updatedMap[fname].orEmpty()
                        val msg = if (saved.isEmpty()) {
                                "已清除“${track.title}”的标签"
                        } else {
                                "已更新标签：$saved"
                        }
                        _uiState.update {
                                it.copy(trackTags = updatedMap, statusText = msg)
                        }
                }
        }

        fun trimTrackLossless(
                track: TrackItem,
                startSec: Double,
                endSec: Double,
        ) {
                if (_uiState.value.currentTrackPath == track.path) {
                        stopPlayback()
                }
                setStatus("正在无损裁剪“${track.title}”…")
                viewModelScope.launch {
                        val fname = File(track.path).name
                        val res = withContext(Dispatchers.IO) {
                                audioFx.trimTrackLossless(
                                        track.path,
                                        fname,
                                        startSec,
                                        endSec,
                                )
                        }
                        val refreshed = withContext(Dispatchers.IO) {
                                library.scanTracks(store.loadTrackOrder())
                        }
                        syncNavigatorPreservingScope(refreshed)
                        val msg = res.getOrElse { e ->
                                "裁剪失败：${e.message.orEmpty()}"
                        }
                        _uiState.update {
                                it.copy(tracks = refreshed, statusText = msg)
                        }
                }
        }

        fun loadListeningStats() {
                viewModelScope.launch {
                        flushListeningStats()
                        val summary = withContext(Dispatchers.IO) {
                                metaStore.getSummary()
                        }
                        _uiState.update { it.copy(statsSummary = summary) }
                }
        }

        fun dismissListeningStats() {
                _uiState.update { it.copy(statsSummary = null) }
        }

        fun toggleLanSyncServer() {
                viewModelScope.launch {
                        val next = withContext(Dispatchers.IO) {
                                if (lanSync.status().running) {
                                        lanSync.stopServer()
                                        lanSync.status()
                                } else {
                                        lanSync.startServer()
                                }
                        }
                        val msg = if (next.running) {
                                "局域网同步服务已启动：${next.endpoint}（PIN ${next.pin}）"
                        } else {
                                "已停止局域网同步服务"
                        }
                        _uiState.update {
                                it.copy(lanSyncState = next, statusText = msg)
                        }
                }
        }

        fun pullFromLanPeer(hostPort: String, pin: String) {
                if (_uiState.value.lanSyncBusy) {
                        return
                }
                _uiState.update {
                        it.copy(lanSyncBusy = true, statusText = "正在连接局域网设备拉取增量曲库…")
                }
                viewModelScope.launch {
                        val res = withContext(Dispatchers.IO) {
                                lanSync.pullFromPeer(hostPort, pin)
                        }
                        val boot = withContext(Dispatchers.IO) {
                                val tr = library.scanTracks(store.loadTrackOrder())
                                val pl = playlistStore.loadPlaylists()
                                val fv = playlistStore.loadFavorites()
                                val hc = playlistStore.loadHomeCovers()
                                val tc = coverStore.snapshotMap()
                                val tg = metaStore.loadAllTagsMap()
                                BootstrapData(tr, pl, fv, hc, tc, tg)
                        }
                        syncNavigatorPreservingScope(boot.tracks, boot.playlists, boot.favorites)
                        _uiState.update {
                                it.copy(
                                        lanSyncBusy = false,
                                        tracks = boot.tracks,
                                        playlists = boot.playlists,
                                        favorites = boot.favorites,
                                        trackCovers = boot.trackCovers,
                                        trackTags = boot.trackTags,
                                        statusText = res.message,
                                )
                        }
                }
        }

        fun discoverLanPeers() {
                viewModelScope.launch {
                        val peers = withContext(Dispatchers.IO) {
                                lanSync.discoverPeers(500)
                        }
                        _uiState.update { it.copy(discoveredPeers = peers) }
                }
        }

        /* ---------- v1.5.0：均衡器 / A-B 复读 / 智能合集 / 批量操作 / 整夹导入 / 编词 / 海报 ---------- */

        fun setEqEnabled(enabled: Boolean) {
                updateSettings { it.copy(eqEnabled = enabled) }
                val cfg = _uiState.value.settings
                PlaybackRuntime.updateEqState(
                        cfg.eqEnabled,
                        cfg.eqPreset,
                        cfg.eqBands.toIntArray(),
                )
                setStatus(if (enabled) "已启用原生 5 段均衡器" else "已关闭原生 5 段均衡器")
        }

        fun selectEqPreset(preset: Int) {
                val p = preset.coerceIn(0, EqPresets.labels.lastIndex)
                val gains = EqPresets.gainsFor(p)
                updateSettings {
                        it.copy(eqEnabled = true, eqPreset = p, eqBands = gains)
                }
                PlaybackRuntime.updateEqState(true, p, gains.toIntArray())
                setStatus("均衡器已切换为「${EqPresets.labels[p]}」")
        }

        fun setAbPointA() {
                val st = _uiState.value
                if (st.currentTrackPath.isEmpty()) return
                if (st.abAMs >= 0L && st.abBMs > st.abAMs) {
                        _uiState.update {
                                it.copy(
                                        abAMs = -1L,
                                        abBMs = -1L,
                                        statusText = "已清除 A-B 复读区间",
                                )
                        }
                } else {
                        val pos = st.positionMs.coerceAtLeast(0L)
                        val keepB = if (st.abBMs > pos + 300L) st.abBMs else -1L
                        val m = pos / 60_000L
                        val s = (pos / 1000L) % 60L
                        _uiState.update {
                                it.copy(
                                        abAMs = pos,
                                        abBMs = keepB,
                                        abTrackPath = it.currentTrackPath,
                                        statusText = "已设定 A 点：%02d:%02d".format(m, s),
                                )
                        }
                }
        }

        fun setAbPointB() {
                val st = _uiState.value
                if (st.currentTrackPath.isEmpty()) return
                val a = if (st.abAMs >= 0L) st.abAMs else 0L
                val pos = st.positionMs.coerceAtLeast(0L)
                if (pos <= a + 300L) {
                        setStatus("B 点须晚于 A 点 0.3 秒以上")
                        return
                }
                _uiState.update {
                        it.copy(
                                abAMs = a,
                                abBMs = pos,
                                abTrackPath = it.currentTrackPath,
                                statusText = "A-B 区间循环复读已生效",
                        )
                }
        }

        fun trimAbRange() {
                val st = _uiState.value
                val trk = st.tracks.firstOrNull { it.path == st.currentTrackPath } ?: return
                if (st.abAMs < 0L || st.abBMs <= st.abAMs + 500L) {
                        setStatus("请先设定有效的 A/B 区间后再一键裁剪")
                        return
                }
                if (st.abTrackPath.isNotEmpty() && st.abTrackPath != st.currentTrackPath) {
                        _uiState.update { it.copy(abAMs = -1L, abBMs = -1L, abTrackPath = "") }
                        setStatus("曲目已切换，请重新设置 A-B 区间")
                        return
                }
                val startSec = st.abAMs / 1000.0
                val endSec = st.abBMs / 1000.0
                _uiState.update { it.copy(abAMs = -1L, abBMs = -1L, abTrackPath = "") }
                trimTrackLossless(trk, startSec, endSec)
        }

        fun cycleSmartFilter() {
                val next = _uiState.value.smartFilter.next()
                viewModelScope.launch {
                        val stats = withContext(Dispatchers.IO) {
                                metaStore.loadAllStatsMap()
                        }
                        _uiState.update {
                                it.copy(
                                        smartFilter = next,
                                        trackStats = stats,
                                        statusText = "动态合集：${next.label}",
                                )
                        }
                }
        }

        fun toggleMultiSelectMode() {
                _uiState.update {
                        it.copy(
                                multiSelectMode = !it.multiSelectMode,
                                selectedTrackPaths = emptySet(),
                        )
                }
        }

        fun toggleSelectTrack(path: String) {
                _uiState.update { st ->
                        val next = if (path in st.selectedTrackPaths) {
                                st.selectedTrackPaths - path
                        } else {
                                st.selectedTrackPaths + path
                        }
                        st.copy(selectedTrackPaths = next)
                }
        }

        fun toggleSelectAllVisible(visiblePaths: List<String>) {
                _uiState.update { st ->
                        val allSelected = visiblePaths.isNotEmpty() &&
                                visiblePaths.all { it in st.selectedTrackPaths }
                        val next = if (allSelected) {
                                st.selectedTrackPaths - visiblePaths.toSet()
                        } else {
                                st.selectedTrackPaths + visiblePaths
                        }
                        st.copy(selectedTrackPaths = next)
                }
        }

        fun batchAddSelectedToPlaylist(playlistName: String) {
                val sel = _uiState.value.selectedTrackPaths
                if (sel.isEmpty() || playlistName.isBlank()) return
                val fnames = sel.map { File(it).name }
                viewModelScope.launch {
                        val cur = _uiState.value.playlists
                        val (nextPls, targetId) = withContext(Dispatchers.IO) {
                                val existing = cur.firstOrNull {
                                        it.name.equals(playlistName.trim(), ignoreCase = true)
                                }
                                if (existing != null) {
                                        playlistStore.addTracksToPlaylist(
                                                cur,
                                                existing.id,
                                                fnames,
                                        ).first to existing.id
                                } else {
                                        val (createdList, newPl) = playlistStore.createPlaylist(
                                                cur,
                                                playlistName.trim(),
                                        )
                                        val id = newPl?.id.orEmpty()
                                        val updated = if (id.isNotEmpty()) {
                                                playlistStore.addTracksToPlaylist(
                                                        createdList,
                                                        id,
                                                        fnames,
                                                ).first
                                        } else {
                                                createdList
                                        }
                                        updated to id
                                }
                        }
                        _uiState.update {
                                it.copy(
                                        playlists = nextPls,
                                        multiSelectMode = false,
                                        selectedTrackPaths = emptySet(),
                                        statusText = if (targetId.isNotEmpty()) {
                                                "已将 ${fnames.size} 首曲目加入歌单「${playlistName.trim()}」"
                                        } else {
                                                "批量加入歌单失败"
                                        },
                                )
                        }
                }
        }

        fun batchSetSelectedTags(rawTags: String) {
                val sel = _uiState.value.selectedTrackPaths
                if (sel.isEmpty()) return
                viewModelScope.launch {
                        val updatedMap = withContext(Dispatchers.IO) {
                                sel.forEach { p -> metaStore.setTags(File(p).name, rawTags) }
                                metaStore.loadAllTagsMap()
                        }
                        _uiState.update {
                                it.copy(
                                        trackTags = updatedMap,
                                        multiSelectMode = false,
                                        selectedTrackPaths = emptySet(),
                                        statusText = "已批量更新 ${sel.size} 首曲目标签",
                                )
                        }
                }
        }

        fun batchFetchLyricsForSelected() {
                val sel = _uiState.value.selectedTrackPaths
                if (sel.isEmpty()) return
                val targets = _uiState.value.tracks.filter { it.path in sel }
                _uiState.update {
                        it.copy(
                                fetchingLyrics = true,
                                multiSelectMode = false,
                                selectedTrackPaths = emptySet(),
                                statusText = "正在批量匹配 ${targets.size} 首曲目歌词…",
                        )
                }
                viewModelScope.launch {
                        var okCnt = 0
                        withContext(Dispatchers.IO) {
                                targets.forEach { trk ->
                                        val r = lyricsManager.fetchOnlineLyrics(
                                                File(trk.path).name,
                                                trk.title,
                                        )
                                        if (r.first) okCnt++
                                }
                        }
                        val cur = _uiState.value.currentTrackPath
                        if (cur.isNotEmpty()) {
                                refreshCurrentTrackVisualsAndLyrics(cur)
                        }
                        _uiState.update {
                                it.copy(
                                        fetchingLyrics = false,
                                        statusText = "批量歌词匹配完成：成功 $okCnt / ${targets.size} 首",
                                )
                        }
                }
        }

        fun batchDeleteSelected() {
                val sel = _uiState.value.selectedTrackPaths
                if (sel.isEmpty()) return
                val targets = _uiState.value.tracks.filter { it.path in sel }
                if (_uiState.value.currentTrackPath in sel) {
                        stopPlayback()
                }
                viewModelScope.launch {
                        val curPl = _uiState.value.playlists
                        val curFav = _uiState.value.favorites
                        var nextPl = curPl
                        var nextFav = curFav
                        var deleted = 0
                        val (refreshed, snap, tags) = withContext(Dispatchers.IO) {
                                targets.forEach { trk ->
                                        val fn = File(trk.path).name
                                        if (library.deleteTrack(trk)) {
                                                optimizer.removeRecord(fn)
                                                coverStore.onTrackDelete(fn)
                                                lyricsManager.onTrackDelete(fn)
                                                audioFx.onTrackDeleted(fn)
                                                metaStore.onTrackDeleted(fn)
                                                val p = playlistStore.onTrackDelete(
                                                        nextPl,
                                                        nextFav,
                                                        fn,
                                                )
                                                nextPl = p.first
                                                nextFav = p.second
                                                deleted++
                                        }
                                }
                                val tr = library.scanTracks(store.loadTrackOrder())
                                Triple(tr, coverStore.snapshotMap(), metaStore.loadAllTagsMap())
                        }
                        syncNavigatorPreservingScope(refreshed, nextPl, nextFav)
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        playlists = nextPl,
                                        favorites = nextFav,
                                        trackCovers = snap,
                                        trackTags = tags,
                                        multiSelectMode = false,
                                        selectedTrackPaths = emptySet(),
                                        statusText = "已批量删除 $deleted 首曲目",
                                )
                        }
                        refreshTempCacheSize()
                }
        }

        fun readCurrentRawLrc(onLoaded: (String) -> Unit) {
                val path = _uiState.value.currentTrackPath
                if (path.isEmpty()) {
                        onLoaded("")
                        return
                }
                viewModelScope.launch {
                        val raw = withContext(Dispatchers.IO) {
                                lyricsManager.readRawLrc(path, File(path).name)
                        }
                        onLoaded(raw)
                }
        }

        fun saveCurrentRawLrc(rawLrc: String) {
                val path = _uiState.value.currentTrackPath
                if (path.isEmpty()) return
                viewModelScope.launch {
                        val fn = File(path).name
                        val ok = withContext(Dispatchers.IO) {
                                lyricsManager.saveRawLrc(fn, rawLrc)
                        }
                        if (ok) {
                                val reloaded = withContext(Dispatchers.IO) {
                                        lyricsManager.loadLyrics(path, fn)
                                }
                                _uiState.update {
                                        it.copy(
                                                currentLyrics = reloaded,
                                                showLyricsInNowPlaying = true,
                                                statusText = "已保存应用内编辑的同步歌词",
                                        )
                                }
                                val title = _uiState.value.tracks
                                        .firstOrNull { it.path == path }?.title
                                        ?: File(path).nameWithoutExtension
                                DesktopLyricsOverlay.updateTrackLyrics(
                                        getApplication(),
                                        path,
                                        title,
                                        reloaded,
                                )
                        } else {
                                setStatus("保存歌词失败")
                        }
                }
        }

        fun exportLyricsPoster(pal: MonetPalette) {
                val st = _uiState.value
                val trk = st.tracks.firstOrNull { it.path == st.currentTrackPath } ?: return
                viewModelScope.launch {
                        val file = withContext(Dispatchers.IO) {
                                val fn = File(trk.path).name
                                val cov = coverStore.getCoverPath(fn)
                                val lines = if (st.currentLyrics.isNotEmpty()) {
                                        val ai = LyricsManager.activeIndex(
                                                st.currentLyrics,
                                                st.positionMs,
                                        )
                                        val start = (ai - 1).coerceAtLeast(0)
                                        st.currentLyrics.drop(start).take(4).map { it.text }
                                } else {
                                        listOf(trk.title)
                                }
                                PosterGenerator.generateLyricsCard(
                                        getApplication(),
                                        trk.title,
                                        cov,
                                        lines,
                                        pal,
                                )
                        }
                        if (file != null) {
                                _uiState.update {
                                        it.copy(
                                                generatedPosterPath = file.absolutePath,
                                                statusText = "已生成 M3 莫奈歌词卡片 PNG",
                                        )
                                }
                        } else {
                                setStatus("生成歌词卡片失败")
                        }
                }
        }

        fun exportStatsPoster(pal: MonetPalette) {
                viewModelScope.launch {
                        flushListeningStats()
                        val file = withContext(Dispatchers.IO) {
                                val summary = metaStore.getSummary()
                                PosterGenerator.generateStatsPoster(
                                        getApplication(),
                                        summary,
                                        pal,
                                )
                        }
                        if (file != null) {
                                _uiState.update {
                                        it.copy(
                                                generatedPosterPath = file.absolutePath,
                                                statusText = "已生成 M3 莫奈听歌足迹海报 PNG",
                                        )
                                }
                        } else {
                                setStatus("生成听歌足迹海报失败")
                        }
                }
        }

        fun clearGeneratedPosterSignal() {
                _uiState.update { it.copy(generatedPosterPath = "") }
        }

        fun importLocalFolder(treeUri: Uri) {
                setStatus("正在递归扫描所选文件夹音频…")
                viewModelScope.launch {
                        val added = withContext(Dispatchers.IO) {
                                scanAndImportDocumentTree(treeUri)
                        }
                        if (added > 0) {
                                val (refreshed, snap) = withContext(Dispatchers.IO) {
                                        library.scanTracks(store.loadTrackOrder()) to
                                                coverStore.snapshotMap()
                                }
                                syncNavigatorPreservingScope(refreshed)
                                _uiState.update {
                                        it.copy(
                                                tracks = refreshed,
                                                trackCovers = snap,
                                                statusText = "整夹扫描导入完成：新增 $added 首本地音频",
                                        )
                                }
                                if (_uiState.value.settings.optimizeAudio) {
                                        scheduleLibraryOptimization()
                                }
                        } else {
                                setStatus("所选文件夹未发现可导入的新音频文件")
                        }
                }
        }

        private fun scanAndImportDocumentTree(treeUri: Uri): Int {
                val cr = getApplication<Application>().contentResolver
                val rootDocId = runCatching {
                        DocumentsContract.getTreeDocumentId(treeUri)
                }.getOrNull() ?: return 0
                val existing = library.audioDir().listFiles()
                        ?.map { it.name.lowercase() }
                        ?.toHashSet()
                        ?: HashSet()
                var added = 0

                fun walk(docId: String, depth: Int) {
                        if (depth > 3 || added >= 300) return
                        val childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(
                                treeUri,
                                docId,
                        )
                        val proj = arrayOf(
                                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                                DocumentsContract.Document.COLUMN_MIME_TYPE,
                        )
                        runCatching {
                                cr.query(childrenUri, proj, null, null, null)?.use { c ->
                                        while (c.moveToNext() && added < 300) {
                                                val cid = c.getString(0) ?: continue
                                                val cname = c.getString(1) ?: continue
                                                val mime = c.getString(2).orEmpty()
                                                if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                                                        walk(cid, depth + 1)
                                                } else if (TrackLibrary.isSupportedAudio(cname) &&
                                                        cname.lowercase() !in existing
                                                ) {
                                                        val docUri = DocumentsContract
                                                                .buildDocumentUriUsingTree(
                                                                        treeUri,
                                                                        cid,
                                                                )
                                                        val item = library.importLocalAudio(docUri)
                                                                .getOrNull()
                                                        if (item != null) {
                                                                val fn = File(item.path).name
                                                                existing.add(fn.lowercase())
                                                                coverStore
                                                                        .extractEmbeddedCoverIfMissing(
                                                                                item.path,
                                                                                fn,
                                                                        )
                                                                added++
                                                        }
                                                }
                                        }
                                }
                        }
                }

                walk(rootDocId, 0)
                return added
        }

        fun exportBackupToUri(uri: Uri, includeAudio: Boolean) {
                if (_uiState.value.backupBusy) {
                        return
                }
                _uiState.update {
                        it.copy(backupBusy = true, statusText = "正在打包 .lumibak 跨端迁移包…")
                }
                viewModelScope.launch {
                        flushListeningStats()
                        val res = withContext(Dispatchers.IO) {
                                backupManager.exportToUri(uri, includeAudio)
                        }
                        val msg = res.fold(
                                onSuccess = { n -> "已导出跨端迁移包（共 $n 个文件）" },
                                onFailure = { e -> "导出迁移包失败：${e.message.orEmpty()}" },
                        )
                        _uiState.update {
                                it.copy(backupBusy = false, statusText = msg)
                        }
                }
        }

        fun importBackupFromUri(uri: Uri) {
                if (_uiState.value.backupBusy) {
                        return
                }
                _uiState.update {
                        it.copy(backupBusy = true, statusText = "正在从 .lumibak 迁移包恢复数据…")
                }
                viewModelScope.launch {
                        val res = withContext(Dispatchers.IO) {
                                backupManager.importFromUri(uri)
                        }
                        val boot = withContext(Dispatchers.IO) {
                                audioFx.reloadCache()
                                val tr = library.scanTracks(store.loadTrackOrder())
                                val pl = playlistStore.loadPlaylists()
                                val fv = playlistStore.loadFavorites()
                                val hc = playlistStore.loadHomeCovers()
                                val tc = coverStore.snapshotMap()
                                val tg = metaStore.loadAllTagsMap()
                                BootstrapData(tr, pl, fv, hc, tc, tg)
                        }
                        syncNavigatorPreservingScope(boot.tracks, boot.playlists, boot.favorites)
                        val msg = res.fold(
                                onSuccess = { n -> "迁移包恢复完成（已同步 $n 个文件）" },
                                onFailure = { e -> "恢复迁移包失败：${e.message.orEmpty()}" },
                        )
                        _uiState.update {
                                it.copy(
                                        backupBusy = false,
                                        tracks = boot.tracks,
                                        playlists = boot.playlists,
                                        favorites = boot.favorites,
                                        homeCovers = boot.homeCovers,
                                        trackCovers = boot.trackCovers,
                                        trackTags = boot.trackTags,
                                        statusText = msg,
                                )
                        }
                }
        }

        fun checkOfficialUpdate() {
                if (_uiState.value.checkingUpdate) {
                        return
                }
                _uiState.update {
                        it.copy(checkingUpdate = true, statusText = "正在检测官方服务器最新版本…")
                }
                viewModelScope.launch {
                        val app = getApplication<Application>()
                        val curVer = runCatching {
                                @Suppress("DEPRECATION")
                                app.packageManager.getPackageInfo(app.packageName, 0)
                                        .versionName
                        }.getOrNull().orEmpty().ifEmpty { "1.4.4" }
                        val res = withContext(Dispatchers.IO) {
                                backupManager.checkOfficialUpdate(curVer)
                        }
                        _uiState.update {
                                it.copy(
                                        checkingUpdate = false,
                                        updateCheckResult = res,
                                        statusText = res.summary,
                                )
                        }
                }
        }

        fun dismissUpdateResult() {
                cancelAutoUpdateDownload()
                _uiState.update {
                        it.copy(
                                updateCheckResult = null,
                                updateDownload = UpdateDownloadState(),
                        )
                }
        }

        fun startAutoUpdateDownload() {
                val info = _uiState.value.updateCheckResult ?: return
                if (!info.canAutoUpdate || _uiState.value.updateDownload.downloading) {
                        return
                }
                updateDownloadCancelled = false
                _uiState.update {
                        it.copy(
                                updateDownload = UpdateDownloadState(
                                        downloading = true,
                                        fraction = 0.02f,
                                        statusText = "正在连接官方服务器下载 APK…",
                                ),
                        )
                }
                updateDownloadJob = viewModelScope.launch {
                        val res = withContext(Dispatchers.IO) {
                                backupManager.downloadAndVerifyApk(
                                        info = info,
                                        onProgress = { dl, tot, st ->
                                                val f = if (tot > 0L) {
                                                        (dl.toFloat() / tot.toFloat()).coerceIn(0f, 1f)
                                                } else {
                                                        0.15f
                                                }
                                                _uiState.update { cur ->
                                                        cur.copy(
                                                                updateDownload = cur.updateDownload.copy(
                                                                        downloading = true,
                                                                        fraction = f,
                                                                        statusText = st,
                                                                        errorText = "",
                                                                ),
                                                        )
                                                }
                                        },
                                        isCancelled = { updateDownloadCancelled },
                                )
                        }
                        if (updateDownloadCancelled) {
                                _uiState.update {
                                        it.copy(
                                                updateDownload = UpdateDownloadState(
                                                        statusText = "已取消更新下载",
                                                ),
                                                statusText = "已取消更新下载",
                                        )
                                }
                                return@launch
                        }
                        res.onSuccess { apkFile ->
                                _uiState.update {
                                        it.copy(
                                                updateDownload = UpdateDownloadState(
                                                        downloading = false,
                                                        fraction = 1f,
                                                        statusText = "SHA-256 与包签名校验通过，正在调起系统安装器…",
                                                        verifiedApkPath = apkFile.absolutePath,
                                                ),
                                                statusText = "安装包校验通过，正在准备更新…",
                                        )
                                }
                        }.onFailure { err ->
                                val msg = err.message ?: "安装包下载或校验失败"
                                _uiState.update {
                                        it.copy(
                                                updateDownload = UpdateDownloadState(
                                                        downloading = false,
                                                        fraction = 0f,
                                                        errorText = msg,
                                                ),
                                                statusText = msg,
                                        )
                                }
                        }
                }
        }

        fun cancelAutoUpdateDownload() {
                updateDownloadCancelled = true
                backupManager.cancelActiveDownload()
                updateDownloadJob?.cancel()
                updateDownloadJob = null
                _uiState.update {
                        if (it.updateDownload.downloading) {
                                it.copy(
                                        updateDownload = UpdateDownloadState(
                                                statusText = "已取消更新下载",
                                        ),
                                )
                        } else {
                                it
                        }
                }
        }

        fun clearVerifiedApkSignal() {
                _uiState.update {
                        it.copy(
                                updateDownload = it.updateDownload.copy(
                                        verifiedApkPath = "",
                                ),
                        )
                }
        }

        /* ---------- 统一可视化图片位置裁剪工作流 ---------- */

        fun stageCropFromUri(target: CropTarget, uri: Uri) {
                viewModelScope.launch {
                        val app = getApplication<Application>()
                        val tmp = withContext(Dispatchers.IO) {
                                val f = File(
                                        app.cacheDir,
                                        "crop_stage_${System.currentTimeMillis()}.tmp",
                                )
                                val ok = runCatching {
                                        app.contentResolver.openInputStream(uri)?.use { ins ->
                                                SafeFileOps.copyStreamBounded(
                                                        ins, f, SafeFileOps.MAX_IMAGE_BYTES,
                                                )
                                        } ?: false
                                }.getOrDefault(false)
                                if (ok && f.isFile && f.length() > 0L) f else {
                                        f.delete()
                                        null
                                }
                        }
                        if (tmp == null) {
                                setStatus("读取所选图片失败")
                                return@launch
                        }
                        openCropRequest(target, tmp.absolutePath, ownsTemp = true)
                }
        }

        fun stageCropFromExistingFile(target: CropTarget, filePath: String) {
                if (filePath.isEmpty() || filePath == PlaylistStore.COVER_NONE ||
                        !File(filePath).isFile
                ) {
                        setStatus("当前无图片封面，请先选择“更换封面并裁剪”")
                        return
                }
                openCropRequest(target, filePath, ownsTemp = false)
        }

        private fun openCropRequest(
                target: CropTarget,
                path: String,
                ownsTemp: Boolean,
        ) {
                val (title, aspect, circle) = when (target) {
                        is CropTarget.TrackCover -> Triple("调整歌曲封面位置与裁剪", 1f, true)
                        is CropTarget.PlaylistCover -> Triple("调整歌单封面位置与裁剪", 1f, true)
                        is CropTarget.HomeCardCover -> Triple("调整入口封面位置与裁剪", 2.2f, false)
                        is CropTarget.Wallpaper -> Triple("调整壁纸位置与裁剪", 9f / 16f, false)
                }
                val old = _uiState.value.pendingCrop
                if (old != null && old.ownsTempFile) {
                        File(old.imagePath).delete()
                }
                _uiState.update {
                        it.copy(
                                pendingCrop = PendingCropRequest(
                                        target = target,
                                        imagePath = path,
                                        ownsTempFile = ownsTemp,
                                        title = title,
                                        aspectRatio = aspect,
                                        circleGuide = circle,
                                ),
                        )
                }
        }

        fun dismissPendingCrop() {
                val old = _uiState.value.pendingCrop
                if (old != null && old.ownsTempFile) {
                        File(old.imagePath).delete()
                }
                _uiState.update { it.copy(pendingCrop = null) }
        }

        fun applyPendingCrop(cx: Float, cy: Float, cw: Float, ch: Float) {
                val req = _uiState.value.pendingCrop ?: return
                _uiState.update { it.copy(pendingCrop = null) }
                viewModelScope.launch {
                        val srcFile = File(req.imagePath)
                        try {
                                when (val tgt = req.target) {
                                        is CropTarget.TrackCover -> {
                                                val fname = File(tgt.trackPath).name
                                                val saved = withContext(Dispatchers.IO) {
                                                        coverStore.setCustomCoverCropped(
                                                                fname, srcFile, cx, cy, cw, ch,
                                                        )
                                                }
                                                if (saved == null) {
                                                        setStatus("保存歌曲封面失败")
                                                } else {
                                                        val snap = coverStore.snapshotMap()
                                                        _uiState.update {
                                                                it.copy(
                                                                        trackCovers = snap,
                                                                        statusText = "已裁剪并持久化保存歌曲封面",
                                                                )
                                                        }
                                                        if (_uiState.value.currentTrackPath == tgt.trackPath) {
                                                                refreshCurrentTrackVisualsAndLyrics(tgt.trackPath)
                                                        }
                                                }
                                        }
                                        is CropTarget.PlaylistCover -> {
                                                val updated = withContext(Dispatchers.IO) {
                                                        playlistStore.setPlaylistCoverCropped(
                                                                _uiState.value.playlists,
                                                                tgt.playlistId,
                                                                srcFile, cx, cy, cw, ch,
                                                        )
                                                }
                                                if (updated == null) {
                                                        setStatus("保存歌单封面失败")
                                                } else {
                                                        _uiState.update {
                                                                it.copy(
                                                                        playlists = updated,
                                                                        statusText = "已裁剪并更新歌单封面",
                                                                )
                                                        }
                                                }
                                        }
                                        is CropTarget.HomeCardCover -> {
                                                val updated = withContext(Dispatchers.IO) {
                                                        playlistStore.setHomeCoverCropped(
                                                                _uiState.value.homeCovers,
                                                                tgt.kind,
                                                                srcFile, cx, cy, cw, ch,
                                                        )
                                                }
                                                if (updated == null) {
                                                        setStatus("保存入口封面失败")
                                                } else {
                                                        _uiState.update {
                                                                it.copy(
                                                                        homeCovers = updated,
                                                                        statusText = "已裁剪并更新“${tgt.kind.label}”入口封面",
                                                                )
                                                        }
                                                }
                                        }
                                        is CropTarget.Wallpaper -> {
                                                val res = withContext(Dispatchers.IO) {
                                                        store.importWallpaperCropped(
                                                                srcFile, cx, cy, cw, ch,
                                                        )
                                                }
                                                if (res == null) {
                                                        setStatus("设置壁纸失败")
                                                } else {
                                                        val (path, seed) = res
                                                        updateSettings { s ->
                                                                s.copy(
                                                                        wallpaperPath = path,
                                                                        seedColor = seed ?: s.seedColor,
                                                                )
                                                        }
                                                        setStatus("已裁剪壁纸并提取 Monet 配色")
                                                }
                                        }
                                }
                                refreshTempCacheSize()
                        } finally {
                                if (req.ownsTempFile) {
                                        srcFile.delete()
                                }
                        }
                }
        }

        fun seekTo(ms: Long) {
                val mc = controller ?: return
                val dur = _uiState.value.durationMs
                val clamped = if (dur > 0L) ms.coerceIn(0L, dur) else 0L
                mc.seekTo(clamped)
                _uiState.update { it.copy(positionMs = clamped) }
                DesktopLyricsOverlay.updatePosition(getApplication(), clamped)
        }

        /* ---------- 歌单 / 收藏 / 首页三大封面（全部落盘 IO 下沉至 Dispatchers.IO） ---------- */

        fun createPlaylist(name: String) {
                viewModelScope.launch {
                        val (updated, created) = withContext(Dispatchers.IO) {
                                playlistStore.createPlaylist(
                                        _uiState.value.playlists,
                                        name,
                                )
                        }
                        if (created == null) {
                                setStatus("歌单名称不能为空")
                                return@launch
                        }
                        _uiState.update {
                                it.copy(
                                        playlists = updated,
                                        statusText = "已创建歌单“${created.name}”",
                                )
                        }
                }
        }

        fun renamePlaylist(playlistId: String, newName: String) {
                viewModelScope.launch {
                        val updated = withContext(Dispatchers.IO) {
                                playlistStore.renamePlaylist(
                                        _uiState.value.playlists,
                                        playlistId,
                                        newName,
                                )
                        }
                        if (updated == null) {
                                setStatus("歌单名称不能为空")
                                return@launch
                        }
                        _uiState.update {
                                it.copy(playlists = updated, statusText = "已更新歌单名称")
                        }
                }
        }

        fun deletePlaylist(playlistId: String) {
                viewModelScope.launch {
                        val updated = withContext(Dispatchers.IO) {
                                playlistStore.deletePlaylist(
                                        _uiState.value.playlists,
                                        playlistId,
                                )
                        }
                        _uiState.update { st ->
                                val backToList = st.page == AppPage.PLAYLIST_DETAIL &&
                                        st.activePlaylistId == playlistId
                                st.copy(
                                        playlists = updated,
                                        page = if (backToList) AppPage.PLAYLISTS else st.page,
                                        activePlaylistId = if (backToList) "" else st.activePlaylistId,
                                        statusText = "已删除歌单",
                                )
                        }
                        refreshTempCacheSize()
                }
        }

        fun setPlaylistCover(playlistId: String, uri: Uri) {
                viewModelScope.launch {
                        val updated = withContext(Dispatchers.IO) {
                                playlistStore.setPlaylistCover(
                                        _uiState.value.playlists,
                                        playlistId,
                                        uri,
                                )
                        }
                        if (updated == null) {
                                setStatus("保存歌单封面失败")
                                return@launch
                        }
                        _uiState.update {
                                it.copy(
                                        playlists = updated,
                                        statusText = "已更新歌单封面",
                                )
                        }
                        refreshTempCacheSize()
                }
        }

        fun addTracksToPlaylist(playlistId: String, trackFileNames: List<String>) {
                viewModelScope.launch {
                        val (updated, added) = withContext(Dispatchers.IO) {
                                playlistStore.addTracksToPlaylist(
                                        _uiState.value.playlists,
                                        playlistId,
                                        trackFileNames,
                                )
                        }
                        val plName = updated.firstOrNull { it.id == playlistId }?.name.orEmpty()
                        val msg = if (added > 0) {
                                "已添加 $added 首曲目到“$plName”"
                        } else {
                                "所选曲目已在歌单中"
                        }
                        _uiState.update { it.copy(playlists = updated, statusText = msg) }
                }
        }

        fun removeTrackFromPlaylist(playlistId: String, trackFileName: String) {
                viewModelScope.launch {
                        val updated = withContext(Dispatchers.IO) {
                                playlistStore.removeTrackFromPlaylist(
                                        _uiState.value.playlists,
                                        playlistId,
                                        trackFileName,
                                )
                        }
                        _uiState.update {
                                it.copy(playlists = updated, statusText = "已从歌单移除曲目")
                        }
                }
        }

        fun moveTrackInPlaylist(
                playlistId: String,
                fromIndex: Int,
                toIndex: Int,
        ) {
                viewModelScope.launch {
                        val updated = withContext(Dispatchers.IO) {
                                playlistStore.moveTrackInPlaylist(
                                        _uiState.value.playlists,
                                        playlistId,
                                        fromIndex,
                                        toIndex,
                                )
                        }
                        _uiState.update { it.copy(playlists = updated) }
                }
        }

        fun toggleFavorite(track: TrackItem) {
                viewModelScope.launch {
                        val fname = File(track.path).name
                        val (next, added) = withContext(Dispatchers.IO) {
                                playlistStore.toggleFavorite(
                                        _uiState.value.favorites,
                                        fname,
                                )
                        }
                        val msg = if (added) "已收藏“${track.title}”" else "已取消收藏“${track.title}”"
                        _uiState.update { it.copy(favorites = next, statusText = msg) }
                }
        }

        fun setHomeCardCover(kind: HomeCardKind, uri: Uri) {
                viewModelScope.launch {
                        val updated = withContext(Dispatchers.IO) {
                                playlistStore.setHomeCover(
                                        _uiState.value.homeCovers,
                                        kind,
                                        uri,
                                )
                        }
                        if (updated == null) {
                                setStatus("保存入口封面失败")
                                return@launch
                        }
                        _uiState.update {
                                it.copy(
                                        homeCovers = updated,
                                        statusText = "已更新“${kind.label}”入口封面",
                                )
                        }
                        refreshTempCacheSize()
                }
        }

        fun setPlaylistCoverNone(playlistId: String) {
                viewModelScope.launch {
                        val updated = withContext(Dispatchers.IO) {
                                playlistStore.setPlaylistCoverNone(
                                        _uiState.value.playlists,
                                        playlistId,
                                )
                        }
                        _uiState.update {
                                it.copy(
                                        playlists = updated,
                                        statusText = "已切换为初始无图歌单封面",
                                )
                        }
                        refreshTempCacheSize()
                }
        }

        fun clearPlaylistCover(playlistId: String) {
                viewModelScope.launch {
                        val (updated, changed) = withContext(Dispatchers.IO) {
                                playlistStore.clearPlaylistCover(
                                        _uiState.value.playlists,
                                        playlistId,
                                )
                        }
                        val msg = if (changed) {
                                "已恢复自动跟随歌单曲目封面"
                        } else {
                                "当前已处于自动跟随封面模式"
                        }
                        _uiState.update { it.copy(playlists = updated, statusText = msg) }
                        refreshTempCacheSize()
                }
        }

        fun setHomeCardCoverNone(kind: HomeCardKind) {
                viewModelScope.launch {
                        val updated = withContext(Dispatchers.IO) {
                                playlistStore.setHomeCoverNone(
                                        _uiState.value.homeCovers,
                                        kind,
                                )
                        }
                        _uiState.update {
                                it.copy(
                                        homeCovers = updated,
                                        statusText = "已将“${kind.label}”切换为初始无图封面",
                                )
                        }
                        refreshTempCacheSize()
                }
        }

        fun clearHomeCardCover(kind: HomeCardKind) {
                viewModelScope.launch {
                        val (updated, changed) = withContext(Dispatchers.IO) {
                                playlistStore.clearHomeCover(
                                        _uiState.value.homeCovers,
                                        kind,
                                )
                        }
                        val msg = if (changed) {
                                "已恢复“${kind.label}”自动跟随封面"
                        } else {
                                "当前已处于自动跟随封面模式"
                        }
                        _uiState.update { it.copy(homeCovers = updated, statusText = msg) }
                        refreshTempCacheSize()
                }
        }

        /* ---------- 歌曲封面与同步歌词 ---------- */

        fun setCustomTrackCover(track: TrackItem, uri: Uri) {
                viewModelScope.launch {
                        val fname = File(track.path).name
                        val saved = withContext(Dispatchers.IO) {
                                coverStore.setCustomCover(fname, uri)
                        }
                        if (saved == null) {
                                setStatus("保存歌曲封面失败")
                                return@launch
                        }
                        val snap = coverStore.snapshotMap()
                        _uiState.update {
                                it.copy(
                                        trackCovers = snap,
                                        statusText = "已更换并持久化保存歌曲封面",
                                )
                        }
                        if (_uiState.value.currentTrackPath == track.path) {
                                refreshCurrentTrackVisualsAndLyrics(track.path)
                        }
                        refreshTempCacheSize()
                }
        }

        fun clearCustomTrackCover(track: TrackItem) {
                viewModelScope.launch {
                        val fname = File(track.path).name
                        val ok = withContext(Dispatchers.IO) {
                                coverStore.clearCustomCover(fname)
                        }
                        if (!ok) {
                                setStatus("该曲目当前未使用自定义封面")
                                return@launch
                        }
                        val snap = coverStore.snapshotMap()
                        _uiState.update {
                                it.copy(
                                        trackCovers = snap,
                                        statusText = "已恢复默认封面",
                                )
                        }
                        if (_uiState.value.currentTrackPath == track.path) {
                                refreshCurrentTrackVisualsAndLyrics(track.path)
                        }
                        refreshTempCacheSize()
                }
        }

        fun importLrcForTrack(track: TrackItem, uri: Uri) {
                viewModelScope.launch {
                        val fname = File(track.path).name
                        val ok = withContext(Dispatchers.IO) {
                                lyricsManager.importLrcUri(fname, uri)
                        }
                        if (!ok) {
                                setStatus("导入歌词失败（未检测到有效 [mm:ss] 时间轴）")
                                return@launch
                        }
                        setStatus("已导入同步歌词")
                        if (_uiState.value.currentTrackPath == track.path) {
                                refreshCurrentTrackVisualsAndLyrics(track.path)
                        }
                }
        }

        fun fetchOnlineLyricsForTrack(track: TrackItem) {
                if (_uiState.value.fetchingLyrics) {
                        setStatus("正在查询在线歌词，请稍候…")
                        return
                }
                _uiState.update {
                        it.copy(
                                fetchingLyrics = true,
                                statusText = "正在尝试在线匹配同步歌词…",
                        )
                }
                viewModelScope.launch {
                        val fname = File(track.path).name
                        val (ok, msg) = withContext(Dispatchers.IO) {
                                lyricsManager.fetchOnlineLyrics(fname, track.title)
                        }
                        _uiState.update {
                                it.copy(fetchingLyrics = false, statusText = msg)
                        }
                        if (ok && _uiState.value.currentTrackPath == track.path) {
                                refreshCurrentTrackVisualsAndLyrics(track.path)
                        }
                }
        }

        fun clearLyricsForTrack(track: TrackItem) {
                viewModelScope.launch {
                        val fname = File(track.path).name
                        val ok = withContext(Dispatchers.IO) {
                                lyricsManager.clearLyrics(fname)
                        }
                        setStatus(if (ok) "已清除歌词" else "该曲目暂无托管歌词")
                        if (_uiState.value.currentTrackPath == track.path) {
                                refreshCurrentTrackVisualsAndLyrics(track.path)
                        }
                }
        }

        /* ---------- 设置项 ---------- */

        fun setPlayMode(mode: PlayMode) {
                nav.setPlayMode(mode)
                updateSettings { it.copy(playMode = mode) }
        }

        fun setDarkMode(dark: Boolean) {
                updateSettings { it.copy(darkMode = dark) }
        }

        fun setSeedColor(rgb: RgbColor) {
                updateSettings { it.copy(seedColor = rgb) }
        }

        fun setPanelAlpha(alpha: Float) {
                val clamped = alpha.coerceIn(0.3f, 1.0f)
                updateSettings { it.copy(panelAlpha = clamped) }
        }

        fun setAutoplayImport(enabled: Boolean) {
                updateSettings { it.copy(autoplayImport = enabled) }
        }

        fun setPlaybackSpeed(speed: Float) {
                val clamped = speed.coerceIn(0.5f, 2.0f)
                controller?.setPlaybackSpeed(clamped)
                updateSettings { it.copy(playbackSpeed = clamped) }
                setStatus("播放倍速已设为 ${clamped}x")
        }

        fun setKeepScreenOn(enabled: Boolean) {
                updateSettings { it.copy(keepScreenOn = enabled) }
        }

        fun setOptimizeAudio(enabled: Boolean) {
                updateSettings { it.copy(optimizeAudio = enabled) }
                if (enabled) {
                        scheduleLibraryOptimization()
                } else {
                        optRescanRequested = false
                        retryOptAfterPlay = false
                        optJob?.cancel()
                        optJob = null
                        _uiState.update { it.copy(optState = OptimizationUiState()) }
                }
        }

        fun setAudioBitrateKbps(kbps: Int) {
                val safe = when (kbps) {
                        192 -> 192
                        256 -> 256
                        else -> 128
                }
                optimizer.setTargetBitrateKbps(safe)
                updateSettings { it.copy(audioBitrateKbps = safe) }
        }

        fun setNowPlayingBlurBg(enabled: Boolean) {
                updateSettings { it.copy(nowPlayingBlurBg = enabled) }
        }

        fun setCoverDynamicColor(enabled: Boolean) {
                updateSettings { it.copy(coverDynamicColor = enabled) }
        }

        fun setCoverVinylSpin(enabled: Boolean) {
                updateSettings { it.copy(coverVinylSpin = enabled) }
        }

        fun setWavyRingEnabled(enabled: Boolean) {
                updateSettings { it.copy(wavyRingEnabled = enabled) }
        }

        fun setRememberPlayback(enabled: Boolean) {
                updateSettings { it.copy(rememberPlayback = enabled) }
        }

        fun setReplayGain(enabled: Boolean) {
                updateSettings { it.copy(replayGain = enabled) }
                val cur = _uiState.value.currentTrackPath
                if (enabled && cur.isNotEmpty()) {
                        prepareTrackAudioFx(cur)
                } else {
                        currentGainLinear = 1.0f
                        applyEffectiveVolume()
                }
        }

        fun setAudioReactive(enabled: Boolean) {
                updateSettings { it.copy(audioReactive = enabled) }
                if (enabled && _uiState.value.currentTrackPath.isNotEmpty()) {
                        prepareTrackAudioFx(_uiState.value.currentTrackPath)
                } else {
                        _uiState.update { it.copy(currentEnergy = 0f) }
                }
        }

        fun setCrossfadeMs(ms: Int) {
                val safe = when (ms) {
                        600, 1500, 3000 -> ms
                        else -> 0
                }
                updateSettings { it.copy(crossfadeMs = safe) }
        }

        fun setFloatingLyricBar(enabled: Boolean) {
                val ctx = getApplication<Application>()
                val effective = enabled &&
                        DesktopLyricsOverlay.hasOverlayPermission(ctx)
                updateSettings { it.copy(floatingLyricBar = effective) }
                setStatus(
                        if (effective) {
                                "已开启系统桌面悬浮歌词（可自由拖动）"
                        } else {
                                "已关闭桌面悬浮歌词"
                        },
                )
        }

        fun setFloatingLyricLocked(locked: Boolean) {
                updateSettings { it.copy(floatingLyricLocked = locked) }
                setStatus(
                        if (locked) {
                                "桌面歌词已锁定（触摸穿透）"
                        } else {
                                "桌面歌词已解锁拖动"
                        },
                )
        }

        private fun syncDesktopLyricsThemeAndConfig(
                cfg: LumiSettings,
                coverSeed: RgbColor?,
        ) {
                val ctx = getApplication<Application>()
                val effCfg = if (cfg.coverDynamicColor && coverSeed != null) {
                        cfg.copy(seedColor = coverSeed)
                } else {
                        cfg
                }
                val pal = MonetEngine.computePalette(effCfg)
                DesktopLyricsOverlay.updateColors(
                        ctx,
                        pal.primary.toArgb(),
                        pal.onSurface.toArgb(),
                )
                DesktopLyricsOverlay.configure(
                        ctx,
                        cfg.floatingLyricBar,
                        cfg.floatingLyricLocked,
                )
        }

        fun setSleepTimerMinutes(minutes: Int) {
                sleepJob?.cancel()
                sleepJob = null
                if (minutes == -1) {
                        PlaybackRuntime.requestSleepTimer(0, stopAfterCurrent = true)
                        _uiState.update {
                                it.copy(
                                        sleepRemainingSec = 0,
                                        sleepSelectedMinutes = -1,
                                        statusText = "已设置：播完当前曲目后自动停止",
                                )
                        }
                        return
                }
                if (minutes <= 0) {
                        PlaybackRuntime.requestSleepTimer(0, stopAfterCurrent = false)
                        clearSleepTimer("已关闭定时停止")
                        return
                }
                PlaybackRuntime.requestSleepTimer(minutes, stopAfterCurrent = false)
                _uiState.update {
                        it.copy(
                                sleepRemainingSec = minutes * 60,
                                sleepSelectedMinutes = minutes,
                                statusText = "已设置 ${minutes} 分钟后自动暂停（后台服务常驻）",
                        )
                }
        }

        private fun clearSleepTimer(status: String) {
                _uiState.update {
                        it.copy(
                                sleepRemainingSec = 0,
                                sleepSelectedMinutes = 0,
                                statusText = status,
                        )
                }
        }

        private fun scanAudioTmpBytes(deleteFiles: Boolean): Long {
                val files = library.audioDir().listFiles() ?: return 0L
                var total = 0L
                for (f in files) {
                        if (f.isFile && f.name.endsWith(".tmp")) {
                                val sz = f.length()
                                if (!deleteFiles || f.delete()) {
                                        total += sz
                                }
                        }
                }
                return total
        }

        /**
         * 异步刷新当前可清理临时缓存与残留孤立封面的真实总字节数。
         */
        fun refreshTempCacheSize() {
                viewModelScope.launch {
                        val busy = _uiState.value.importState.importing ||
                                _uiState.value.optState.running
                        val bytes = withContext(Dispatchers.IO) {
                                store.getTempCacheBytes() +
                                        coverStore.getOrphanBytes() +
                                        playlistStore.getOrphanBytes() +
                                        if (!busy) scanAudioTmpBytes(false) else 0L
                        }
                        _uiState.update { st ->
                                if (st.tempCacheBytes == bytes) {
                                        st
                                } else {
                                        st.copy(tempCacheBytes = bytes)
                                }
                        }
                }
        }

        /**
         * 清理临时缓存与孤立封面文件（绝不触碰曲库、壁纸与配置），并真实回读剩余大小。
         */
        fun clearTempCache() {
                val st = _uiState.value
                if (st.importState.importing || st.optState.running) {
                        setStatus("导入或音频优化进行中，请稍后再清理缓存")
                        return
                }
                viewModelScope.launch {
                        val (freed, remain) = withContext(Dispatchers.IO) {
                                val f = store.clearTempCache() +
                                        coverStore.gcOrphans() +
                                        playlistStore.gcOrphans() +
                                        scanAudioTmpBytes(true)
                                val rem = store.getTempCacheBytes() +
                                        coverStore.getOrphanBytes() +
                                        playlistStore.getOrphanBytes() +
                                        scanAudioTmpBytes(false)
                                f to rem
                        }
                        val msg = if (freed <= 0L) {
                                "当前无临时缓存可清理"
                        } else if (freed >= 1024L * 1024L) {
                                val mb = "%.1f".format(freed / (1024.0 * 1024.0))
                                "已清理临时缓存 $mb MB"
                        } else {
                                val kb = "%.1f".format(freed / 1024.0)
                                "已清理临时缓存 $kb KB"
                        }
                        _uiState.update {
                                it.copy(
                                        tempCacheBytes = remain,
                                        statusText = msg,
                                )
                        }
                }
        }

        fun setWallpaperFromUri(uri: Uri) {
                viewModelScope.launch {
                        val res = withContext(Dispatchers.IO) {
                                store.importWallpaper(uri)
                        }
                        if (res == null) {
                                setStatus("设置壁纸失败")
                                return@launch
                        }
                        val (path, seed) = res
                        updateSettings { cfg ->
                                cfg.copy(
                                        wallpaperPath = path,
                                        seedColor = seed ?: cfg.seedColor,
                                )
                        }
                        setStatus("已设置壁纸并提取 Monet 动态配色")
                }
        }

        fun clearWallpaper() {
                viewModelScope.launch(Dispatchers.IO) {
                        store.clearWallpaperFiles()
                }
                updateSettings { it.copy(wallpaperPath = "") }
                setStatus("已清除壁纸")
        }

        fun importCookies(uri: Uri) {
                viewModelScope.launch {
                        val ok = withContext(Dispatchers.IO) {
                                store.importCookies(uri)
                        }
                        val has = store.hasCookies()
                        _uiState.update { it.copy(hasCookies = has) }
                        setStatus(
                                if (ok) "已导入 cookies.txt"
                                else "导入 cookies.txt 失败",
                        )
                }
        }

        fun clearCookies() {
                store.clearCookies()
                _uiState.update { it.copy(hasCookies = false) }
                setStatus("已清除 cookies.txt")
        }

        fun updateYtdlEngine() {
                if (_uiState.value.updatingYtdl) {
                        return
                }
                _uiState.update {
                        it.copy(
                                updatingYtdl = true,
                                statusText = "正在更新 yt-dlp 组件…",
                        )
                }
                viewModelScope.launch {
                        val res = importer.updateEngine()
                        val msg = res.getOrElse { e ->
                                "更新失败: ${e.message.orEmpty()}"
                        }
                        _uiState.update {
                                it.copy(updatingYtdl = false, statusText = msg)
                        }
                }
        }

        /* ---------- 视频与本地音频导入 ---------- */

        fun startImportFromText(
                text: String?,
                startSec: Double = -1.0,
                endSec: Double = -1.0,
        ): Boolean {
                if (_uiState.value.importState.importing) {
                        setStatus("已有导入任务在进行中")
                        return true
                }
                if (startSec >= 0.0 && endSec >= 0.0 && endSec <= startSec) {
                        setStatus("裁剪结束时间必须大于开始时间")
                        return false
                }
                val urls = VideoImporter.extractAllSupportedUrls(text)
                if (urls.isEmpty()) {
                        setStatus("未找到受支持的链接（B 站 / 抖音 / 快手 / YouTube / TikTok）")
                        return false
                }
                launchBatchVideoImport(urls, startSec, endSec)
                return true
        }

        fun cancelImport() {
                if (!_uiState.value.importState.importing) {
                        return
                }
                setStatus("正在取消导入…")
                importer.cancelActive()
                importJob?.cancel()
        }

        private fun launchBatchVideoImport(
                rawUrls: List<String>,
                startSec: Double,
                endSec: Double,
        ) {
                updateImportProgress(0.02f, "准备解析链接", "开始导入")
                importJob?.cancel()
                importJob = viewModelScope.launch {
                        val cookies = if (store.hasCookies()) {
                                store.cookiesFile()
                        } else {
                                null
                        }
                        try {
                                val expanded = if (rawUrls.size == 1 &&
                                        startSec < 0.0 && endSec < 0.0
                                ) {
                                        val multi = withContext(Dispatchers.IO) {
                                                VideoImporter.expandBiliMultiPartUrls(rawUrls[0])
                                        }
                                        if (multi.size > 1) multi else rawUrls
                                } else {
                                        rawUrls
                                }
                                val total = expanded.size
                                var okCount = 0
                                var lastRes: VideoImporter.ImportResult? = null
                                var firstOkPath = ""
                                for ((idx, url) in expanded.withIndex()) {
                                        val prefix = if (total > 1) "[${idx + 1}/$total] " else ""
                                        val res = importer.importUrl(
                                                rawUrl = url,
                                                audioDir = library.audioDir(),
                                                cookiesFile = cookies,
                                                startSec = if (total == 1) startSec else -1.0,
                                                endSec = if (total == 1) endSec else -1.0,
                                                targetBitrateKbps = _uiState.value.settings
                                                        .audioBitrateKbps,
                                        ) { frac, label ->
                                                val overall = if (total > 1) {
                                                        (idx + frac) / total.toFloat()
                                                } else {
                                                        frac
                                                }
                                                updateImportProgress(overall, "$prefix$label", null)
                                        }
                                        lastRes = res
                                        if (res.ok) {
                                                okCount++
                                                if (firstOkPath.isEmpty()) firstOkPath = res.audioPath
                                        }
                                }
                                val finalRes = if (total > 1) {
                                        VideoImporter.ImportResult(
                                                ok = okCount > 0,
                                                audioPath = firstOkPath,
                                                message = "批量导入完成：成功 $okCount / $total 首",
                                        )
                                } else {
                                        lastRes ?: VideoImporter.ImportResult(
                                                ok = false,
                                                audioPath = "",
                                                message = "导入失败",
                                        )
                                }
                                finishVideoImport(finalRes)
                        } catch (_: kotlinx.coroutines.CancellationException) {
                                _uiState.update {
                                        it.copy(
                                                importState = ImportUiState(),
                                                statusText = "已取消导入",
                                        )
                                }
                                refreshTempCacheSize()
                        } finally {
                                importJob = null
                        }
                }
        }

        private fun updateImportProgress(
                frac: Float,
                label: String,
                statusOverride: String?,
        ) {
                val state = ImportUiState(
                        importing = true,
                        fraction = frac,
                        text = label,
                )
                _uiState.update {
                        it.copy(
                                importState = state,
                                statusText = statusOverride ?: it.statusText,
                        )
                }
        }

        private suspend fun finishVideoImport(
                res: VideoImporter.ImportResult,
        ) {
                val (refreshed, snap) = withContext(Dispatchers.IO) {
                        val list = library.scanTracks(store.loadTrackOrder())
                        list to coverStore.snapshotMap()
                }
                nav.updateTracks(refreshed)
                _uiState.update {
                        it.copy(
                                tracks = refreshed,
                                trackCovers = snap,
                                importState = ImportUiState(),
                                statusText = res.message,
                        )
                }
                if (res.ok && _uiState.value.settings.autoplayImport) {
                        playTrackByPath(refreshed, res.audioPath)
                }
                refreshTempCacheSize()
        }

        fun importLocalAudio(uri: Uri) {
                viewModelScope.launch {
                        val res = withContext(Dispatchers.IO) {
                                library.importLocalAudio(uri)
                        }
                        val item = res.getOrNull()
                        if (item == null) {
                                val err = res.exceptionOrNull()?.message
                                setStatus(err ?: "导入本地音频失败")
                                return@launch
                        }
                        val (refreshed, snap) = withContext(Dispatchers.IO) {
                                coverStore.extractEmbeddedCoverIfMissing(
                                        item.path,
                                        File(item.path).name,
                                )
                                val list = library.scanTracks(store.loadTrackOrder())
                                list to coverStore.snapshotMap()
                        }
                        nav.updateTracks(refreshed)
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        trackCovers = snap,
                                        statusText = "已导入: ${item.title}",
                                )
                        }
                        if (_uiState.value.settings.autoplayImport) {
                                playTrackByPath(refreshed, item.path)
                        }
                        if (_uiState.value.settings.optimizeAudio) {
                                scheduleLibraryOptimization()
                        }
                }
        }

        private fun playTrackByPath(tracks: List<TrackItem>, path: String) {
                val idx = tracks.indexOfFirst { it.path == path }
                if (idx >= 0) {
                        playTrackInScope(tracks, idx)
                }
        }

        /* ---------- 曲目重命名与删除 ---------- */

        fun renameTrack(track: TrackItem, newTitle: String) {
                if (_uiState.value.currentTrackPath == track.path) {
                        stopPlayback()
                }
                viewModelScope.launch {
                        val oldName = File(track.path).name
                        val res = withContext(Dispatchers.IO) {
                                library.renameTrack(track, newTitle)
                        }
                        val updated = res.getOrNull()
                        if (updated == null) {
                                val err = res.exceptionOrNull()?.message
                                setStatus(err ?: "重命名失败")
                                return@launch
                        }
                        val newName = File(updated.path).name
                        val curPl = _uiState.value.playlists
                        val curFav = _uiState.value.favorites
                        val (refreshed, snap, nextPl, nextFav) =
                                withContext(Dispatchers.IO) {
                                        optimizer.renameRecord(oldName, newName)
                                        coverStore.onTrackRename(oldName, newName)
                                        lyricsManager.onTrackRename(
                                                oldName,
                                                newName,
                                        )
                                        audioFx.onTrackRenamed(oldName, newName)
                                        metaStore.onTrackRenamed(oldName, newName)
                                        val saved = syncOrderAfterOptimize(
                                                oldName,
                                                newName,
                                        )
                                        val (pl, fav) = playlistStore
                                                .onTrackRename(
                                                        curPl,
                                                        curFav,
                                                        oldName,
                                                        newName,
                                                )
                                        Quad(
                                                library.scanTracks(saved),
                                                coverStore.snapshotMap(),
                                                pl,
                                                fav,
                                        )
                                }
                        val updatedTags = withContext(Dispatchers.IO) {
                                metaStore.loadAllTagsMap()
                        }
                        nav.updateTracks(refreshed)
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        playlists = nextPl,
                                        favorites = nextFav,
                                        trackCovers = snap,
                                        trackTags = updatedTags,
                                        statusText = "已重命名（封面、歌词、标签与歌单已同步）",
                                )
                        }
                }
        }

        fun deleteTrack(track: TrackItem) {
                if (_uiState.value.currentTrackPath == track.path) {
                        stopPlayback()
                }
                viewModelScope.launch {
                        val removedName = File(track.path).name
                        val curPl = _uiState.value.playlists
                        val curFav = _uiState.value.favorites
                        val (ok, refreshed, snap, refs) =
                                withContext(Dispatchers.IO) {
                                        val (del, list) = deleteTrackOnDisk(track)
                                        val nextRefs = if (del) {
                                                coverStore.onTrackDelete(
                                                        removedName,
                                                )
                                                lyricsManager.onTrackDelete(
                                                        removedName,
                                                )
                                                audioFx.onTrackDeleted(removedName)
                                                metaStore.onTrackDeleted(removedName)
                                                playlistStore.onTrackDelete(
                                                        curPl,
                                                        curFav,
                                                        removedName,
                                                )
                                        } else {
                                                curPl to curFav
                                        }
                                        Quad(
                                                del,
                                                list,
                                                coverStore.snapshotMap(),
                                                nextRefs,
                                        )
                                }
                        val (nextPl, nextFav) = refs
                        val updatedTags = withContext(Dispatchers.IO) {
                                metaStore.loadAllTagsMap()
                        }
                        nav.updateTracks(refreshed)
                        val msg = if (ok) "已删除: ${track.title}" else "删除失败"
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        playlists = nextPl,
                                        favorites = nextFav,
                                        trackCovers = snap,
                                        trackTags = updatedTags,
                                        upNextPaths = nav.upNextSnapshot(),
                                        statusText = msg,
                                )
                        }
                        refreshTempCacheSize()
                }
        }

        private fun deleteTrackOnDisk(
                track: TrackItem,
        ): Pair<Boolean, List<TrackItem>> {
                val removedName = File(track.path).name
                val deleted = library.deleteTrack(track)
                if (deleted) {
                        optimizer.removeRecord(removedName)
                }
                val oldSaved = store.loadTrackOrder()
                val saved = oldSaved.filterNot { it == removedName }
                if (oldSaved.isNotEmpty()) {
                        store.saveTrackOrder(saved)
                }
                return deleted to library.scanTracks(saved)
        }

        private fun stopPlayback() {
                flushListeningStats()
                syncProgressTicker(false)
                fadeJob?.cancel()
                fxJob?.cancel()
                audioFx.clearActiveEnvelope()
                controller?.stop()
                controller?.clearMediaItems()
                _uiState.update {
                        it.copy(
                                nowPlayingOpen = false,
                                currentTrackPath = "",
                                isPlaying = false,
                                positionMs = 0L,
                                durationMs = 0L,
                                currentEnergy = 0f,
                                nowPlayingBlurBitmap = null,
                                nowPlayingSeedColor = null,
                                currentLyrics = emptyList(),
                                currentLyricOffsetMs = 0,
                        )
                }
        }

        fun queueSharedImport(rawText: String) {
                val url = VideoImporter.extractSupportedUrl(rawText)
                if (url == null) {
                        setStatus("未在分享内容中检测到受支持的视频链接")
                        return
                }
                _uiState.update { it.copy(pendingShareText = url) }
        }

        fun clearPendingShareText() {
                _uiState.update { it.copy(pendingShareText = "") }
        }

        fun setStatus(msg: String) {
                _uiState.update { it.copy(statusText = msg) }
        }

        private fun updateSettings(transform: (LumiSettings) -> LumiSettings) {
                val next = transform(_uiState.value.settings)
                store.save(next)
                _uiState.update { it.copy(settings = next) }
                syncDesktopLyricsThemeAndConfig(
                        next,
                        _uiState.value.nowPlayingSeedColor,
                )
        }

        override fun onCleared() {
                flushListeningStats()
                persistPlaybackCheckpoint()
                PlaybackRuntime.onSleepTick = null
                backupManager.cancelActiveDownload()
                lanSync.stopServer()
                importer.cancelActive()
                importJob?.cancel()
                progressJob?.cancel()
                optJob?.cancel()
                sleepJob?.cancel()
                coverLoadJob?.cancel()
                fxJob?.cancel()
                fadeJob?.cancel()
                controller?.removeListener(playerListener)
                controllerFuture?.let { MediaController.releaseFuture(it) }
                super.onCleared()
        }
}
