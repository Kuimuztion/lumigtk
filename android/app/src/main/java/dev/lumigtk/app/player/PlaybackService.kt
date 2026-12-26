/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.player

import android.app.PendingIntent
import android.content.Intent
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
import java.io.File
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * 进程内共享的播放队列协调中心，确保前台 UI、后台服务与锁屏按键始终同步。
 */
object PlaybackRuntime {
        val navigator = QueueNavigator()

        @Volatile
        var coverResolver: ((String) -> String)? = null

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
                if (resolvedCover.isNotEmpty() && File(resolvedCover).isFile) {
                        metaBuilder.setArtworkUri(Uri.fromFile(File(resolvedCover)))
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
        private val mainHandler = Handler(Looper.getMainLooper())
        private val lyricIo: ExecutorService = Executors.newSingleThreadExecutor()
        private var lyricTickRunning = false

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

                override fun onPlaybackStateChanged(playbackState: Int) {
                        if (playbackState != Player.STATE_ENDED) {
                                syncOverlayTicker()
                                return
                        }
                        val player = rawPlayer ?: return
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
                DesktopLyricsOverlay.onConfigChanged = null
                DesktopLyricsOverlay.detachIfBackground()
                lyricIo.shutdownNow()
                rawPlayer?.removeListener(endListener)
                mediaSession?.release()
                rawPlayer?.release()
                mediaSession = null
                rawPlayer = null
                super.onDestroy()
        }
}
