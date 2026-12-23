/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.player

import android.app.PendingIntent
import android.content.Intent
import android.net.Uri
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
import dev.lumigtk.app.MainActivity
import dev.lumigtk.app.model.TrackItem
import java.io.File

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

        private val endListener = object : Player.Listener {
                override fun onPlaybackStateChanged(playbackState: Int) {
                        if (playbackState != Player.STATE_ENDED) {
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
                        .setAudioAttributes(attrs, true)
                        .setHandleAudioBecomingNoisy(true)
                        .build()
                exo.repeatMode = Player.REPEAT_MODE_OFF
                exo.shuffleModeEnabled = false
                exo.addListener(endListener)
                rawPlayer = exo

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
                mediaSession = MediaSession.Builder(this, sessionPlayer)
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
                rawPlayer?.removeListener(endListener)
                mediaSession?.release()
                rawPlayer?.release()
                mediaSession = null
                rawPlayer = null
                super.onDestroy()
        }
}
