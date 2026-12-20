/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app

import android.Manifest
import android.content.ClipboardManager
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.os.Build
import android.os.Bundle
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.player.LumiViewModel
import dev.lumigtk.app.ui.LumiAppScreen
import java.io.File

/**
 * LumiGTK Android 主活动：
 * 承载 Edge-to-Edge Compose 界面、系统文件/相册选择器与外部链接分享入口。
 */
class MainActivity : ComponentActivity() {
        private val vm: LumiViewModel by viewModels()

        private val pickWallpaperLauncher = registerForActivityResult(
                ActivityResultContracts.PickVisualMedia(),
        ) { uri ->
                if (uri != null) {
                        vm.setWallpaperFromUri(uri)
                }
        }

        private val pickAudioLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocument(),
        ) { uri ->
                if (uri != null) {
                        vm.importLocalAudio(uri)
                }
        }

        private val pickCookiesLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocument(),
        ) { uri ->
                if (uri != null) {
                        vm.importCookies(uri)
                }
        }

        private val notifPermLauncher = registerForActivityResult(
                ActivityResultContracts.RequestPermission(),
        ) { _ -> }

        override fun onCreate(savedInstanceState: Bundle?) {
                super.onCreate(savedInstanceState)
                requestNotificationPermIfNeeded()
                handleShareIntent(intent)

                setContent {
                        val state by vm.uiState.collectAsStateWithLifecycle()
                        LaunchedEffect(state.settings.darkMode) {
                                applyEdgeToEdge(state.settings.darkMode)
                        }
                        LaunchedEffect(state.settings.keepScreenOn) {
                                if (state.settings.keepScreenOn) {
                                        window.addFlags(
                                                WindowManager.LayoutParams
                                                        .FLAG_KEEP_SCREEN_ON,
                                        )
                                } else {
                                        window.clearFlags(
                                                WindowManager.LayoutParams
                                                        .FLAG_KEEP_SCREEN_ON,
                                        )
                                }
                        }
                        LumiAppScreen(
                                state = state,
                                onReadClipboard = ::readClipboardText,
                                onImportText = vm::startImportFromText,
                                onPickLocalAudio = {
                                        pickAudioLauncher.launch(
                                                arrayOf("audio/*"),
                                        )
                                },
                                onPickWallpaper = {
                                        pickWallpaperLauncher.launch(
                                                PickVisualMediaRequest(
                                                        ActivityResultContracts
                                                                .PickVisualMedia
                                                                .ImageOnly,
                                                ),
                                        )
                                },
                                onClearWallpaper = vm::clearWallpaper,
                                onImportCookies = {
                                        pickCookiesLauncher.launch(
                                                arrayOf("text/*", "*/*"),
                                        )
                                },
                                onClearCookies = vm::clearCookies,
                                onUpdateYtdl = vm::updateYtdlEngine,
                                onPlayTrackAt = vm::playTrackAt,
                                onReorderTracks = vm::reorderTracks,
                                onTogglePlay = vm::togglePlayPause,
                                onPrev = vm::playPrev,
                                onNext = vm::playNext,
                                onSeekMute = vm::setSeekMute,
                                onSeekTo = vm::seekTo,
                                onPlayModeChange = vm::setPlayMode,
                                onDarkModeChange = vm::setDarkMode,
                                onSeedSelect = vm::setSeedColor,
                                onAlphaChange = vm::setPanelAlpha,
                                onAutoplayChange = vm::setAutoplayImport,
                                onSpeedChange = vm::setPlaybackSpeed,
                                onKeepScreenOnChange = vm::setKeepScreenOn,
                                onSleepTimerSelect = vm::setSleepTimerMinutes,
                                onClearTempCache = vm::clearTempCache,
                                onRenameTrack = vm::renameTrack,
                                onDeleteTrack = vm::deleteTrack,
                                onShareTrack = ::shareTrackFile,
                        )
                }
        }

        override fun onNewIntent(intent: Intent) {
                super.onNewIntent(intent)
                handleShareIntent(intent)
        }

        private fun applyEdgeToEdge(dark: Boolean) {
                val style = if (dark) {
                        SystemBarStyle.dark(Color.TRANSPARENT)
                } else {
                        SystemBarStyle.light(
                                Color.TRANSPARENT,
                                Color.TRANSPARENT,
                        )
                }
                enableEdgeToEdge(
                        statusBarStyle = style,
                        navigationBarStyle = style,
                )
        }

        private fun requestNotificationPermIfNeeded() {
                if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) {
                        return
                }
                val granted = ContextCompat.checkSelfPermission(
                        this,
                        Manifest.permission.POST_NOTIFICATIONS,
                ) == PackageManager.PERMISSION_GRANTED
                if (!granted) {
                        notifPermLauncher.launch(
                                Manifest.permission.POST_NOTIFICATIONS,
                        )
                }
        }

        private fun handleShareIntent(intent: Intent?) {
                if (intent?.action != Intent.ACTION_SEND) {
                        return
                }
                val shared = intent.getStringExtra(Intent.EXTRA_TEXT)
                if (!shared.isNullOrBlank()) {
                        vm.startImportFromText(shared)
                }
        }

        private fun readClipboardText(): String {
                val cm = getSystemService(ClipboardManager::class.java)
                        ?: return ""
                val clip = cm.primaryClip ?: return ""
                if (clip.itemCount == 0) {
                        return ""
                }
                return clip.getItemAt(0).coerceToText(this)
                        ?.toString().orEmpty()
        }

        private fun shareTrackFile(track: TrackItem) {
                val file = File(track.path)
                if (!file.isFile) {
                        vm.setStatus("音频文件不存在")
                        return
                }
                val uri = FileProvider.getUriForFile(
                        this,
                        "${packageName}.fileprovider",
                        file,
                )
                val send = Intent(Intent.ACTION_SEND).apply {
                        type = "audio/*"
                        putExtra(Intent.EXTRA_STREAM, uri)
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                }
                startActivity(Intent.createChooser(send, "分享音频"))
        }
}
