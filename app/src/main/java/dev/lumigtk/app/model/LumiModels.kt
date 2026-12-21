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
        val autoOptimize: Boolean = false,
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
