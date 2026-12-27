/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.player

import android.app.PendingIntent
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.media.audiofx.Equalizer
import android.net.Uri
import android.os.Handler
import android.os.Looper
import androidx.compose.ui.graphics.toArgb
import androidx.media3.common.AudioAttributes
import androidx.media3.common.C
import androidx.media3.common.ForwardingPlayer
import androidx.media3.common.MediaItem
import androidx.media3.common.MediaMetadata
import androidx.media3.common.Player
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.session.MediaSession
import androidx.media3.session.MediaSessionService
import androidx.media3.session.SessionCommands
import dev.lumigtk.app.MainActivity
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.data.SettingsStore
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.theme.MonetEngine
import java.io.ByteArrayOutputStream
import java.io.File
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * 进程内共享的播放队列、睡眠定时与原生均衡器协调中心，
 * 确保前台 UI、后台服务与锁屏按键始终同步。
 */
object PlaybackRuntime {
        val navigator = QueueNavigator()

        @Volatile
        var coverResolver: ((String) -> String)? = null

        @Volatile
        var eqEnabled: Boolean = false
                private set

        @Volatile
        var eqPreset: Int = 0
                private set

        @Volatile
        var eqBandsDb: IntArray = intArrayOf(0, 0, 0, 0, 0)
                private set

        @Volatile
        var sleepRemainingSec: Int = 0
                private set

        @Volatile
        var sleepSelectedMin: Int = 0
                private set

        @Volatile
        var sleepStopAfterCurrent: Boolean = false
                private set

        @Volatile
        var onSleepTick: ((remSec: Int, selMin: Int, afterTrack: Boolean) -> Unit)? = null

        @Volatile
        var onSleepAction: ((min: Int, afterTrack: Boolean) -> Unit)? = null

        @Volatile
        var onEqChanged: (() -> Unit)? = null

        fun updateEqState(enabled: Boolean, preset: Int, bandsDb: IntArray) {
                eqEnabled = enabled
                eqPreset = preset
                eqBandsDb = bandsDb.copyOf(5)
                onEqChanged?.invoke()
        }

        fun requestSleepTimer(minutes: Int, stopAfterCurrent: Boolean = false) {
                sleepSelectedMin = if (stopAfterCurrent) -1 else minutes.coerceAtLeast(0)
                sleepStopAfterCurrent = stopAfterCurrent
                sleepRemainingSec = if (stopAfterCurrent || minutes <= 0) 0 else minutes * 60
                onSleepAction?.invoke(minutes, stopAfterCurrent)
                onSleepTick?.invoke(sleepRemainingSec, sleepSelectedMin, sleepStopAfterCurrent)
        }

        internal fun publishSleepState(remSec: Int, selMin: Int, afterTrack: Boolean) {
                sleepRemainingSec = remSec
                sleepSelectedMin = selMin
                sleepStopAfterCurrent = afterTrack
                onSleepTick?.invoke(remSec, selMin, afterTrack)
        }

        private fun loadArtworkThumbnailBytes(path: String): ByteArray? {
                if (path.isEmpty()) return null
                val f = File(path)
                if (!f.isFile || f.length() <= 0L || f.length() > 16L * 1024L * 1024L) {
                        return null
                }
                return runCatching {
                        val opts = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                        BitmapFactory.decodeFile(path, opts)
                        if (opts.outWidth <= 0 || opts.outHeight <= 0) return null
                        var sample = 1
                        while (opts.outWidth / sample > 512 || opts.outHeight / sample > 512) {
                                sample *= 2
                        }
                        val decOpts = BitmapFactory.Options().apply {
                                inSampleSize = sample
                                inPreferredConfig = Bitmap.Config.RGB_565
                        }
                        val bmp = BitmapFactory.decodeFile(path, decOpts) ?: return null
                        try {
                                ByteArrayOutputStream().use { bos ->
                                        bmp.compress(Bitmap.CompressFormat.JPEG, 82, bos)
                                        bos.toByteArray()
                                }
                        } finally {
                                bmp.recycle()
                        }
                }.getOrNull()
        }

