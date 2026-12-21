/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.player

import android.app.Application
import android.content.ComponentName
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
import dev.lumigtk.app.data.SettingsStore
import dev.lumigtk.app.data.TrackLibrary
import dev.lumigtk.app.importer.VideoImporter
import dev.lumigtk.app.model.ImportUiState
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.OptimizationUiState
import dev.lumigtk.app.model.PlayMode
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
 * 主界面完整 UI 状态快照。
 */
data class LumiUiState(
        val settings: LumiSettings = LumiSettings(),
        val tracks: List<TrackItem> = emptyList(),
        val currentTrackPath: String = "",
        val isPlaying: Boolean = false,
        val positionMs: Long = 0L,
        val durationMs: Long = 0L,
        val statusText: String = "就绪",
        val importState: ImportUiState = ImportUiState(),
        val optState: OptimizationUiState = OptimizationUiState(),
        val audioDirPath: String = "",
        val tempCacheBytes: Long = 0L,
        val hasCookies: Boolean = false,
        val updatingYtdl: Boolean = false,
        val sleepRemainingSec: Int = 0,
        val sleepSelectedMinutes: Int = 0,
)

/**
 * LumiGTK 主视图模型：统一编排曲库、自定义排序、设置持久化、
 * 睡眠定时、倍速控制、视频导入、版本化音频优化与 Media3 后台播放控制。
 */
class LumiViewModel(app: Application) : AndroidViewModel(app) {
        private val store = SettingsStore(app)
        private val library = TrackLibrary(app)
        private val optimizer = AudioOptimizer(app)
        private val importer = VideoImporter(app, optimizer)
        private val nav = PlaybackRuntime.navigator

        private val _uiState = MutableStateFlow(LumiUiState())
        val uiState: StateFlow<LumiUiState> = _uiState.asStateFlow()

        private var controllerFuture: ListenableFuture<MediaController>? = null
        private var controller: MediaController? = null
        private var savedVolume = 1.0f
        private var sleepJob: Job? = null
        private var optJob: Job? = null
        private var retryOptAfterPlay = false
        @Volatile
        private var optRescanRequested = false

        private val playerListener = object : Player.Listener {
                override fun onIsPlayingChanged(isPlaying: Boolean) {
                        _uiState.update { it.copy(isPlaying = isPlaying) }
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
                val cfg = store.load()
                val tracks = library.scanTracks(store.loadTrackOrder())
                nav.updateTracks(tracks)
                nav.setPlayMode(cfg.playMode)
                val status = if (tracks.isEmpty()) {
                        "曲库为空，点击右上角“导入”添加音乐"
                } else {
                        "共 ${tracks.size} 首曲目"
                }
                _uiState.value = LumiUiState(
                        settings = cfg,
                        tracks = tracks,
                        audioDirPath = library.audioDir().absolutePath,
                        statusText = status,
                        hasCookies = store.hasCookies(),
                )
                connectMediaController()
                startProgressTicker()
                refreshTempCacheSize()
                scheduleLibraryOptimization()
        }

        private fun handleMediaTransition(path: String) {
                if (path.isNotEmpty()) {
                        nav.onTrackSelected(path)
                }
                val dur = controller?.duration?.coerceAtLeast(0L) ?: 0L
                _uiState.update {
                        it.copy(
                                currentTrackPath = path,
                                positionMs = 0L,
                                durationMs = dur,
                        )
                }
                if (retryOptAfterPlay && optJob?.isActive != true) {
                        retryOptAfterPlay = false
                        scheduleLibraryOptimization()
                }
        }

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
                val isSeqEnd = st.tracks.size > 1 &&
                        st.settings.playMode == PlayMode.SEQUENTIAL &&
                        st.tracks.lastOrNull()?.path == st.currentTrackPath
                if (!isSeqEnd) {
                        return
                }
                _uiState.update {
                        it.copy(isPlaying = false, statusText = "播放结束")
                }
        }

        private fun scheduleLibraryOptimization() {
                if (!_uiState.value.settings.autoOptimize) {
                        return
                }
                if (optJob?.isActive == true) {
                        // 优化进行中收到新导入曲目：登记重扫，确保完成后无缝接续处理
                        optRescanRequested = true
                        return
                }
                optRescanRequested = false
                optJob = viewModelScope.launch {
                        val self = coroutineContext[Job]
                        runOptimizationLoop { self?.isActive == true }
                }
        }

