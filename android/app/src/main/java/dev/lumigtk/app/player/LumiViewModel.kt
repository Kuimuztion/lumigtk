/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.player

import android.app.Application
import android.content.ComponentName
import android.graphics.Bitmap
import android.net.Uri
import androidx.core.content.ContextCompat
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import androidx.media3.common.MediaItem
import androidx.media3.common.Player
import androidx.media3.session.MediaController
import androidx.media3.session.SessionToken
import com.google.common.util.concurrent.ListenableFuture
import dev.lumigtk.app.data.AudioOptimizer
import dev.lumigtk.app.data.CoverStore
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.data.PlaylistStore
import dev.lumigtk.app.data.SettingsStore
import dev.lumigtk.app.data.TrackLibrary
import dev.lumigtk.app.importer.VideoImporter
import dev.lumigtk.app.model.AppPage
import dev.lumigtk.app.model.HomeCardKind
import dev.lumigtk.app.model.ImportUiState
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.LyricLine
import dev.lumigtk.app.model.OptimizationUiState
import dev.lumigtk.app.model.PlayMode
import dev.lumigtk.app.model.PlaylistItem
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.model.TrackItem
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
        val showLyricsInNowPlaying: Boolean = true,
        val fetchingLyrics: Boolean = false,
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
        private val importer = VideoImporter(
                context = app,
                optimizer = optimizer,
                coverStore = coverStore,
                lyricsManager = lyricsManager,
        )
        private val nav = PlaybackRuntime.navigator

        private val _uiState = MutableStateFlow(LumiUiState())
        val uiState: StateFlow<LumiUiState> = _uiState.asStateFlow()

        private var controllerFuture: ListenableFuture<MediaController>? = null
        private var controller: MediaController? = null
        private var savedVolume = 1.0f
        private var sleepJob: Job? = null
        private var optJob: Job? = null
        private var importJob: Job? = null
        private var coverLoadJob: Job? = null
        private var progressJob: Job? = null
        private var lastSavedPosMs = 0L
        private var restoredLastPlayback = false
        private var suppressingTransitionPersist = false
        private var retryOptAfterPlay = false
        @Volatile
        private var optRescanRequested = false

        private val playerListener = object : Player.Listener {
                override fun onIsPlayingChanged(isPlaying: Boolean) {
                        _uiState.update { it.copy(isPlaying = isPlaying) }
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
                val cfg = store.load()
                optimizer.setTargetBitrateKbps(cfg.audioBitrateKbps)
                nav.setPlayMode(cfg.playMode)
                _uiState.value = LumiUiState(
                        settings = cfg,
                        audioDirPath = library.audioDir().absolutePath,
                        statusText = "正在加载曲库…",
                        hasCookies = store.hasCookies(),
                )
                viewModelScope.launch {
                        val (tracks, playlists, favorites, homeCovers, trackCovers) =
                                withContext(Dispatchers.IO) {
                                        val tr = library.scanTracks(store.loadTrackOrder())
                                        val pl = playlistStore.loadPlaylists()
                                        val fv = playlistStore.loadFavorites()
                                        val hc = playlistStore.loadHomeCovers()
                                        val tc = coverStore.snapshotMap()
                                        BootstrapData(tr, pl, fv, hc, tc)
                                }
                        nav.updateTracks(tracks)
                        val status = if (tracks.isEmpty()) {
                                "曲库为空，点击右上角“导入”添加音乐"
                        } else {
                                "共 ${tracks.size} 首曲目"
                        }
                        _uiState.update {
                                it.copy(
                                        tracks = tracks,
                                        playlists = playlists,
                                        favorites = favorites,
                                        homeCovers = homeCovers,
                                        trackCovers = trackCovers,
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
                if (path.isNotEmpty()) {
                        nav.onTrackSelected(path)
                }
                val mc = controller
                val dur = mc?.duration?.coerceAtLeast(0L) ?: 0L
                val curPos = mc?.currentPosition?.coerceAtLeast(0L) ?: 0L
                if (suppressingTransitionPersist) {
                        _uiState.update {
                                it.copy(
                                        currentTrackPath = path,
                                        durationMs = dur,
                                )
                        }
                        refreshCurrentTrackVisualsAndLyrics(path)
                        return
                }
                _uiState.update {
                        it.copy(
                                currentTrackPath = path,
                                positionMs = curPos,
                                durationMs = dur,
                        )
                }
                refreshCurrentTrackVisualsAndLyrics(path)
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
                                )
                        }
                        return
                }
                coverLoadJob = viewModelScope.launch {
                        val fname = File(trackPath).name
                        val (coverPath, backdrop, seed, lyrics) =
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
                                        Quad(cp, bmp, sd, lrc)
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
                                )
                        }
                }
        }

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
                        nav.updateTracks(refreshed)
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
                val (nextPl, nextFav) = playlistStore.onTrackRename(
                        _uiState.value.playlists,
                        _uiState.value.favorites,
                        oldName,
                        newName,
                )
                _uiState.update {
                        it.copy(playlists = nextPl, favorites = nextFav)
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
                nav.updateTracks(refreshed)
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
                        while (isActive) {
                                pollPlayerProgress()
                                delay(200L)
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
                if (playing && kotlin.math.abs(pos - lastSavedPosMs) >= 5000L) {
                        persistPlaybackCheckpoint(pos)
                }
                _uiState.update { st ->
                        if (st.positionMs == pos && st.durationMs == dur &&
                                st.isPlaying == playing
                        ) {
                                return@update st
                        }
                        st.copy(
                                positionMs = pos,
                                durationMs = dur,
                                isPlaying = playing,
                        )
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
                nav.onTrackSelected(track.path)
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
                                statusText = "正在播放",
                        )
                }
                syncProgressTicker(true)
                refreshCurrentTrackVisualsAndLyrics(track.path)
                persistPlaybackCheckpoint(0L)
                if (retryOptAfterPlay) {
                        retryOptAfterPlay = false
                        scheduleLibraryOptimization()
                }
        }

        /**
         * 在指定列表作用域（曲库 / 收藏 / 具体歌单）中播放指定下标曲目。
         */
        fun playTrackInScope(scopeTracks: List<TrackItem>, index: Int) {
                if (index !in scopeTracks.indices) {
                        return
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
                val mc = controller ?: return
                if (muted) {
                        if (mc.volume > 0f) {
                                savedVolume = mc.volume
                        }
                        mc.volume = 0f
                } else {
                        mc.volume = savedVolume.coerceIn(0.1f, 1.0f)
                }
        }

        fun seekTo(ms: Long) {
                val mc = controller ?: return
                val dur = _uiState.value.durationMs
                val clamped = if (dur > 0L) ms.coerceIn(0L, dur) else 0L
                mc.seekTo(clamped)
                _uiState.update { it.copy(positionMs = clamped) }
        }

        /* ---------- 歌单 / 收藏 / 首页三大封面 ---------- */

        fun createPlaylist(name: String) {
                val (updated, created) = playlistStore.createPlaylist(
                        _uiState.value.playlists,
                        name,
                )
                if (created == null) {
                        setStatus("歌单名称不能为空")
                        return
                }
                _uiState.update {
                        it.copy(
                                playlists = updated,
                                statusText = "已创建歌单“${created.name}”",
                        )
                }
        }

        fun renamePlaylist(playlistId: String, newName: String) {
                val updated = playlistStore.renamePlaylist(
                        _uiState.value.playlists,
                        playlistId,
                        newName,
                )
                if (updated == null) {
                        setStatus("歌单名称不能为空")
                        return
                }
                _uiState.update {
                        it.copy(playlists = updated, statusText = "已更新歌单名称")
                }
        }

        fun deletePlaylist(playlistId: String) {
                val updated = playlistStore.deletePlaylist(
                        _uiState.value.playlists,
                        playlistId,
                )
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
                val (updated, added) = playlistStore.addTracksToPlaylist(
                        _uiState.value.playlists,
                        playlistId,
                        trackFileNames,
                )
                val plName = updated.firstOrNull { it.id == playlistId }?.name.orEmpty()
                val msg = if (added > 0) {
                        "已添加 $added 首曲目到“$plName”"
                } else {
                        "所选曲目已在歌单中"
                }
                _uiState.update { it.copy(playlists = updated, statusText = msg) }
        }

        fun removeTrackFromPlaylist(playlistId: String, trackFileName: String) {
                val updated = playlistStore.removeTrackFromPlaylist(
                        _uiState.value.playlists,
                        playlistId,
                        trackFileName,
                )
                _uiState.update {
                        it.copy(playlists = updated, statusText = "已从歌单移除曲目")
                }
        }

        fun moveTrackInPlaylist(
                playlistId: String,
                fromIndex: Int,
                toIndex: Int,
        ) {
                val updated = playlistStore.moveTrackInPlaylist(
                        _uiState.value.playlists,
                        playlistId,
                        fromIndex,
                        toIndex,
                )
                _uiState.update { it.copy(playlists = updated) }
        }

        fun toggleFavorite(track: TrackItem) {
                val fname = File(track.path).name
                val (next, added) = playlistStore.toggleFavorite(
                        _uiState.value.favorites,
                        fname,
                )
                val msg = if (added) "已收藏“${track.title}”" else "已取消收藏“${track.title}”"
                _uiState.update { it.copy(favorites = next, statusText = msg) }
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

        fun clearHomeCardCover(kind: HomeCardKind) {
                val (updated, changed) = playlistStore.clearHomeCover(
                        _uiState.value.homeCovers,
                        kind,
                )
                val msg = if (changed) {
                        "已恢复“${kind.label}”默认封面"
                } else {
                        "当前未使用自定义入口封面"
                }
                _uiState.update { it.copy(homeCovers = updated, statusText = msg) }
                refreshTempCacheSize()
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

        fun setSleepTimerMinutes(minutes: Int) {
                sleepJob?.cancel()
                sleepJob = null
                if (minutes <= 0) {
                        clearSleepTimer("已关闭定时停止")
                        return
                }
                val totalSec = minutes * 60
                _uiState.update {
                        it.copy(
                                sleepRemainingSec = totalSec,
                                sleepSelectedMinutes = minutes,
                                statusText = "已设置 ${minutes} 分钟后自动暂停",
                        )
                }
                sleepJob = viewModelScope.launch { runSleepCountdown(totalSec) }
        }

        private suspend fun runSleepCountdown(totalSec: Int) {
                var left = totalSec
                while (left > 0 && sleepJob?.isActive == true) {
                        delay(1000L)
                        left--
                        _uiState.update { it.copy(sleepRemainingSec = left) }
                }
                if (sleepJob?.isActive != true) {
                        return
                }
                controller?.pause()
                clearSleepTimer("定时停止已触发，已暂停播放")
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
                val url = VideoImporter.extractSupportedUrl(text)
                if (url == null) {
                        setStatus("未找到受支持的链接（B 站 / 抖音 / 快手）")
                        return false
                }
                launchVideoImport(url, startSec, endSec)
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

        private fun launchVideoImport(
                url: String,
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
                                val res = importer.importUrl(
                                        rawUrl = url,
                                        audioDir = library.audioDir(),
                                        cookiesFile = cookies,
                                        startSec = startSec,
                                        endSec = endSec,
                                        targetBitrateKbps = _uiState.value.settings
                                                .audioBitrateKbps,
                                ) { frac, label ->
                                        updateImportProgress(frac, label, null)
                                }
                                finishVideoImport(res)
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
                        nav.updateTracks(refreshed)
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        playlists = nextPl,
                                        favorites = nextFav,
                                        trackCovers = snap,
                                        statusText = "已重命名（封面、歌词与歌单已同步）",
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
                        nav.updateTracks(refreshed)
                        val msg = if (ok) "已删除: ${track.title}" else "删除失败"
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        playlists = nextPl,
                                        favorites = nextFav,
                                        trackCovers = snap,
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
                syncProgressTicker(false)
                controller?.stop()
                controller?.clearMediaItems()
                _uiState.update {
                        it.copy(
                                nowPlayingOpen = false,
                                currentTrackPath = "",
                                isPlaying = false,
                                positionMs = 0L,
                                durationMs = 0L,
                                nowPlayingBlurBitmap = null,
                                nowPlayingSeedColor = null,
                                currentLyrics = emptyList(),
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
        }

        override fun onCleared() {
                persistPlaybackCheckpoint()
                importer.cancelActive()
                importJob?.cancel()
                progressJob?.cancel()
                optJob?.cancel()
                sleepJob?.cancel()
                coverLoadJob?.cancel()
                controller?.removeListener(playerListener)
                controllerFuture?.let { MediaController.releaseFuture(it) }
                super.onCleared()
        }
}