        fun buildMediaItem(
                track: TrackItem,
                coverPath: String = "",
        ): MediaItem {
                val resolvedCover = coverPath.ifEmpty {
                        coverResolver?.invoke(File(track.path).name).orEmpty()
                }
                val metaBuilder = MediaMetadata.Builder()
                        .setTitle(track.title)
                        .setArtist("LumiGTK")
                val artBytes = loadArtworkThumbnailBytes(resolvedCover)
                if (artBytes != null && artBytes.isNotEmpty()) {
                        metaBuilder.setArtworkData(
                                artBytes,
                                MediaMetadata.PICTURE_TYPE_FRONT_COVER,
                        )
                }
                return MediaItem.Builder()
                        .setMediaId(track.path)
                        .setUri(Uri.fromFile(File(track.path)))
                        .setMediaMetadata(metaBuilder.build())
                        .build()
        }
}

/**
 * 后台媒体播放服务：托管 ExoPlayer 与系统 MediaSession，
 * 通过 QueueNavigator 驱动纯随机遍历与单曲自动续播，
 * 无论亮屏、息屏或锁屏按键切歌均保持一致行为。
 */
@UnstableApi
class PlaybackService : MediaSessionService() {
        private var mediaSession: MediaSession? = null
        private var rawPlayer: ExoPlayer? = null
        private var equalizer: Equalizer? = null
        private var eqSessionId: Int = C.AUDIO_SESSION_ID_UNSET
        private val mainHandler = Handler(Looper.getMainLooper())
        private val lyricIo: ExecutorService = Executors.newSingleThreadExecutor()
        private var lyricTickRunning = false
        private var sleepRemSec = 0
        private var sleepSelMin = 0
        private var sleepAfterTrack = false

        private val sleepTickRunnable = object : Runnable {
                override fun run() {
                        if (sleepRemSec <= 0) {
                                return
                        }
                        sleepRemSec--
                        if (sleepRemSec <= 0) {
                                sleepSelMin = 0
                                sleepAfterTrack = false
                                rawPlayer?.pause()
                                PlaybackRuntime.publishSleepState(0, 0, false)
                                return
                        }
                        PlaybackRuntime.publishSleepState(sleepRemSec, sleepSelMin, false)
                        mainHandler.postDelayed(this, 1000L)
                }
        }

        private fun applySleepTimer(minutes: Int, afterTrack: Boolean) {
                mainHandler.removeCallbacks(sleepTickRunnable)
                sleepAfterTrack = afterTrack
                if (afterTrack) {
                        sleepRemSec = 0
                        sleepSelMin = -1
                        PlaybackRuntime.publishSleepState(0, -1, true)
                        return
                }
                if (minutes <= 0) {
                        sleepRemSec = 0
                        sleepSelMin = 0
                        PlaybackRuntime.publishSleepState(0, 0, false)
                        return
                }
                sleepSelMin = minutes
                sleepRemSec = minutes * 60
                PlaybackRuntime.publishSleepState(sleepRemSec, sleepSelMin, false)
                mainHandler.postDelayed(sleepTickRunnable, 1000L)
        }

        private fun applyEqualizerState() {
                val p = rawPlayer ?: return
                val sid = p.audioSessionId
                if (sid == C.AUDIO_SESSION_ID_UNSET || sid <= 0) return
                runCatching {
                        if (equalizer == null || eqSessionId != sid) {
                                runCatching { equalizer?.release() }
                                equalizer = Equalizer(0, sid)
                                eqSessionId = sid
                        }
                        val eq = equalizer ?: return
                        eq.enabled = PlaybackRuntime.eqEnabled
                        if (PlaybackRuntime.eqEnabled) {
                                val bands = eq.numberOfBands.toInt().coerceAtLeast(1)
                                val range = eq.bandLevelRange
                                val minMb = range[0].toInt()
                                val maxMb = range[1].toInt()
                                val gains = PlaybackRuntime.eqBandsDb
                                for (b in 0 until bands) {
                                        val srcIdx = ((b * gains.size) / bands)
                                                .coerceIn(0, gains.lastIndex)
                                        val mb = (gains[srcIdx] * 100)
                                                .coerceIn(minMb, maxMb)
                                                .toShort()
                                        eq.setBandLevel(b.toShort(), mb)
                                }
                        }
                }
        }

