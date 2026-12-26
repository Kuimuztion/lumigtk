/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.model

/**
 * 播放模式枚举（与 Windows 版保持完全一致的编号与语义）。
 */
enum class PlayMode(val code: Int, val label: String) {
        SEQUENTIAL(0, "顺序播放"),
        LOOP(1, "列表循环"),
        REPEAT_ONE(2, "单曲循环"),
        SHUFFLE(3, "随机播放");

        companion object {
                fun fromCode(code: Int): PlayMode {
                        return entries.firstOrNull { it.code == code }
                                ?: SEQUENTIAL
                }
        }
}

/**
 * 应用主导航视图（三大封面入口首页 -> 歌单 / 收藏 / 曲库）。
 */
enum class AppPage {
        HOME,
        PLAYLISTS,
        PLAYLIST_DETAIL,
        FAVORITES,
        LIBRARY,
}

/**
 * 首页三大封面入口卡片类型。
 */
enum class HomeCardKind(val id: String, val label: String) {
        PLAYLISTS("playlists", "歌单"),
        FAVORITES("favorites", "收藏"),
        LIBRARY("library", "曲库"),
}

/**
 * RGB 三元组（每通道 0..255）。
 */
data class RgbColor(
        val r: Int,
        val g: Int,
        val b: Int,
)

/**
 * 应用持久化配置（升级时向后兼容，不重置已有用户配置）。
 */
data class LumiSettings(
        val darkMode: Boolean = true,
        val wallpaperPath: String = "",
        val panelAlpha: Float = 0.88f,
        val playMode: PlayMode = PlayMode.SEQUENTIAL,
        val autoplayImport: Boolean = false,
        val seedColor: RgbColor = RgbColor(27, 110, 243),
        val playbackSpeed: Float = 1.0f,
        val keepScreenOn: Boolean = false,
        val optimizeAudio: Boolean = true,
        val audioBitrateKbps: Int = 128,
        val nowPlayingBlurBg: Boolean = true,
        val coverDynamicColor: Boolean = true,
        val coverVinylSpin: Boolean = true,
        val wavyRingEnabled: Boolean = true,
        val rememberPlayback: Boolean = true,
        val replayGain: Boolean = true,
        val audioReactive: Boolean = true,
        val crossfadeMs: Int = 600,
        val floatingLyricBar: Boolean = false,
        val floatingLyricLocked: Boolean = false,
        val lastTrackName: String = "",
        val lastPositionMs: Long = 0L,
)

/**
 * 曲库中的单条音频记录。
 */
data class TrackItem(
        val path: String,
        val title: String,
        val sizeBytes: Long,
)

/**
 * 自定义歌单数据模型。
 */
data class PlaylistItem(
        val id: String,
        val name: String,
        val coverPath: String = "",
        val trackNames: List<String> = emptyList(),
)

/**
 * 单条同步歌词记录（支持原文 + 双语翻译）。
 */
data class LyricLine(
        val timeMs: Long,
        val text: String,
        val trans: String = "",
)

/**
 * 后台视频导入任务的实时进度状态。
 */
data class ImportUiState(
        val importing: Boolean = false,
        val fraction: Float = 0f,
        val text: String = "",
)

/**
 * 后台曲库体积优化的实时进度状态。
 */
data class OptimizationUiState(
        val running: Boolean = false,
        val doneCount: Int = 0,
        val totalCount: Int = 0,
        val currentTitle: String = "",
        val currentFraction: Float = 0f,
        val bytesSaved: Long = 0L,
        val inFlightSavedBytes: Long = 0L,
)

/**
 * 可视化位置调整与裁剪目标。
 */
sealed class CropTarget {
        data class TrackCover(val trackPath: String) : CropTarget()
        data class PlaylistCover(val playlistId: String) : CropTarget()
        data class HomeCardCover(val kind: HomeCardKind) : CropTarget()
        data object Wallpaper : CropTarget()
}

/**
 * 待用户确认的交互式图片裁剪请求。
 */
data class PendingCropRequest(
        val target: CropTarget,
        val imagePath: String,
        val ownsTempFile: Boolean,
        val title: String,
        val aspectRatio: Float,
        val circleGuide: Boolean,
)

/**
 * Android 端自动更新下载与安全校验实时状态。
 */
data class UpdateDownloadState(
        val downloading: Boolean = false,
        val fraction: Float = 0f,
        val statusText: String = "",
        val verifiedApkPath: String = "",
        val errorText: String = "",
)
