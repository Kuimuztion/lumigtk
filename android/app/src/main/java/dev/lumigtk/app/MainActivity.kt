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
import android.provider.Settings
import android.view.WindowManager
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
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
import dev.lumigtk.app.data.SafeFileOps
import dev.lumigtk.app.model.CropTarget
import dev.lumigtk.app.model.HomeCardKind
import dev.lumigtk.app.model.PlaylistItem
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.player.DesktopLyricsOverlay
import dev.lumigtk.app.player.LumiViewModel
import dev.lumigtk.app.ui.LumiAppScreen
import java.io.File

/**
 * LumiGTK Android 主活动：
 * 承载 Edge-to-Edge Compose 界面、封面/壁纸/音频/歌词/Cookies 选择器、
 * 分层返回键导航与外部视频链接分享入口。
 */
class MainActivity : ComponentActivity() {
        private val vm: LumiViewModel by viewModels()

        private var pendingCoverTrackPath: String? = null
        private var pendingCoverPlaylistId: String? = null
        private var pendingCoverHomeCardId: String? = null
        private var pendingLyricsTrackPath: String? = null
        private var pendingEnableOverlay: Boolean = false
        private var pendingInstallApkPath: String? = null

        private val pickWallpaperLauncher = registerForActivityResult(
                ActivityResultContracts.PickVisualMedia(),
        ) { uri -> uri?.let { vm.stageCropFromUri(CropTarget.Wallpaper, it) } }

        private val pickCoverLauncher = registerForActivityResult(
                ActivityResultContracts.PickVisualMedia(),
        ) { uri ->
                if (uri != null) {
                        val trkPath = pendingCoverTrackPath
                        val plId = pendingCoverPlaylistId
                        val cardId = pendingCoverHomeCardId
                        if (!trkPath.isNullOrEmpty()) {
                                vm.stageCropFromUri(CropTarget.TrackCover(trkPath), uri)
                        } else if (!plId.isNullOrEmpty()) {
                                vm.stageCropFromUri(CropTarget.PlaylistCover(plId), uri)
                        } else if (!cardId.isNullOrEmpty()) {
                                HomeCardKind.entries
                                        .firstOrNull { it.id == cardId }
                                        ?.let {
                                                vm.stageCropFromUri(
                                                        CropTarget.HomeCardCover(it),
                                                        uri,
                                                )
                                        }
                        }
                }
                pendingCoverTrackPath = null
                pendingCoverPlaylistId = null
                pendingCoverHomeCardId = null
        }