        private val lyricTickRunnable = object : Runnable {
                override fun run() {
                        val p = rawPlayer
                        if (p == null || !p.isPlaying ||
                                !DesktopLyricsOverlay.isEnabled()
                        ) {
                                lyricTickRunning = false
                                return
                        }
                        DesktopLyricsOverlay.updatePosition(
                                this@PlaybackService,
                                p.currentPosition.coerceAtLeast(0L),
                        )
                        mainHandler.postDelayed(this, 150L)
                }
        }

        private fun syncOverlayTicker() {
                val p = rawPlayer
                val need = p != null && p.isPlaying &&
                        DesktopLyricsOverlay.isEnabled()
                if (need && !lyricTickRunning) {
                        lyricTickRunning = true
                        mainHandler.post(lyricTickRunnable)
                } else if (!need && lyricTickRunning) {
                        lyricTickRunning = false
                        mainHandler.removeCallbacks(lyricTickRunnable)
                }
        }

        private fun loadOverlayLyricsForMedia(mediaItem: MediaItem?) {
                val path = mediaItem?.mediaId.orEmpty()
                if (path.isEmpty()) {
                        return
                }
                if (DesktopLyricsOverlay.currentTrackPath() == path) {
                        val pos = rawPlayer?.currentPosition?.coerceAtLeast(0L) ?: 0L
                        DesktopLyricsOverlay.updatePosition(this, pos)
                        return
                }
                val title = mediaItem?.mediaMetadata?.title?.toString()
                        .orEmpty()
                        .ifBlank { File(path).nameWithoutExtension }
                val fname = File(path).name
                val appCtx = applicationContext
                runCatching {
                        lyricIo.execute {
                                val lrc = LyricsManager(appCtx).loadLyrics(
                                        path,
                                        fname,
                                )
                                DesktopLyricsOverlay.updateTrackLyrics(
                                        appCtx,
                                        path,
                                        title,
                                        lrc,
                                )
                                mainHandler.post {
                                        val pos = rawPlayer?.currentPosition
                                                ?.coerceAtLeast(0L) ?: 0L
                                        DesktopLyricsOverlay.updatePosition(
                                                appCtx,
                                                pos,
                                        )
                                }
                        }
                }
        }

        private val endListener = object : Player.Listener {
                override fun onMediaItemTransition(
                        mediaItem: MediaItem?,
                        reason: Int,
                ) {
                        loadOverlayLyricsForMedia(mediaItem)
                        syncOverlayTicker()
                }

                override fun onIsPlayingChanged(isPlaying: Boolean) {
                        val p = rawPlayer
                        if (p != null) {
                                DesktopLyricsOverlay.updatePosition(
                                        this@PlaybackService,
                                        p.currentPosition.coerceAtLeast(0L),
                                )
                        }
                        syncOverlayTicker()
                }

                override fun onAudioSessionIdChanged(audioSessionId: Int) {
                        applyEqualizerState()
                }

                override fun onPlaybackStateChanged(playbackState: Int) {
                        if (playbackState != Player.STATE_ENDED) {
                                syncOverlayTicker()
                                return
                        }
                        val player = rawPlayer ?: return
                        if (sleepAfterTrack) {
                                sleepAfterTrack = false
                                sleepSelMin = 0
                                sleepRemSec = 0
                                player.pause()
                                PlaybackRuntime.publishSleepState(0, 0, false)
                                syncOverlayTicker()
                                return
                        }
                        val next = PlaybackRuntime.navigator.nextTrack(
                                naturalEnd = true,
                        ) ?: return
                        playSingleItem(player, next)
                }
        }

