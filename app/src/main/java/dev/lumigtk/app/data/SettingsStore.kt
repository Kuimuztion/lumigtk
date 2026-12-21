/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.graphics.BitmapFactory
import android.net.Uri
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.PlayMode
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.theme.MonetEngine
import org.json.JSONArray
import java.io.File

/**
 * 应用设置、自定义曲目顺序、壁纸与 cookies.txt 持久化仓库。
 * 所有键名向后兼容，覆盖安装新版本 APK 时绝不清空或改写用户已有数据。
 */
class SettingsStore(private val context: Context) {
        private val prefs = context.getSharedPreferences(
                PREFS_NAME,
                Context.MODE_PRIVATE,
        )

        /**
         * 读取持久化配置（若壁纸文件已失效则自动清空路径）。
         */
        fun load(): LumiSettings {
                val wp = prefs.getString(KEY_WALLPAPER, "") ?: ""
                val validWp = if (wp.isNotEmpty() && File(wp).isFile) wp else ""
                val alpha = prefs.getFloat(KEY_ALPHA, 0.88f)
                        .coerceIn(0.3f, 1.0f)
                val speed = prefs.getFloat(KEY_SPEED, 1.0f)
                        .coerceIn(0.5f, 2.0f)
                return LumiSettings(
                        darkMode = prefs.getBoolean(KEY_DARK, true),
                        wallpaperPath = validWp,
                        panelAlpha = alpha,
                        playMode = PlayMode.fromCode(
                                prefs.getInt(KEY_PLAY_MODE, 0),
                        ),
                        autoplayImport = prefs.getBoolean(KEY_AUTOPLAY, false),
                        seedColor = RgbColor(
                                r = prefs.getInt(KEY_SEED_R, 27),
                                g = prefs.getInt(KEY_SEED_G, 110),
                                b = prefs.getInt(KEY_SEED_B, 243),
                        ),
                        playbackSpeed = speed,
                        keepScreenOn = prefs.getBoolean(KEY_KEEP_SCREEN, false),
                        autoOptimize = prefs.getBoolean(
                                KEY_AUTO_OPTIMIZE,
                                false,
                        ),
                )
        }

        /**
         * 持久化保存应用配置。
         */
        fun save(cfg: LumiSettings) {
                prefs.edit()
                        .putBoolean(KEY_DARK, cfg.darkMode)
                        .putString(KEY_WALLPAPER, cfg.wallpaperPath)
                        .putFloat(
                                KEY_ALPHA,
                                cfg.panelAlpha.coerceIn(0.3f, 1.0f),
                        )
                        .putInt(KEY_PLAY_MODE, cfg.playMode.code)
                        .putBoolean(KEY_AUTOPLAY, cfg.autoplayImport)
                        .putInt(KEY_SEED_R, cfg.seedColor.r)
                        .putInt(KEY_SEED_G, cfg.seedColor.g)
                        .putInt(KEY_SEED_B, cfg.seedColor.b)
                        .putFloat(
                                KEY_SPEED,
                                cfg.playbackSpeed.coerceIn(0.5f, 2.0f),
                        )
                        .putBoolean(KEY_KEEP_SCREEN, cfg.keepScreenOn)
                        .putBoolean(KEY_AUTO_OPTIMIZE, cfg.autoOptimize)
                        .apply()
        }

        /**
         * 读取用户自定义曲目顺序（保存为音频文件名列表）。
         */
        fun loadTrackOrder(): List<String> {
                val raw = prefs.getString(KEY_TRACK_ORDER, null)
                        ?: return emptyList()
                return runCatching {
                        val arr = JSONArray(raw)
                        List(arr.length()) { idx -> arr.getString(idx) }
                }.getOrDefault(emptyList())
        }

        /**
         * 保存用户自定义曲目顺序。
         */
        fun saveTrackOrder(fileNames: List<String>) {
                val arr = JSONArray()
                fileNames.forEach { arr.put(it) }
                prefs.edit().putString(KEY_TRACK_ORDER, arr.toString()).apply()
        }

        /**
         * 从系统图库 Uri 复制壁纸至应用私有目录，并提取 Monet 种子色。
         */
        fun importWallpaper(uri: Uri): Pair<String, RgbColor?>? {
                val dir = File(context.filesDir, "wallpaper").apply { mkdirs() }
                val stamp = System.currentTimeMillis()
                val dst = File(dir, "wallpaper_$stamp.img")
                val copied = runCatching {
                        val cr = context.contentResolver
                        cr.openInputStream(uri)?.use { ins ->
                                dst.outputStream().use { out ->
                                        ins.copyTo(out)
                                }
                        } ?: return null
                }.isSuccess
                if (!copied || !dst.isFile || dst.length() == 0L) {
                        dst.delete()
                        return null
                }
                dir.listFiles()?.forEach { old ->
                        if (old.absolutePath != dst.absolutePath) {
                                old.delete()
                        }
                }
                val seed = decodeAndExtractSeed(dst)
                return Pair(dst.absolutePath, seed)
        }