        private val pickAudioLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocument(),
        ) { uri -> uri?.let(vm::importLocalAudio) }

        private val pickFolderLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocumentTree(),
        ) { uri -> uri?.let(vm::importLocalFolder) }

        private val pickLyricsLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocument(),
        ) { uri ->
                val trkPath = pendingLyricsTrackPath
                pendingLyricsTrackPath = null
                if (uri != null && !trkPath.isNullOrEmpty()) {
                        val trk = vm.uiState.value.tracks.firstOrNull {
                                it.path == trkPath
                        } ?: TrackItem(
                                path = trkPath,
                                title = File(trkPath).nameWithoutExtension,
                                sizeBytes = File(trkPath).length(),
                        )
                        vm.importLrcForTrack(trk, uri)
                }
        }

        private val pickCookiesLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocument(),
        ) { uri -> uri?.let(vm::importCookies) }

        private val exportBackupMetaLauncher = registerForActivityResult(
                ActivityResultContracts.CreateDocument("application/octet-stream"),
        ) { uri -> uri?.let { vm.exportBackupToUri(it, includeAudio = false) } }

        private val exportBackupFullLauncher = registerForActivityResult(
                ActivityResultContracts.CreateDocument("application/octet-stream"),
        ) { uri -> uri?.let { vm.exportBackupToUri(it, includeAudio = true) } }

        private val importBackupLauncher = registerForActivityResult(
                ActivityResultContracts.OpenDocument(),
        ) { uri -> uri?.let(vm::importBackupFromUri) }

        private val notifPermLauncher = registerForActivityResult(
                ActivityResultContracts.RequestPermission(),
        ) { _ -> }

        override fun onCreate(savedInstanceState: Bundle?) {
                super.onCreate(savedInstanceState)
                if (savedInstanceState != null) {
                        pendingCoverTrackPath = savedInstanceState
                                .getString(STATE_COVER_TRACK)
                        pendingCoverPlaylistId = savedInstanceState
                                .getString(STATE_COVER_PLAYLIST)
                        pendingCoverHomeCardId = savedInstanceState
                                .getString(STATE_COVER_HOME)
                        pendingLyricsTrackPath = savedInstanceState
                                .getString(STATE_LYRICS_TRACK)
                }
                requestNotificationPermIfNeeded()
                if (savedInstanceState == null) {
                        handleShareIntent(intent)
                }

                onBackPressedDispatcher.addCallback(
                        this,
                        object : OnBackPressedCallback(true) {
                                override fun handleOnBackPressed() {
                                        if (!vm.navigateBack()) {
                                                isEnabled = false
                                                onBackPressedDispatcher.onBackPressed()
                                                isEnabled = true
                                        }
                                }
                        },
                )

                setContent {
                        val state by vm.uiState.collectAsStateWithLifecycle()
                        LaunchedEffect(state.settings.darkMode) {
                                applyEdgeToEdge(state.settings.darkMode)
                        }
                        LaunchedEffect(state.settings.keepScreenOn) {
                                applyKeepScreenOn(state.settings.keepScreenOn)
                        }
                        LaunchedEffect(state.nowPlayingOpen) {
                                DesktopLyricsOverlay.setAppState(
                                        this@MainActivity,
                                        foreground = true,
                                        nowPlayingOpen = state.nowPlayingOpen,
                                )
                        }
                        LaunchedEffect(state.updateDownload.verifiedApkPath) {
                                val apkPath = state.updateDownload.verifiedApkPath
                                if (apkPath.isNotEmpty()) {
                                        vm.clearVerifiedApkSignal()
                                        installVerifiedUpdateApk(apkPath)
                                }
                        }
                        LaunchedEffect(state.generatedPosterPath) {
                                val posterPath = state.generatedPosterPath
                                if (posterPath.isNotEmpty()) {
                                        vm.clearGeneratedPosterSignal()
                                        sharePosterFile(posterPath)
                                }
                        }
                        LumiAppScreen(
                                state = state,
                                onReadClipboard = ::readClipboardText,
                                onImportText = vm::startImportFromText,
                                onConsumePendingShare = vm::clearPendingShareText,
                                onCancelImport = vm::cancelImport,
                                onPickLocalAudio = ::launchAudioPicker,
                                onPickLocalFolder = { pickFolderLauncher.launch(null) },
                                onPickWallpaper = ::launchWallpaperPicker,
                                onCropWallpaper = {
                                        vm.stageCropFromExistingFile(
                                                CropTarget.Wallpaper,
                                                state.settings.wallpaperPath,
                                        )
                                },
                                onClearWallpaper = vm::clearWallpaper,
                                onPickTrackCover = ::launchTrackCoverPicker,
                                onClearTrackCover = vm::clearCustomTrackCover,
                                onPickPlaylistCover = ::launchPlaylistCoverPicker,
                                onCropExistingCover = vm::stageCropFromExistingFile,
                                onSetPlaylistCoverNone = { vm.setPlaylistCoverNone(it.id) },
                                onClearPlaylistCover = { vm.clearPlaylistCover(it.id) },
                                onPickHomeCardCover = ::launchHomeCardCoverPicker,
                                onSetHomeCardCoverNone = vm::setHomeCardCoverNone,
                                onClearHomeCardCover = vm::clearHomeCardCover,
                                onApplyCrop = vm::applyPendingCrop,
                                onDismissCrop = vm::dismissPendingCrop,
                                onPickLyricsFile = ::launchLyricsPicker,
                                onFetchOnlineLyrics = vm::fetchOnlineLyricsForTrack,
                                onClearLyrics = vm::clearLyricsForTrack,
                                onImportCookies = ::launchCookiesPicker,
                                onClearCookies = vm::clearCookies,
                                onUpdateYtdl = vm::updateYtdlEngine,
                                onNavigate = vm::navigateTo,
                                onNavigateBack = { vm.navigateBack() },
                                onOpenNowPlaying = vm::openNowPlaying,
                                onCloseNowPlaying = vm::closeNowPlaying,
                                onSearchQueryChange = vm::setSearchQuery,
                                onToggleShowLyrics = vm::toggleShowLyrics,
                                onPlayInScope = vm::playTrackInScope,
                                onReorderLibrary = vm::reorderTracks,
                                onReorderPlaylist = vm::moveTrackInPlaylist,
                                onCreatePlaylist = vm::createPlaylist,
                                onRenamePlaylist = vm::renamePlaylist,
                                onDeletePlaylist = vm::deletePlaylist,
                                onAddTracksToPlaylist = vm::addTracksToPlaylist,
                                onRemoveTrackFromPlaylist = vm::removeTrackFromPlaylist,
                                onToggleFavorite = vm::toggleFavorite,
                                onTogglePlay = vm::togglePlayPause,
                                onPrev = vm::playPrev,
                                onNext = vm::playNext,
                                onSeekMute = vm::setSeekMute,
                                onSeekTo = vm::seekTo,
                                onPlayModeChange = vm::setPlayMode,
                                onDarkModeChange = vm::setDarkMode,
                                onSeedSelect = vm::setSeedColor,
                                onAlphaChange = vm::setPanelAlpha,
                                onCoverDynamicColorChange = vm::setCoverDynamicColor,
                                onNowPlayingBlurBgChange = vm::setNowPlayingBlurBg,
                                onCoverVinylSpinChange = vm::setCoverVinylSpin,
                                onWavyRingEnabledChange = vm::setWavyRingEnabled,
                                onAutoplayChange = vm::setAutoplayImport,
                                onRememberPlaybackChange = vm::setRememberPlayback,
                                onSpeedChange = vm::setPlaybackSpeed,
                                onKeepScreenOnChange = vm::setKeepScreenOn,
                                onSleepTimerSelect = vm::setSleepTimerMinutes,
                                onOptimizeAudioChange = vm::setOptimizeAudio,
                                onAudioBitrateChange = vm::setAudioBitrateKbps,
                                onOpenAudioDir = ::openAudioDirectory,
                                onRefreshCacheSize = vm::refreshTempCacheSize,
                                onClearTempCache = vm::clearTempCache,
                                onRenameTrack = vm::renameTrack,
                                onDeleteTrack = vm::deleteTrack,
                                onShareTrack = ::shareTrackFile,
                                onShiftLyricsOffset = vm::shiftCurrentLyricsOffset,
                                onPlayNextTrack = vm::playNextTrack,
                                onEnqueueTrack = vm::enqueueTrack,
                                onRemoveUpNext = vm::removeUpNextAt,
                                onClearUpNext = vm::clearUpNextQueue,
                                onSetTrackTags = vm::setTrackTags,
                                onTrimTrack = vm::trimTrackLossless,
                                onReplayGainChange = vm::setReplayGain,
                                onEqEnabledChange = vm::setEqEnabled,
                                onEqPresetSelect = vm::selectEqPreset,
                                onAudioReactiveChange = vm::setAudioReactive,
                                onCrossfadeMsChange = vm::setCrossfadeMs,
                                onFloatingLyricBarChange = ::handleFloatingLyricToggle,
                                onFloatingLyricLockedChange = vm::setFloatingLyricLocked,
                                onLoadStats = vm::loadListeningStats,
                                onDismissStats = vm::dismissListeningStats,
                                onExportLyricsPoster = vm::exportLyricsPoster,
                                onExportStatsPoster = vm::exportStatsPoster,
                                onSetAbA = vm::setAbPointA,
                                onSetAbB = vm::setAbPointB,
                                onTrimAb = vm::trimAbRange,
                                onCycleSmartFilter = vm::cycleSmartFilter,
                                onToggleMultiSelect = vm::toggleMultiSelectMode,
                                onToggleSelectTrack = vm::toggleSelectTrack,
                                onToggleSelectAllVisible = { list ->
                                        vm.toggleSelectAllVisible(list.map { it.path })
                                },
                                onBatchAddToPlaylist = vm::batchAddSelectedToPlaylist,
                                onBatchSetTags = vm::batchSetSelectedTags,
                                onBatchFetchLyrics = vm::batchFetchLyricsForSelected,
                                onBatchDelete = vm::batchDeleteSelected,
                                onReadCurrentRawLrc = vm::readCurrentRawLrc,
                                onSaveCurrentRawLrc = vm::saveCurrentRawLrc,
                                onDiscoverLanPeers = vm::discoverLanPeers,
                                onToggleLanSyncServer = vm::toggleLanSyncServer,
                                onPullFromLanPeer = vm::pullFromLanPeer,
                                onExportBackupMeta = {
                                        exportBackupMetaLauncher.launch("LumiGTK-meta.lumibak")
                                },
                                onExportBackupFull = {
                                        exportBackupFullLauncher.launch("LumiGTK-full.lumibak")
                                },
                                onImportBackup = {
                                        importBackupLauncher.launch(arrayOf("*/*"))
                                },
                                onCheckUpdate = vm::checkOfficialUpdate,
                                onStartAutoUpdate = vm::startAutoUpdateDownload,
                                onCancelAutoUpdate = vm::cancelAutoUpdateDownload,
                                onDismissUpdate = vm::dismissUpdateResult,
                                onOpenExternalUrl = ::openOfficialUrl,
                        )
                }
        }

        override fun onStart() {
                super.onStart()
                DesktopLyricsOverlay.setAppState(
                        this,
                        foreground = true,
                        nowPlayingOpen = vm.uiState.value.nowPlayingOpen,
                )
        }

        override fun onResume() {
                super.onResume()
                val granted = DesktopLyricsOverlay.hasOverlayPermission(this)
                if (pendingEnableOverlay) {
                        pendingEnableOverlay = false
                        if (granted) {
                                vm.setFloatingLyricBar(true)
                        } else {
                                vm.setStatus("未授予悬浮窗权限，未能开启桌面歌词")
                        }
                } else if (vm.uiState.value.settings.floatingLyricBar && !granted) {
                        vm.setFloatingLyricBar(false)
                }
                val apkPending = pendingInstallApkPath
                if (!apkPending.isNullOrEmpty()) {
                        pendingInstallApkPath = null
                        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O ||
                                packageManager.canRequestPackageInstalls()
                        ) {
                                installVerifiedUpdateApk(apkPending)
                        } else {
                                vm.setStatus("未授予「安装未知应用」权限，无法自动安装更新")
                        }
                }
        }

        private fun installVerifiedUpdateApk(apkPath: String) {
                val apkFile = File(apkPath)
                val updDir = File(cacheDir, "updates")
                if (!apkFile.isFile || !SafeFileOps.isWithinDir(updDir, apkFile)) {
                        vm.setStatus("更新安装包路径校验失败")
                        return
                }
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O &&
                        !packageManager.canRequestPackageInstalls()
                ) {
                        pendingInstallApkPath = apkFile.absolutePath
                        Toast.makeText(
                                this,
                                "请授予 LumiGTK「安装未知应用」权限以自动完成更新",
                                Toast.LENGTH_LONG,
                        ).show()
                        val intent = Intent(
                                Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                                Uri.parse("package:$packageName"),
                        )
                        if (runCatching { startActivity(intent) }.isFailure) {
                                pendingInstallApkPath = null
                                vm.setStatus("无法打开系统安装权限设置页")
                        }
                        return
                }
                val uri = runCatching {
                        FileProvider.getUriForFile(
                                this,
                                "$packageName.fileprovider",
                                apkFile,
                        )
                }.getOrNull()
                if (uri == null) {
                        vm.setStatus("无法生成安装器文件 URI")
                        return
                }
                val intent = Intent(Intent.ACTION_VIEW).apply {
                        setDataAndType(uri, "application/vnd.android.package-archive")
                        addFlags(
                                Intent.FLAG_GRANT_READ_URI_PERMISSION or
                                        Intent.FLAG_ACTIVITY_NEW_TASK,
                        )
                }
                if (runCatching { startActivity(intent) }.isFailure) {
                        vm.setStatus("调起系统安装器失败")
                }
        }

        override fun onStop() {
                super.onStop()
                DesktopLyricsOverlay.setAppState(
                        this,
                        foreground = false,
                        nowPlayingOpen = vm.uiState.value.nowPlayingOpen,
                )
        }

        private fun handleFloatingLyricToggle(enabled: Boolean) {
                if (!enabled) {
                        pendingEnableOverlay = false
                        vm.setFloatingLyricBar(false)
                        return
                }
                if (DesktopLyricsOverlay.hasOverlayPermission(this)) {
                        vm.setFloatingLyricBar(true)
                        return
                }
                pendingEnableOverlay = true
                Toast.makeText(
                        this,
                        "请授予 LumiGTK「显示在其他应用上层」权限",
                        Toast.LENGTH_LONG,
                ).show()
                val intent = Intent(
                        Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                        Uri.parse("package:$packageName"),
                )
                val ok = runCatching { startActivity(intent) }.isSuccess
                if (!ok) {
                        pendingEnableOverlay = false
                        vm.setStatus("无法打开系统悬浮窗权限设置页")
                }
        }

        override fun onSaveInstanceState(outState: Bundle) {
                super.onSaveInstanceState(outState)
                outState.putString(STATE_COVER_TRACK, pendingCoverTrackPath)
                outState.putString(STATE_COVER_PLAYLIST, pendingCoverPlaylistId)
                outState.putString(STATE_COVER_HOME, pendingCoverHomeCardId)
                outState.putString(STATE_LYRICS_TRACK, pendingLyricsTrackPath)
        }

        override fun onNewIntent(intent: Intent) {
                super.onNewIntent(intent)
                handleShareIntent(intent)
        }

        private fun launchAudioPicker() {
                pickAudioLauncher.launch(arrayOf("audio/*"))
        }

        private fun launchWallpaperPicker() {
                val media = ActivityResultContracts.PickVisualMedia.ImageOnly
                pickWallpaperLauncher.launch(PickVisualMediaRequest(media))
        }

        private fun launchTrackCoverPicker(track: TrackItem) {
                pendingCoverTrackPath = track.path
                pendingCoverPlaylistId = null
                pendingCoverHomeCardId = null
                val media = ActivityResultContracts.PickVisualMedia.ImageOnly
                pickCoverLauncher.launch(PickVisualMediaRequest(media))
        }

        private fun launchPlaylistCoverPicker(playlist: PlaylistItem) {
                pendingCoverTrackPath = null
                pendingCoverPlaylistId = playlist.id
                pendingCoverHomeCardId = null
                val media = ActivityResultContracts.PickVisualMedia.ImageOnly
                pickCoverLauncher.launch(PickVisualMediaRequest(media))
        }

        private fun launchHomeCardCoverPicker(kind: HomeCardKind) {
                pendingCoverTrackPath = null
                pendingCoverPlaylistId = null
                pendingCoverHomeCardId = kind.id
                val media = ActivityResultContracts.PickVisualMedia.ImageOnly
                pickCoverLauncher.launch(PickVisualMediaRequest(media))
        }

        private fun launchLyricsPicker(track: TrackItem) {
                pendingLyricsTrackPath = track.path
                pickLyricsLauncher.launch(arrayOf("text/*", "*/*"))
        }

        private fun launchCookiesPicker() {
                pickCookiesLauncher.launch(arrayOf("text/*", "*/*"))
        }

        private fun openOfficialUrl(url: String) {
                if (!url.startsWith("https://lumigtk.mikutrive.us.ci/")) {
                        return
                }
                val intent = Intent(Intent.ACTION_VIEW, Uri.parse(url))
                runCatching { startActivity(intent) }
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
                // 立即移除已消费的 EXTRA_TEXT，防止配置变更/旋屏重复触发导入
                intent.removeExtra(Intent.EXTRA_TEXT)
                if (!shared.isNullOrBlank()) {
                        vm.queueSharedImport(shared)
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
                val candidates = buildAudioDirIntents()
                for ((idx, target) in candidates.withIndex()) {
                        val ok = runCatching { startActivity(target) }.isSuccess
                        if (!ok) {
                                continue
                        }
                        if (idx >= 2) {
                                copyPathWithToast(dir.absolutePath)
                        }
                        return
                }
                copyPathWithToast(dir.absolutePath)
        }

        private fun buildAudioDirIntents(): List<Intent> {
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

        private fun sharePosterFile(posterPath: String) {
                val posterDir = File(cacheDir, "posters")
                val file = File(posterPath)
                if (!file.isFile || !SafeFileOps.isWithinDir(posterDir, file)) {
                        vm.setStatus("海报文件不存在或路径非法")
                        return
                }
                val uri = runCatching {
                        FileProvider.getUriForFile(
                                this,
                                "$packageName.fileprovider",
                                file,
                        )
                }.getOrNull()
                if (uri == null) {
                        vm.setStatus("无法生成海报分享链接")
                        return
                }
                val send = Intent(Intent.ACTION_SEND).apply {
                        type = "image/png"
                        putExtra(Intent.EXTRA_STREAM, uri)
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                }
                val ok = runCatching {
                        startActivity(Intent.createChooser(send, "分享 M3 莫奈海报"))
                }.isSuccess
                if (!ok) {
                        vm.setStatus("未找到可用的图片分享应用")
                }
        }

        private fun shareTrackFile(track: TrackItem) {
                val base = getExternalFilesDir(null) ?: filesDir
                val audioDir = File(base, "audio")
                val file = File(track.path)
                if (!file.isFile || !SafeFileOps.isWithinDir(audioDir, file)) {
                        vm.setStatus("音频文件不存在或路径非法")
                        return
                }
                val uri = runCatching {
                        FileProvider.getUriForFile(
                                this,
                                "$packageName.fileprovider",
                                file,
                        )
                }.getOrNull()
                if (uri == null) {
                        vm.setStatus("无法生成分享链接")
                        return
                }
                val send = Intent(Intent.ACTION_SEND).apply {
                        type = "audio/*"
                        putExtra(Intent.EXTRA_STREAM, uri)
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                }
                val ok = runCatching {
                        startActivity(Intent.createChooser(send, "分享音频"))
                }.isSuccess
                if (!ok) {
                        vm.setStatus("未找到可用的分享应用")
                }
        }

        companion object {
                private const val STATE_COVER_TRACK = "pending_cover_track"
                private const val STATE_COVER_PLAYLIST = "pending_cover_pl"
                private const val STATE_COVER_HOME = "pending_cover_home"
                private const val STATE_LYRICS_TRACK = "pending_lyrics_track"
        }
}
