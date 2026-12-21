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

        private val playerListener = object : Player.Listener {
                override fun onIsPlayingChanged(isPlaying: Boolean) {
                        _uiState.update { it.copy(isPlaying = isPlaying) }
                }

                override fun onMediaItemTransition(
                        mediaItem: MediaItem?,
                        reason: Int,
                ) {
                        val path = mediaItem?.mediaId.orEmpty()
                        if (path.isNotEmpty()) {
                                nav.onTrackSelected(path)
                        }
                        _uiState.update { st ->
                                st.copy(
                                        currentTrackPath = path,
                                        positionMs = 0L,
                                        durationMs = controller?.duration
                                                ?.coerceAtLeast(0L) ?: 0L,
                                )
                        }
                }

                override fun onPlaybackStateChanged(playbackState: Int) {
                        val c = controller ?: return
                        if (playbackState == Player.STATE_ENDED) {
                                // 若队列返回 null（多曲目顺序播放到结尾），更新停止提示
                                val tracks = _uiState.value.tracks
                                val mode = _uiState.value.settings.playMode
                                val isSeqEnd = tracks.size > 1 &&
                                        mode == PlayMode.SEQUENTIAL &&
                                        tracks.lastOrNull()?.path ==
                                        _uiState.value.currentTrackPath
                                if (isSeqEnd) {
                                        _uiState.update {
                                                it.copy(
                                                        isPlaying = false,
                                                        statusText = "播放结束",
                                                )
                                        }
                                }
                        } else if (playbackState == Player.STATE_READY) {
                                _uiState.update {
                                        it.copy(
                                                durationMs = c.duration
                                                        .coerceAtLeast(0L),
                                        )
                                }
                        }
                }
        }

        init {
                val cfg = store.load()
                val tracks = library.scanTracks(store.loadTrackOrder())
                nav.updateTracks(tracks)
                nav.setPlayMode(cfg.playMode)
                _uiState.value = LumiUiState(
                        settings = cfg,
                        tracks = tracks,
                        statusText = if (tracks.isEmpty()) {
                                "曲库为空，点击右上角“导入”添加音乐"
                        } else {
                                "共 ${tracks.size} 首曲目"
                        },
                        hasCookies = store.hasCookies(),
                )
                connectMediaController()
                startProgressTicker()
                scheduleLibraryOptimization()
        }

        private fun scheduleLibraryOptimization() {
                if (optJob?.isActive == true) {
                        return
                }
                optJob = viewModelScope.launch {
                        val summary = withContext(Dispatchers.IO) {
                                optimizer.optimizeLibrary(
                                        audioDir = library.audioDir(),
                                        currentPlayingPath = {
                                                _uiState.value.currentTrackPath
                                        },
                                ) { oldName, newName, _, _, status ->
                                        if (oldName.isNotEmpty() &&
                                                newName.isNotEmpty() &&
                                                oldName != newName
                                        ) {
                                                val saved = store
                                                        .loadTrackOrder()
                                                        .map { n ->
                                                                if (n == oldName) {
                                                                        newName
                                                                } else {
                                                                        n
                                                                }
                                                        }
                                                if (saved.isNotEmpty()) {
                                                        store.saveTrackOrder(
                                                                saved,
                                                        )
                                                }
                                                val refreshed = library
                                                        .scanTracks(saved)
                                                nav.updateTracks(refreshed)
                                                _uiState.update {
                                                        it.copy(
                                                                tracks = refreshed,
                                                        )
                                                }
                                        }
                                        if (status.isNotEmpty()) {
                                                setStatus(status)
                                        }
                                }
                        }
                        if (summary.skippedBusyCount > 0) {
                                retryOptAfterPlay = true
                        }
                        if (summary.optimizedCount > 0) {
                                val refreshed = withContext(Dispatchers.IO) {
                                        library.scanTracks(
                                                store.loadTrackOrder(),
                                        )
                                }
                                nav.updateTracks(refreshed)
                                val mb = "%.1f".format(
                                        summary.bytesSaved / (1024.0 * 1024.0),
                                )
                                _uiState.update {
                                        it.copy(
                                                tracks = refreshed,
                                                statusText = "曲库体积优化完成：优化 ${summary.optimizedCount} 首，释放 $mb MB",
                                        )
                                }
                        }
                }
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
                        {
                                val mc = runCatching { future.get() }
                                        .getOrNull() ?: return@addListener
                                controller = mc
                                mc.addListener(playerListener)
                                mc.setPlaybackSpeed(
                                        _uiState.value.settings.playbackSpeed,
                                )
                                syncFromActivePlayer(mc)
                        },
                        ContextCompat.getMainExecutor(ctx),
                )
        }

        private fun syncFromActivePlayer(mc: MediaController) {
                val curPath = mc.currentMediaItem?.mediaId.orEmpty()
                if (curPath.isNotEmpty()) {
                        nav.onTrackSelected(curPath)
                        _uiState.update {
                                it.copy(
                                        currentTrackPath = curPath,
                                        isPlaying = mc.isPlaying,
                                        positionMs = mc.currentPosition
                                                .coerceAtLeast(0L),
                                        durationMs = mc.duration
                                                .coerceAtLeast(0L),
                                )
                        }
                }
        }

        private fun startProgressTicker() {
                viewModelScope.launch {
                        while (isActive) {
                                val mc = controller
                                if (mc != null && mc.mediaItemCount > 0) {
                                        val pos = mc.currentPosition
                                                .coerceAtLeast(0L)
                                        val dur = mc.duration
                                                .coerceAtLeast(0L)
                                        val playing = mc.isPlaying
                                        _uiState.update { st ->
                                                if (st.positionMs == pos &&
                                                        st.durationMs == dur &&
                                                        st.isPlaying == playing
                                                ) {
                                                        st
                                                } else {
                                                        st.copy(
                                                                positionMs = pos,
                                                                durationMs = dur,
                                                                isPlaying = playing,
                                                        )
                                                }
                                        }
                                }
                                delay(200L)
                        }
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
                } else {
                        if (mc.playbackState == Player.STATE_ENDED) {
                                mc.seekTo(0L)
                        }
                        mc.play()
                        setStatus("正在播放")
                }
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
                val moved = mutable.removeAt(fromIndex)
                mutable.add(toIndex, moved)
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
         * 设置睡眠定时关闭（minutes <= 0 表示取消定时）。
         */
        fun setSleepTimerMinutes(minutes: Int) {
                sleepJob?.cancel()
                sleepJob = null
                if (minutes <= 0) {
                        _uiState.update {
                                it.copy(
                                        sleepRemainingSec = 0,
                                        sleepSelectedMinutes = 0,
                                        statusText = "已关闭定时停止",
                                )
                        }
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
                sleepJob = viewModelScope.launch {
                        var left = totalSec
                        while (left > 0 && isActive) {
                                delay(1000L)
                                left--
                                _uiState.update {
                                        it.copy(sleepRemainingSec = left)
                                }
                        }
                        if (isActive) {
                                controller?.pause()
                                _uiState.update {
                                        it.copy(
                                                sleepRemainingSec = 0,
                                                sleepSelectedMinutes = 0,
                                                statusText = "定时停止已触发，已暂停播放",
                                        )
                                }
                        }
                }
        }

        /**
         * 清理临时下载与解码缓存（绝不删除曲库、壁纸与配置）。
         */
        fun clearTempCache() {
                viewModelScope.launch {
                        val freed = withContext(Dispatchers.IO) {
                                store.clearTempCache()
                        }
                        val mb = "%.2f".format(freed / (1024.0 * 1024.0))
                        setStatus("已清理临时缓存 $mb MB")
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
                        _uiState.update {
                                val err = res.getOrElse { e ->
                                        val m = e.message.orEmpty()
                                        "更新失败: $m"
                                }
                                it.copy(
                                        updatingYtdl = false,
                                        statusText = err,
                                )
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
                _uiState.update {
                        it.copy(
                                importState = ImportUiState(
                                        importing = true,
                                        fraction = 0.02f,
                                        text = "准备解析链接",
                                ),
                                statusText = "开始导入",
                        )
                }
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
                                _uiState.update { st ->
                                        st.copy(
                                                importState = ImportUiState(
                                                        importing = true,
                                                        fraction = frac,
                                                        text = label,
                                                ),
                                        )
                                }
                        }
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
                                val idx = refreshed.indexOfFirst {
                                        it.path == res.audioPath
                                }
                                if (idx >= 0) {
                                        playTrackAt(idx)
                                }
                        }
                }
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
                        res.onSuccess { item ->
                                val msg = "已导入: ${item.title}"
                                _uiState.update {
                                        it.copy(
                                                tracks = refreshed,
                                                statusText = msg,
                                        )
                                }
                                if (_uiState.value.settings.autoplayImport) {
                                        val idx = refreshed.indexOfFirst {
                                                it.path == item.path
                                        }
                                        if (idx >= 0) {
                                                playTrackAt(idx)
                                        }
                                }
                                scheduleLibraryOptimization()
                        }.onFailure { err ->
                                setStatus(err.message ?: "导入本地音频失败")
                        }
                }
        }

        /**
         * 重命名曲库中的曲目，并原地保持其在用户自定义顺序中的位置。
         */
        fun renameTrack(track: TrackItem, newTitle: String) {
                val wasPlaying = _uiState.value.currentTrackPath == track.path
                if (wasPlaying) {
                        stopPlayback()
                }
                viewModelScope.launch {
                        val oldName = File(track.path).name
                        val res = withContext(Dispatchers.IO) {
                                library.renameTrack(track, newTitle)
                        }
                        res.onSuccess { updated ->
                                val newName = File(updated.path).name
                                val refreshed = withContext(Dispatchers.IO) {
                                        optimizer.renameRecord(oldName, newName)
                                        val saved = store.loadTrackOrder()
                                                .map { name ->
                                                        if (name == oldName) {
                                                                newName
                                                        } else {
                                                                name
                                                        }
                                                }
                                        if (saved.isNotEmpty()) {
                                                store.saveTrackOrder(saved)
                                        }
                                        library.scanTracks(saved)
                                }
                                nav.updateTracks(refreshed)
                                _uiState.update {
                                        it.copy(
                                                tracks = refreshed,
                                                statusText = "已重命名",
                                        )
                                }
                        }.onFailure { err ->
                                setStatus(err.message ?: "重命名失败")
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
                        val removedName = File(track.path).name
                        val (ok, refreshed) = withContext(Dispatchers.IO) {
                                val deleted = library.deleteTrack(track)
                                if (deleted) {
                                        optimizer.removeRecord(removedName)
                                }
                                val oldSaved = store.loadTrackOrder()
                                val saved = oldSaved
                                        .filterNot { it == removedName }
                                if (oldSaved.isNotEmpty()) {
                                        store.saveTrackOrder(saved)
                                }
                                deleted to library.scanTracks(saved)
                        }
                        nav.updateTracks(refreshed)
                        _uiState.update {
                                it.copy(
                                        tracks = refreshed,
                                        statusText = if (ok) {
                                                "已删除: ${track.title}"
                                        } else {
                                                "删除失败"
                                        },
                                )
                        }
                }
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