        /**
         * 自适应降采样解码壁纸用于取色，防止超大 4K/8K 原图触发 OOM。
         */
        private fun decodeAndExtractSeed(file: File): RgbColor? {
                val bounds = BitmapFactory.Options().apply {
                        inJustDecodeBounds = true
                }
                BitmapFactory.decodeFile(file.absolutePath, bounds)
                val maxSide = maxOf(bounds.outWidth, bounds.outHeight)
                var sample = 1
                while (maxSide / sample > 256) {
                        sample *= 2
                }
                val opts = BitmapFactory.Options().apply {
                        inSampleSize = sample
                }
                val bmp = BitmapFactory.decodeFile(file.absolutePath, opts)
                        ?: return null
                return try {
                        MonetEngine.extractSeedFromBitmap(bmp)
                } finally {
                        bmp.recycle()
                }
        }

        /**
         * 清除私有目录壁纸文件。
         */
        fun clearWallpaperFiles() {
                val dir = File(context.filesDir, "wallpaper")
                dir.listFiles()?.forEach { it.delete() }
        }

        /**
         * 获取可选 cookies.txt 文件路径（供 B 站/抖音会员或风控视频使用）。
         */
        fun cookiesFile(): File {
                return File(context.filesDir, "cookies.txt")
        }

        /**
         * 判断当前是否已导入 cookies.txt。
         */
        fun hasCookies(): Boolean {
                val f = cookiesFile()
                return f.isFile && f.length() > 0L
        }

        /**
         * 从外部文件选择器安全导入 cookies.txt（先写入临时文件校验非空再替换，
         * 防止误选空文件破坏原有 Cookies）。
         */
        fun importCookies(uri: Uri): Boolean {
                val dst = cookiesFile()
                val tmp = File(context.filesDir, "cookies.txt.tmp")
                return runCatching {
                        val cr = context.contentResolver
                        cr.openInputStream(uri)?.use { ins ->
                                tmp.outputStream().use { out ->
                                        ins.copyTo(out)
                                }
                        } ?: return false
                        if (!tmp.isFile || tmp.length() == 0L) {
                                tmp.delete()
                                return false
                        }
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                        dst.isFile && dst.length() > 0L
                }.onFailure {
                        tmp.delete()
                }.getOrDefault(false)
        }

        /**
         * 清除已导入的 cookies.txt。
         */
        fun clearCookies() {
                cookiesFile().delete()
        }

        /**
         * 实时统计当前可清理临时缓存目录总字节数（与 clearTempCache 范围完全一致）。
         */
        fun getTempCacheBytes(): Long {
                val cache = context.cacheDir ?: return 0L
                var total = 0L
                cache.listFiles()?.forEach { child ->
                        total += folderSize(child)
                }
                return total
        }

        /**
         * 清理导入临时目录与图片解码缓存（绝不触碰曲库、壁纸与用户设置）。
         */
        fun clearTempCache(): Long {
                val cache = context.cacheDir ?: return 0L
                val before = getTempCacheBytes()
                cache.listFiles()?.forEach { child ->
                        val name = child.name
                        if (name.startsWith("lumi_imp_") ||
                                name.startsWith("lumi_opt_")
                        ) {
                                return@forEach
                        }
                        child.deleteRecursively()
                }
                val after = getTempCacheBytes()
                return (before - after).coerceAtLeast(0L)
        }

        private fun folderSize(file: File): Long {
                if (file.isFile) {
                        return file.length()
                }
                var sum = 0L
                file.listFiles()?.forEach { sum += folderSize(it) }
                return sum
        }

        companion object {
                private const val PREFS_NAME = "lumigtk_settings"
                private const val KEY_DARK = "dark_mode"
                private const val KEY_WALLPAPER = "wallpaper_path"
                private const val KEY_ALPHA = "panel_alpha"
                private const val KEY_PLAY_MODE = "play_mode"
                private const val KEY_AUTOPLAY = "autoplay_import"
                private const val KEY_SEED_R = "seed_r"
                private const val KEY_SEED_G = "seed_g"
                private const val KEY_SEED_B = "seed_b"
                private const val KEY_SPEED = "playback_speed"
                private const val KEY_KEEP_SCREEN = "keep_screen_on"
                private const val KEY_AUTO_OPTIMIZE = "auto_optimize"
                private const val KEY_TRACK_ORDER = "track_order_json"
        }
}