        private suspend fun runOptimizationLoop(shouldRun: () -> Boolean) {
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
                                                PlaybackRuntime.navigator
                                                        .getCurrentPath()
                                        },
                                        onProgress = ::handleOptProgress,
                                        isCancelled = {
                                                !shouldRun() ||
                                                        !_uiState.value.settings
                                                                .autoOptimize
                                        },
                                )
                        }
                        totalOpt += part.optimizedCount
                        totalSkipped += part.skippedBusyCount
                        totalFailed += part.failedCount
                        totalSaved += part.bytesSaved
                } while (optRescanRequested && shouldRun() &&
                        _uiState.value.settings.autoOptimize)

                val summary = AudioOptimizer.OptSummary(
                        optimizedCount = totalOpt,
                        skippedBusyCount = totalSkipped,
                        failedCount = totalFailed,
                        bytesSaved = totalSaved,
                )
                finishLibraryOptimization(summary)
                optJob = null
                if (optRescanRequested && shouldRun()) {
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
                        val order = syncOrderAfterOptimize(
                                prog.oldName,
                                prog.newName,
                        )
                        val refreshed = library.scanTracks(order)
                        nav.updateTracks(refreshed)
                        _uiState.update {
                                it.copy(tracks = refreshed, optState = nextOpt)
                        }
                        return
                }
                _uiState.update { st ->
                        val status = prog.statusText.ifEmpty { st.statusText }
                        st.copy(optState = nextOpt, statusText = status)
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
                syncFromActivePlayer(mc)
        }

        private fun syncFromActivePlayer(mc: MediaController) {
                val curPath = mc.currentMediaItem?.mediaId.orEmpty()
                if (curPath.isEmpty()) {
                        return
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
        }

        private fun startProgressTicker() {
                viewModelScope.launch {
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

        private fun startPlayingTrack(track: TrackItem) {
                val mc = controller
                if (mc == null) {
                        setStatus("播放引擎正在启动，请稍候")
                        return
                }
                nav.onTrackSelected(track.path)
                mc.setMediaItem(PlaybackRuntime.buildMediaItem(track))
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
                if (retryOptAfterPlay) {
                        retryOptAfterPlay = false
                        scheduleLibraryOptimization()
                }
        }

        /**
         * 播放指定索引的曲目。
         */
        fun playTrackAt(index: Int) {
                val tracks = _uiState.value.tracks
                if (index !in tracks.indices) {
                        return
                }
                startPlayingTrack(tracks[index])
        }

        /**
         * 播放/暂停切换（若尚未选歌则自动从第一首开始）。
         */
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
                        setStatus("已暂停")
                        return
                }
                if (mc.playbackState == Player.STATE_ENDED) {
                        mc.seekTo(0L)
                }
                mc.play()
                setStatus("正在播放")
        }

        /**
         * 切换至上一首（随机模式回溯历史，单曲模式从头重播）。
         */
        fun playPrev() {
                if (_uiState.value.tracks.isEmpty()) {
                        return
                }
                val prev = nav.prevTrack() ?: return
                startPlayingTrack(prev)
        }

        /**
         * 切换至下一首（随机模式执行无放回纯随机遍历，单曲曲库自动重播）。
         */
        fun playNext() {
                if (_uiState.value.tracks.isEmpty()) {
                        return
                }
                val next = nav.nextTrack(naturalEnd = false)
                if (next == null) {
                        setStatus("已经是最后一首")
                        return
                }
                startPlayingTrack(next)
        }

        /**
         * 拖动曲目顺序并持久化保存，不影响当前正在播放的曲目。
         */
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

        /**
         * 拖动进度条时临时静音，防止松手前出现断续杂音。
         */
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

        /**
         * 跳转至指定毫秒位置。
         */
        fun seekTo(ms: Long) {
                val mc = controller ?: return
                val dur = _uiState.value.durationMs
                val clamped = if (dur > 0L) ms.coerceIn(0L, dur) else 0L
                mc.seekTo(clamped)
                _uiState.update { it.copy(positionMs = clamped) }
        }

        /**
         * 切换并持久化播放模式。
         */
        fun setPlayMode(mode: PlayMode) {
                nav.setPlayMode(mode)
                updateSettings { it.copy(playMode = mode) }
        }

        /**
         * 切换深浅色主题。
         */
        fun setDarkMode(dark: Boolean) {
                updateSettings { it.copy(darkMode = dark) }
        }

        /**
         * 选择预设或自定义 Monet 种子色（安静切换，不弹多余提示）。
         */
        fun setSeedColor(rgb: RgbColor) {
                updateSettings { it.copy(seedColor = rgb) }
        }

        /**
         * 调整面板与顶栏不透明度 [0.3, 1.0]。
         */
        fun setPanelAlpha(alpha: Float) {
                val clamped = alpha.coerceIn(0.3f, 1.0f)
                updateSettings { it.copy(panelAlpha = clamped) }
        }

        /**
         * 设置导入完成后是否自动播放。
         */
        fun setAutoplayImport(enabled: Boolean) {
                updateSettings { it.copy(autoplayImport = enabled) }
        }

        /**
         * 设置播放倍速并立即生效（保持音高不变）。
         */
        fun setPlaybackSpeed(speed: Float) {
                val clamped = speed.coerceIn(0.5f, 2.0f)
                controller?.setPlaybackSpeed(clamped)
                updateSettings { it.copy(playbackSpeed = clamped) }
        }

        /**
         * 设置播放界面是否保持屏幕常亮。
         */
        fun setKeepScreenOn(enabled: Boolean) {
                updateSettings { it.copy(keepScreenOn = enabled) }
        }

        /**
         * 设置是否自动压缩曲库音频（默认关闭；关闭后当前任务会在完成当前曲目后停止）。
         */
        fun setAutoOptimize(enabled: Boolean) {
                updateSettings { it.copy(autoOptimize = enabled) }
                if (enabled) {
                        if (optJob?.isActive != true) {
                                scheduleLibraryOptimization()
                        }
                } else {
                        optRescanRequested = false
                        setStatus("已关闭自动压缩，当前优化会在完成当前曲目后停止")
                }
        }

        /**
         * 设置睡眠定时关闭（minutes <= 0 表示取消定时）。
         */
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

        /**
         * 异步刷新当前可清理临时缓存的真实大小。
         */
        fun refreshTempCacheSize() {
                viewModelScope.launch {
                        val bytes = withContext(Dispatchers.IO) {
                                store.getTempCacheBytes()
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
         * 清理临时下载与解码缓存（绝不删除曲库、壁纸与配置），并真实回读剩余大小。
         */
        fun clearTempCache() {
                if (_uiState.value.importState.importing ||
                        optJob?.isActive == true
                ) {
                        setStatus("导入或优化进行中，请稍后再清理缓存")
                        return
                }
                viewModelScope.launch {
                        val (freed, remain) = withContext(Dispatchers.IO) {
                                val f = store.clearTempCache()
                                f to store.getTempCacheBytes()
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

        /**
         * 设置壁纸并异步提取 Monet 动态配色。
         */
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

        /**
         * 清除壁纸（保留当前配色）。
         */
        fun clearWallpaper() {
                viewModelScope.launch(Dispatchers.IO) {
                        store.clearWallpaperFiles()
                }
                updateSettings { it.copy(wallpaperPath = "") }
                setStatus("已清除壁纸")
        }

        /**
         * 导入 cookies.txt（用于 B 站/抖音会员或风控视频）。
         */
        fun importCookies(uri: Uri) {
                viewModelScope.launch {
                        val ok = withContext(Dispatchers.IO) {
                                store.importCookies(uri)
                        }
                        val has = store.hasCookies()
                        _uiState.update { it.copy(hasCookies = has) }
                        val msg = if (ok) {
                                "已导入 cookies.txt"
                        } else {
                                "导入 cookies.txt 失败"
                        }
                        setStatus(msg)
                }
        }

        /**
         * 清除已导入的 cookies.txt。
         */
        fun clearCookies() {
                store.clearCookies()
                _uiState.update { it.copy(hasCookies = false) }
                setStatus("已清除 cookies.txt")
        }

        /**
         * 更新内置 yt-dlp 提取器组件。
         */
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

        /**
         * 从文本（剪贴板、手动输入或系统分享）提取受支持链接并启动后台导入。
         */
        fun startImportFromText(text: String?): Boolean {
                if (_uiState.value.importState.importing) {
                        setStatus("已有导入任务在进行中")
                        return true
                }
                val url = VideoImporter.extractSupportedUrl(text)
                if (url == null) {
                        setStatus("未找到受支持的链接（B 站 / 抖音 / 快手）")
                        return false
                }
                launchVideoImport(url)
                return true
        }

        private fun launchVideoImport(url: String) {
                updateImportProgress(0.02f, "准备解析链接", "开始导入")
                viewModelScope.launch {
                        val cookies = if (store.hasCookies()) {
                                store.cookiesFile()
                        } else {
                                null
                        }
                        val res = importer.importUrl(
                                rawUrl = url,
                                audioDir = library.audioDir(),
                                cookiesFile = cookies,
                        ) { frac, label ->
                                updateImportProgress(frac, label, null)
                        }
                        finishVideoImport(res)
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
                val refreshed = withContext(Dispatchers.IO) {
                        library.scanTracks(store.loadTrackOrder())
                }
                nav.updateTracks(refreshed)
                _uiState.update {
                        it.copy(
                                tracks = refreshed,
                                importState = ImportUiState(),
                                statusText = res.message,
                        )
                }
                if (res.ok && _uiState.value.settings.autoplayImport) {
                        playTrackByPath(refreshed, res.audioPath)
                }
                refreshTempCacheSize()
        }

        /**
         * 导入本地音频文件到曲库。
         */
        fun importLocalAudio(uri: Uri) {
                viewModelScope.launch {
                        val res = withContext(Dispatchers.IO) {
                                library.importLocalAudio(uri)
                        }
                        val refreshed = withContext(Dispatchers.IO) {
                                library.scanTracks(store.loadTrackOrder())
                        }
                        nav.updateTracks(refreshed)
                        val item = res.getOrNull()
                        if (item == null) {
                                val err = res.exceptionOrNull()?.message
                                setStatus(err ?: "导入本地音频失败")
                                return@launch
                        }
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        statusText = "已导入: ${item.title}",
                                )
                        }
                        if (_uiState.value.settings.autoplayImport) {
                                playTrackByPath(refreshed, item.path)
                        }
                        scheduleLibraryOptimization()
                }
        }

        private fun playTrackByPath(tracks: List<TrackItem>, path: String) {
                val idx = tracks.indexOfFirst { it.path == path }
                if (idx >= 0) {
                        playTrackAt(idx)
                }
        }

        /**
         * 重命名曲库中的曲目，并原地保持其在用户自定义顺序中的位置。
         */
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
                        val refreshed = withContext(Dispatchers.IO) {
                                val newName = File(updated.path).name
                                optimizer.renameRecord(oldName, newName)
                                val saved = syncOrderAfterOptimize(
                                        oldName,
                                        newName,
                                )
                                library.scanTracks(saved)
                        }
                        nav.updateTracks(refreshed)
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        statusText = "已重命名",
                                )
                        }
                }
        }

        /**
         * 删除曲库中的曲目并同步清理排序记录与音频优化记录。
         */
        fun deleteTrack(track: TrackItem) {
                if (_uiState.value.currentTrackPath == track.path) {
                        stopPlayback()
                }
                viewModelScope.launch {
                        val (ok, refreshed) = withContext(Dispatchers.IO) {
                                deleteTrackOnDisk(track)
                        }
                        nav.updateTracks(refreshed)
                        val msg = if (ok) "已删除: ${track.title}" else "删除失败"
                        _uiState.update {
                                it.copy(tracks = refreshed, statusText = msg)
                        }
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
                controller?.stop()
                controller?.clearMediaItems()
                _uiState.update {
                        it.copy(
                                currentTrackPath = "",
                                isPlaying = false,
                                positionMs = 0L,
                                durationMs = 0L,
                        )
                }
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
                optJob?.cancel()
                sleepJob?.cancel()
                controller?.removeListener(playerListener)
                controllerFuture?.let { MediaController.releaseFuture(it) }
                super.onCleared()
        }
}
