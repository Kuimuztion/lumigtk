/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.importer

import android.content.Context
import com.yausername.youtubedl_android.YoutubeDL
import com.yausername.youtubedl_android.YoutubeDLRequest
import dev.lumigtk.app.data.AudioOptimizer
import dev.lumigtk.app.data.TrackLibrary
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.UUID

/**
 * 端侧视频链接导入引擎：支持 B 站、抖音、快手及其短链，
 * 借助内置 yt-dlp 下载最佳音轨，并通过 Android 原生 MediaCodec/MediaMuxer
 * 零 FFmpeg 依赖输出高压缩比 M4A (AAC-LC 128 kbps) 音频写入曲库目录。
 */
class VideoImporter(
        private val context: Context,
        private val optimizer: AudioOptimizer = AudioOptimizer(context),
) {
        @Volatile
        private var engineReady = false

        private val initLock = Any()

        /**
         * 视频导入完成结果。
         */
        data class ImportResult(
                val ok: Boolean,
                val message: String,
                val audioPath: String = "",
        )

        /**
         * 懒加载初始化内置 Python / yt-dlp 运行时（无需 FFmpeg，大幅减小 APK 体积）。
         */
        private fun ensureEngineInit() {
                if (engineReady) {
                        return
                }
                synchronized(initLock) {
                        if (engineReady) {
                                return
                        }
                        YoutubeDL.getInstance().init(context)
                        engineReady = true
                }
        }

        /**
         * 在线更新内置 yt-dlp 提取器（应对站点接口变更）。
         */
        suspend fun updateEngine(): Result<String> =
                withContext(Dispatchers.IO) {
                runCatching {
                        ensureEngineInit()
                        val status = YoutubeDL.getInstance().updateYoutubeDL(
                                context,
                                YoutubeDL.UpdateChannel.STABLE,
                        )
                        when (status) {
                                YoutubeDL.UpdateStatus.DONE ->
                                        "yt-dlp 已更新至最新版本"
                                YoutubeDL.UpdateStatus.ALREADY_UP_TO_DATE ->
                                        "yt-dlp 已经是最新版本"
                                else -> "yt-dlp 更新完成"
                        }
                }
        }

        /**
         * 执行完整导入流程：解析短链 -> 下载媒体 -> 提取无损 FLAC -> 落盘曲库。
         */
        suspend fun importUrl(
                rawUrl: String,
                audioDir: File,
                cookiesFile: File?,
                onProgress: (Float, String) -> Unit,
        ): ImportResult = withContext(Dispatchers.IO) {
                val workDir = File(
                        context.cacheDir,
                        "lumi_imp_${UUID.randomUUID().toString().take(8)}",
                ).apply { mkdirs() }
                try {
                        onProgress(0.02f, "初始化导入组件")
                        ensureEngineInit()

                        onProgress(0.05f, "解析链接")
                        val resolved = resolveShortLink(rawUrl)

                        onProgress(0.08f, "获取媒体信息")
                        val template = File(
                                workDir,
                                "%(title).60s [%(id)s].%(ext)s",
                        ).absolutePath
                        val req = buildDownloadRequest(
                                resolved,
                                template,
                                cookiesFile,
                        )
                        YoutubeDL.getInstance().execute(
                                req,
                                "lumi_import",
                        ) { pct, _, line ->
                                reportDownloadProgress(pct, line, onProgress)
                        }

                        onProgress(0.88f, "优化音频体积")
                        val produced = findProducedMedia(workDir)
                                ?: return@withContext ImportResult(
                                        ok = false,
                                        message = "下载完成，但未找到生成的媒体文件",
                                )
                        val title = extractTrackTitle(produced.name)
                        audioDir.mkdirs()
                        val dstM4a = TrackLibrary.uniqueAudioFile(
                                audioDir,
                                title,
                                "m4a",
                        )
                        val optOk = optimizer.optimizeSourceToM4a(
                                produced,
                                dstM4a,
                        )
                        val finalFile = if (optOk) {
                                optimizer.markOptimized(dstM4a)
                                dstM4a
                        } else if (TrackLibrary.isSupportedAudio(
                                        produced.name,
                                )
                        ) {
                                dstM4a.delete()
                                val ext = produced.extension.lowercase()
                                        .ifEmpty { "m4a" }
                                val fallback = TrackLibrary.uniqueAudioFile(
                                        audioDir,
                                        title,
                                        ext,
                                )
                                if (!moveFile(produced, fallback)) {
                                        return@withContext ImportResult(
                                                ok = false,
                                                message = "写入曲库目录失败",
                                        )
                                }
                                fallback
                        } else {
                                dstM4a.delete()
                                return@withContext ImportResult(
                                        ok = false,
                                        message = "音频封装或转码失败",
                                )
                        }
                        onProgress(1.0f, "导入完成")
                        ImportResult(
                                ok = true,
                                message = "已导入: $title",
                                audioPath = finalFile.absolutePath,
                        )
                } catch (e: Exception) {
                        val detail = e.message?.lineSequence()
                                ?.map { it.trim() }
                                ?.lastOrNull { it.isNotEmpty() }
                                ?: "未知错误"
                        ImportResult(
                                ok = false,
                                message = "导入失败: $detail",
                        )
                } finally {
                        workDir.deleteRecursively()
                }
        }

        private fun buildDownloadRequest(
                url: String,
                outputTemplate: String,
                cookiesFile: File?,
        ): YoutubeDLRequest {
                val req = YoutubeDLRequest(url)
                req.addOption("--no-playlist")
                req.addOption("--newline")
                req.addOption("--no-colors")
                // 优先直接下载纯音频流（M4A/AAC），无需 FFmpeg 合并视频流
                req.addOption("-f", "ba[ext=m4a]/ba[acodec^=mp4a]/ba/b")
                req.addOption("-o", outputTemplate)
                if (cookiesFile != null && cookiesFile.isFile &&
                        cookiesFile.length() > 0L
                ) {
                        req.addOption("--cookies", cookiesFile.absolutePath)
                }
                req.addOption("--")
                return req
        }

        private fun reportDownloadProgress(
                pct: Float,
                line: String?,
                onProgress: (Float, String) -> Unit,
        ) {
                val raw = line.orEmpty()
                if (raw.contains("[Fixup")) {
                        onProgress(0.86f, "校验音频流")
                        return
                }
                if (pct >= 0f) {
                        val clamped = pct.coerceIn(0f, 100f)
                        val frac = 0.08f + 0.78f * (clamped / 100f)
                        val label = "下载音频 ${"%.1f".format(clamped)}%"
                        onProgress(frac, label)
                }
        }

        private fun findProducedMedia(workDir: File): File? {
                val files = workDir.listFiles()?.filter {
                        it.isFile && it.length() > 0L &&
                                !it.name.endsWith(".part") &&
                                !it.name.endsWith(".ytdl")
                } ?: return null
                return files.firstOrNull {
                        it.extension.equals("m4a", ignoreCase = true)
                } ?: files.firstOrNull {
                        TrackLibrary.isSupportedAudio(it.name)
                } ?: files.maxByOrNull { it.length() }
        }

        private fun moveFile(src: File, dst: File): Boolean {
                if (src.renameTo(dst)) {
                        return true
                }
                return runCatching {
                        src.inputStream().use { ins ->
                                dst.outputStream().use { out ->
                                        ins.copyTo(out)
                                }
                        }
                        src.delete()
                        dst.isFile && dst.length() > 0L
                }.getOrDefault(false)
        }

        private fun resolveShortLink(url: String): String {
                if (!isShortLink(url)) {
                        return url
                }
                var current = url
                repeat(5) {
                        val conn = runCatching {
                                (URL(current).openConnection()
                                        as HttpURLConnection).apply {
                                        instanceFollowRedirects = false
                                        connectTimeout = 10_000
                                        readTimeout = 10_000
                                        setRequestProperty(
                                                "User-Agent",
                                                MOBILE_UA,
                                        )
                                }
                        }.getOrNull() ?: return current
                        try {
                                val code = conn.responseCode
                                if (code !in 300..399) {
                                        return current
                                }
                                val loc = conn.getHeaderField("Location")
                                        ?: return current
                                val nextUrl = URL(URL(current), loc)
                                val proto = nextUrl.protocol.lowercase()
                                if (proto != "http" && proto != "https") {
                                        return current
                                }
                                val nextStr = nextUrl.toString()
                                if (!isSupportedUrl(nextStr)) {
                                        return current
                                }
                                current = nextStr
                        } catch (_: Exception) {
                                return current
                        } finally {
                                conn.disconnect()
                        }
                }
                return current
        }

        companion object {
                private const val MOBILE_UA =
                        "Mozilla/5.0 (Linux; Android 15) AppleWebKit/537.36 " +
                                "(KHTML, like Gecko) Chrome/131.0.0.0 " +
                                "Mobile Safari/537.36"

                private val SUPPORTED_HOSTS = listOf(
                        "bilibili.com",
                        "b23.tv",
                        "douyin.com",
                        "iesdouyin.com",
                        "kuaishou.com",
                        "chenzhongtv.com",
                )

                private fun isUrlChar(c: Char): Boolean {
                        if (c in 'a'..'z' || c in 'A'..'Z' || c in '0'..'9') {
                                return true
                        }
                        return c in "-._~:/?#&=%+@!*;,'"
                }

                private fun hostMatches(host: String, domain: String): Boolean {
                        val low = host.lowercase()
                        if (low == domain) {
                                return true
                        }
                        return low.endsWith(".$domain")
                }

                /**
                 * 判断 URL 主机名是否属于受支持平台。
                 */
                fun isSupportedUrl(url: String): Boolean {
                        val idx = url.indexOf("://")
                        if (idx < 0) {
                                return false
                        }
                        val rest = url.substring(idx + 3)
                        val end = rest.indexOfFirst { it in "/?#:" }
                        val host = if (end < 0) rest else rest.substring(0, end)
                        return SUPPORTED_HOSTS.any { hostMatches(host, it) }
                }

                /**
                 * 从剪贴板或分享文本中提取首个受支持平台的视频链接。
                 */
                fun extractSupportedUrl(text: String?): String? {
                        if (text.isNullOrBlank()) {
                                return null
                        }
                        var pos = 0
                        while (pos < text.length) {
                                val iHttps = text.indexOf("https://", pos)
                                val iHttp = text.indexOf("http://", pos)
                                val start = when {
                                        iHttps >= 0 && iHttp >= 0 ->
                                                minOf(iHttps, iHttp)
                                        iHttps >= 0 -> iHttps
                                        iHttp >= 0 -> iHttp
                                        else -> return null
                                }
                                var end = start
                                while (end < text.length &&
                                        isUrlChar(text[end])
                                ) {
                                        end++
                                }
                                val candidate = text.substring(start, end)
                                if (isSupportedUrl(candidate)) {
                                        return candidate
                                }
                                pos = end.coerceAtLeast(start + 1)
                        }
                        return null
                }

                private fun isShortLink(url: String): Boolean {
                        return url.contains("://b23.tv/") ||
                                url.contains("://v.douyin.com/") ||
                                url.contains("://v.kuaishou.com/")
                }

                /**
                 * 从输出文件名提取曲目标题（去除扩展名与 [BVxxxx] 后缀）。
                 */
                fun extractTrackTitle(fileName: String): String {
                        val dot = fileName.lastIndexOf('.')
                        var stem = if (dot > 0) {
                                fileName.substring(0, dot)
                        } else {
                                fileName
                        }
                        val bracket = stem.lastIndexOf('[')
                        if (bracket > 0 && stem[bracket - 1] == ' ') {
                                stem = stem.substring(0, bracket - 1)
                        }
                        val clean = TrackLibrary.sanitizeFilename(stem)
                        return clean.ifEmpty { "未命名音频" }
                }
        }
}