        private fun playSingleItem(player: Player, track: TrackItem) {
                player.setMediaItem(PlaybackRuntime.buildMediaItem(track))
                player.prepare()
                player.play()
        }

        override fun onCreate() {
                super.onCreate()
                val attrs = AudioAttributes.Builder()
                        .setUsage(C.USAGE_MEDIA)
                        .setContentType(C.AUDIO_CONTENT_TYPE_MUSIC)
                        .build()
                val exo = ExoPlayer.Builder(this)
                        .setAudioAttributes(attrs, false)
                        .setHandleAudioBecomingNoisy(true)
                        .build()
                exo.repeatMode = Player.REPEAT_MODE_OFF
                exo.shuffleModeEnabled = false
                exo.addListener(endListener)
                rawPlayer = exo

                val initCfg = SettingsStore(this).load()
                val initPal = MonetEngine.computePalette(initCfg)
                DesktopLyricsOverlay.updateColors(
                        this,
                        initPal.primary.toArgb(),
                        initPal.onSurface.toArgb(),
                )
                DesktopLyricsOverlay.configure(
                        this,
                        initCfg.floatingLyricBar,
                        initCfg.floatingLyricLocked,
                )
                DesktopLyricsOverlay.onConfigChanged = {
                        loadOverlayLyricsForMedia(rawPlayer?.currentMediaItem)
                        syncOverlayTicker()
                }
                PlaybackRuntime.onSleepAction = { min, after ->
                        mainHandler.post { applySleepTimer(min, after) }
                }
                PlaybackRuntime.onEqChanged = {
                        mainHandler.post { applyEqualizerState() }
                }
                if (PlaybackRuntime.sleepStopAfterCurrent) {
                        applySleepTimer(0, true)
                } else if (PlaybackRuntime.sleepRemainingSec > 0) {
                        sleepRemSec = PlaybackRuntime.sleepRemainingSec
                        sleepSelMin = PlaybackRuntime.sleepSelectedMin
                        mainHandler.postDelayed(sleepTickRunnable, 1000L)
                }
                applyEqualizerState()

                // 拦截系统媒体通知/耳机切歌指令，统一路由到 QueueNavigator
                val sessionPlayer = object : ForwardingPlayer(exo) {
                        override fun getAvailableCommands(): Player.Commands {
                                return super.getAvailableCommands().buildUpon()
                                        .add(COMMAND_SEEK_TO_NEXT)
                                        .add(COMMAND_SEEK_TO_NEXT_MEDIA_ITEM)
                                        .add(COMMAND_SEEK_TO_PREVIOUS)
                                        .add(
                                                COMMAND_SEEK_TO_PREVIOUS_MEDIA_ITEM,
                                        )
                                        .build()
                        }

                        override fun isCommandAvailable(command: Int): Boolean {
                                return when (command) {
                                        COMMAND_SEEK_TO_NEXT,
                                        COMMAND_SEEK_TO_NEXT_MEDIA_ITEM,
                                        COMMAND_SEEK_TO_PREVIOUS,
                                        COMMAND_SEEK_TO_PREVIOUS_MEDIA_ITEM ->
                                                true
                                        else -> super.isCommandAvailable(command)
                                }
                        }

                        override fun hasNextMediaItem(): Boolean {
                                return PlaybackRuntime.navigator
                                        .getTracks().isNotEmpty()
                        }

                        override fun hasPreviousMediaItem(): Boolean {
                                return PlaybackRuntime.navigator
                                        .getTracks().isNotEmpty()
                        }

                        override fun seekToNext() {
                                val next = PlaybackRuntime.navigator.nextTrack(
                                        naturalEnd = false,
                                ) ?: return
                                playSingleItem(exo, next)
                        }

                        override fun seekToNextMediaItem() {
                                seekToNext()
                        }

                        override fun seekToPrevious() {
                                val prev = PlaybackRuntime.navigator.prevTrack()
                                        ?: return
                                playSingleItem(exo, prev)
                        }

                        override fun seekToPreviousMediaItem() {
                                seekToPrevious()
                        }
                }

                val openIntent = Intent(this, MainActivity::class.java).apply {
                        flags = Intent.FLAG_ACTIVITY_SINGLE_TOP
                }
                val sessionActivity = PendingIntent.getActivity(
                        this,
                        0,
                        openIntent,
                        PendingIntent.FLAG_IMMUTABLE or
                                PendingIntent.FLAG_UPDATE_CURRENT,
                )
                // 安全边界：仅本应用自身控制器拥有完整队列写入权限；
                // 系统通知栏、蓝牙耳机、车载等外部控制器仅开放安全播控指令，杜绝第三方注入任意媒体 URI。
                val sessionCallback = object : MediaSession.Callback {
                        override fun onConnect(
                                session: MediaSession,
                                controller: MediaSession.ControllerInfo,
                        ): MediaSession.ConnectionResult {
                                if (controller.uid == android.os.Process.myUid() &&
                                        controller.packageName == packageName
                                ) {
                                        return super.onConnect(session, controller)
                                }
                                val safePlayerCmds = Player.Commands.Builder()
                                        .add(Player.COMMAND_PLAY_PAUSE)
                                        .add(Player.COMMAND_STOP)
                                        .add(Player.COMMAND_SEEK_IN_CURRENT_MEDIA_ITEM)
                                        .add(Player.COMMAND_SEEK_BACK)
                                        .add(Player.COMMAND_SEEK_FORWARD)
                                        .add(Player.COMMAND_SEEK_TO_PREVIOUS)
                                        .add(Player.COMMAND_SEEK_TO_PREVIOUS_MEDIA_ITEM)
                                        .add(Player.COMMAND_SEEK_TO_NEXT)
                                        .add(Player.COMMAND_SEEK_TO_NEXT_MEDIA_ITEM)
                                        .add(Player.COMMAND_GET_CURRENT_MEDIA_ITEM)
                                        .add(Player.COMMAND_GET_METADATA)
                                        .add(Player.COMMAND_GET_TIMELINE)
                                        .add(Player.COMMAND_GET_AUDIO_ATTRIBUTES)
                                        .add(Player.COMMAND_GET_VOLUME)
                                        .add(Player.COMMAND_SET_VOLUME)
                                        .add(Player.COMMAND_ADJUST_DEVICE_VOLUME_WITH_FLAGS)
                                        .build()
                                return MediaSession.ConnectionResult.accept(
                                        SessionCommands.EMPTY,
                                        safePlayerCmds,
                                )
                        }
                }
                mediaSession = MediaSession.Builder(this, sessionPlayer)
                        .setCallback(sessionCallback)
                        .setSessionActivity(sessionActivity)
                        .build()
        }

        override fun onGetSession(
                controllerInfo: MediaSession.ControllerInfo,
        ): MediaSession? {
                return mediaSession
        }

        override fun onTaskRemoved(rootIntent: Intent?) {
                val player = rawPlayer
                if (player == null || !player.playWhenReady ||
                        player.mediaItemCount == 0
                ) {
                        stopSelf()
                }
        }

        override fun onDestroy() {
                lyricTickRunning = false
                mainHandler.removeCallbacks(lyricTickRunnable)
                mainHandler.removeCallbacks(sleepTickRunnable)
                DesktopLyricsOverlay.onConfigChanged = null
                PlaybackRuntime.onSleepAction = null
                PlaybackRuntime.onEqChanged = null
                DesktopLyricsOverlay.detachIfBackground()
                lyricIo.shutdownNow()
                runCatching { equalizer?.release() }
                equalizer = null
                rawPlayer?.removeListener(endListener)
                mediaSession?.release()
                rawPlayer?.release()
                mediaSession = null
                rawPlayer = null
                super.onDestroy()
        }
}
