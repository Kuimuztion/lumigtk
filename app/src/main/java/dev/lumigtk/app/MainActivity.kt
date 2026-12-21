/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app

import android.Manifest
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.DocumentsContract
import android.view.WindowManager
import android.widget.Toast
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
        ) { uri -> uri?.let(vm::setWallpaperFromUri) }

        private val pickAudioLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocument(),
        ) { uri -> uri?.let(vm::importLocalAudio) }

        private val pickCookiesLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocument(),
        ) { uri -> uri?.let(vm::importCookies) }

        private val notifPermLauncher = registerForActivityResult(
                ActivityResultContracts.RequestPermission(),
        ) { _ -> }

        override fun onCreate(savedInstanceState: Bundle?) {
                super.onCreate(savedInstanceState)
                requestNotificationPermIfNeeded()
                if (savedInstanceState == null) {
                        handleShareIntent(intent)
                }

                setContent {
                        val state by vm.uiState.collectAsStateWithLifecycle()
                        LaunchedEffect(state.settings.darkMode) {
                                applyEdgeToEdge(state.settings.darkMode)
                        }
                        LaunchedEffect(state.settings.keepScreenOn) {
                                applyKeepScreenOn(state.settings.keepScreenOn)
                        }
                        LumiAppScreen(
                                state = state,
                                onReadClipboard = ::readClipboardText,
                                onImportText = vm::startImportFromText,
                                onPickLocalAudio = ::launchAudioPicker,
                                onPickWallpaper = ::launchWallpaperPicker,
                                onClearWallpaper = vm::clearWallpaper,
                                onImportCookies = ::launchCookiesPicker,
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
                                onAutoOptimizeChange = vm::setAutoOptimize,
                                onSpeedChange = vm::setPlaybackSpeed,
                                onKeepScreenOnChange = vm::setKeepScreenOn,
                                onSleepTimerSelect = vm::setSleepTimerMinutes,
                                onOpenAudioDir = ::openAudioDirectory,
                                onRefreshCacheSize = vm::refreshTempCacheSize,
                                onClearTempCache = vm::clearTempCache,
                                onRenameTrack = vm::renameTrack,
                                onDeleteTrack = vm::deleteTrack,
                                onShareTrack = ::shareTrackFile,
                        )
                }
        }

        override fun onNewIntent(intent: Intent) {
                super.onNewIntent(intent)
                setIntent(intent)
                handleShareIntent(intent)
        }

        private fun launchAudioPicker() {
                pickAudioLauncher.launch(arrayOf("audio/*"))
        }

        private fun launchWallpaperPicker() {
                val media = ActivityResultContracts.PickVisualMedia.ImageOnly
                pickWallpaperLauncher.launch(PickVisualMediaRequest(media))
        }

        private fun launchCookiesPicker() {
                pickCookiesLauncher.launch(arrayOf("text/*", "*/*"))
        }

        private fun applyKeepScreenOn(enabled: Boolean) {
                val flag = WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                if (enabled) {
                        window.addFlags(flag)
                } else {
                        window.clearFlags(flag)
                }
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
                val perm = Manifest.permission.POST_NOTIFICATIONS
                val status = ContextCompat.checkSelfPermission(this, perm)
                if (status != PackageManager.PERMISSION_GRANTED) {
                        notifPermLauncher.launch(perm)
                }
        }

        private fun handleShareIntent(intent: Intent?) {
                if (intent?.action != Intent.ACTION_SEND) {
                        return
                }
                val shared = intent.getStringExtra(Intent.EXTRA_TEXT)
                if (!shared.isNullOrBlank()) {
                        vm.startImportFromText(shared)
                        intent.removeExtra(Intent.EXTRA_TEXT)
                        intent.action = Intent.ACTION_MAIN
                }
        }

        private fun readClipboardText(): String {
                val cm = getSystemService(ClipboardManager::class.java)
                        ?: return ""
                val clip = cm.primaryClip ?: return ""
                if (clip.itemCount == 0) {
                        return ""
                }
                return clip.getItemAt(0).coerceToText(this)?.toString().orEmpty()
        }

        private fun openAudioDirectory() {
                val base = getExternalFilesDir(null) ?: filesDir
                val dir = File(base, "audio").apply { mkdirs() }
                val candidates = buildAudioDirIntents(dir)
                for ((idx, target) in candidates.withIndex()) {
                        val ok = runCatching { startActivity(target) }.isSuccess
                        if (!ok) {
                                continue
                        }
                        if (idx >= 3) {
                                copyPathWithToast(dir.absolutePath)
                        }
                        return
                }
                copyPathWithToast(dir.absolutePath)
        }

        private fun buildAudioDirIntents(dir: File): List<Intent> {
                val authority = "com.android.externalstorage.documents"
                val relPath = "Android/data/$packageName/files/audio"
                val docUri = DocumentsContract.buildDocumentUri(
                        authority,
                        "primary:$relPath",
                )
                val rootUri = DocumentsContract.buildRootUri(
                        authority,
                        "primary",
                )
                return listOf(
                        dirIntent(docUri, DocumentsContract.Document.MIME_TYPE_DIR),
                        dirIntent(docUri, "resource/folder"),
                        Intent(Intent.ACTION_VIEW).apply {
                                setDataAndType(Uri.fromFile(dir), "resource/folder")
                        },
                        Intent(Intent.ACTION_VIEW).apply { data = rootUri },
                )
        }

        private fun dirIntent(uri: Uri, mime: String): Intent {
                return Intent(Intent.ACTION_VIEW).apply {
                        setDataAndType(uri, mime)
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                }
        }

        private fun copyPathWithToast(path: String) {
                val cm = getSystemService(ClipboardManager::class.java)
                cm?.setPrimaryClip(ClipData.newPlainText("audio_dir", path))
                vm.setStatus("已复制曲库目录路径：$path")
                Toast.makeText(
                        this,
                        "已复制目录路径：$path",
                        Toast.LENGTH_LONG,
                ).show()
        }

        private fun shareTrackFile(track: TrackItem) {
                val file = File(track.path)
                if (!file.isFile) {
                        vm.setStatus("音频文件不存在")
                        return
                }
                val uri = FileProvider.getUriForFile(
                        this,
                        "$packageName.fileprovider",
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
