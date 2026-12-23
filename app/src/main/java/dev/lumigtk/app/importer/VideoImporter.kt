/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.importer

import android.content.Context
import com.yausername.youtubedl_android.YoutubeDL
import com.yausername.youtubedl_android.YoutubeDLRequest
import dev.lumigtk.app.data.AudioOptimizer
import dev.lumigtk.app.data.CoverStore
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.data.TrackLibrary
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.URI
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
        private val coverStore: CoverStore = CoverStore(context),
        private val lyricsManager: LyricsManager = LyricsManager(context),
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
        suspend fun updateEngine(): Result<String> = withContext(Dispatchers.IO) {
                runCatching {
                        ensureEngineInit()
                        val status = YoutubeDL.getInstance().updateYoutubeDL(
                                context,
                                YoutubeDL.UpdateChannel.STABLE,
                        )
                        formatUpdateStatus(status)
                }
        }

        private fun formatUpdateStatus(
                status: YoutubeDL.UpdateStatus?,
        ): String {
                return when (status) {
                        YoutubeDL.UpdateStatus.DONE -> "yt-dlp 已更新至最新版本"
                        YoutubeDL.UpdateStatus.ALREADY_UP_TO_DATE ->
                                "yt-dlp 已经是最新版本"
                        else -> "yt-dlp 更新完成"
                }
        }

        /**
         * 执行完整导入流程：解析短链 -> 下载音频/封面/可选字幕 -> 裁剪并转码紧凑 M4A -> 原子落盘曲库。
         */
        suspend fun importUrl(
                rawUrl: String,
                audioDir: File,
                cookiesFile: File?,
                startSec: Double = -1.0,
                endSec: Double = -1.0,
                onProgress: (Float, String) -> Unit,
        ): ImportResult = withContext(Dispatchers.IO) {
                val id = UUID.randomUUID().toString().take(8)
                val workDir = File(context.cacheDir, "lumi_imp_$id")
                workDir.mkdirs()
                try {
                        runImportPipeline(
                                rawUrl = rawUrl,
                                audioDir = audioDir,
                                workDir = workDir,
                                cookiesFile = cookiesFile,
                                startSec = startSec,
                                endSec = endSec,
                                onProgress = onProgress,
                        )
                } catch (e: CancellationException) {
                        throw e
                } catch (e: Throwable) {
                        ImportResult(false, "导入失败: ${extractErrorLine(e)}")
                } finally {
                        workDir.deleteRecursively()
                }
        }

        private fun runImportPipeline(
                rawUrl: String,
                audioDir: File,
                workDir: File,
                cookiesFile: File?,
                startSec: Double,
                endSec: Double,
                onProgress: (Float, String) -> Unit,
        ): ImportResult {
                onProgress(0.02f, "初始化导入组件")
                ensureEngineInit()

                onProgress(0.05f, "解析链接")
                if (!isSupportedUrl(rawUrl)) {
                        return ImportResult(false, "不受支持或不安全的视频链接")
                }
                val safeRaw = normalizeToHttps(rawUrl)
                val resolved = resolveShortLink(safeRaw)
                if (!isSupportedUrl(resolved)) {
                        return ImportResult(false, "短链重定向目标不受支持")
                }

                onProgress(0.08f, "获取媒体信息")
                val template = File(workDir, "%(title).60s [%(id)s].%(ext)s")
                        .absolutePath
                val req = buildDownloadRequest(resolved, template, cookiesFile)
                runCatching {
                        YoutubeDL.getInstance().execute(req, "lumi_import") {
                                pct, _, line ->
                                reportDownloadProgress(pct, line, onProgress)
                        }
                }.onFailure { err ->
                        // 若已下载到音频但仅因字幕获取报错，仍继续提交音频
                        if (findProducedMedia(workDir) == null) {
                                throw err
                        }
                }

                onProgress(0.88f, "优化音频体积")
                val produced = findProducedMedia(workDir)
                        ?: return ImportResult(false, "下载完成，但未找到生成的媒体文件")
                val title = extractTrackTitle(produced.name)
                val saved = commitImportedAudio(
                        produced = produced,
                        audioDir = audioDir,
                        workDir = workDir,
                        title = title,
                        startSec = startSec,
                        endSec = endSec,
                ) ?: return ImportResult(false, "音频封装或写入曲库失败")
                attachDownloadedExtras(workDir, saved.name)
                onProgress(1.0f, "导入完成")
                return ImportResult(true, "已导入: $title", saved.absolutePath)
        }

        private fun attachDownloadedExtras(workDir: File, trackFileName: String) {
                val files = workDir.listFiles()?.filter { it.isFile && it.length() > 0L }
                        ?: return
                val thumb = files.firstOrNull { f ->
                        f.extension.lowercase() in setOf("jpg", "jpeg", "png", "webp")
                }
                if (thumb != null) {
                        coverStore.setAutoCover(trackFileName, thumb)
                }
                val sub = files.firstOrNull { f ->
                        f.extension.lowercase() in setOf("srt", "vtt")
                }
                if (sub != null) {
                        lyricsManager.convertSrtToLrc(sub, trackFileName)
                }
        }

        private fun commitImportedAudio(
                produced: File,
                audioDir: File,
                workDir: File,
                title: String,
                startSec: Double,
                endSec: Double,
        ): File? {
                audioDir.mkdirs()
                val dstM4a = TrackLibrary.uniqueAudioFile(audioDir, title, "m4a")
                val tmpM4a = File(workDir, "opt_out.m4a")
                if (optimizer.optimizeSourceToM4a(
                                srcFile = produced,
                                dstM4a = tmpM4a,
                                startSec = startSec,
                                endSec = endSec,
                        ) && moveFile(tmpM4a, dstM4a)
                ) {
                        optimizer.markOptimized(dstM4a)
                        return dstM4a
                }
                tmpM4a.delete()
                dstM4a.delete()
                if (!TrackLibrary.isSupportedAudio(produced.name)) {
                        return null
                }
                val ext = produced.extension.lowercase().ifEmpty { "m4a" }
                val fallback = TrackLibrary.uniqueAudioFile(audioDir, title, ext)
                return if (moveFile(produced, fallback)) fallback else null
        }

        private fun extractErrorLine(e: Throwable): String {
                return e.message?.lineSequence()
                        ?.map { it.trim() }
                        ?.lastOrNull { it.isNotEmpty() }
                        ?: e.javaClass.simpleName
        }

        private fun reportDownloadProgress(
                pct: Float,
                line: String?,
                onProgress: (Float, String) -> Unit,
        ) {
                if (line.orEmpty().contains("[Fixup")) {
                        onProgress(0.86f, "校验音频流")
                        return
                }
                if (pct < 0f) {
                        return
                }
                val clamped = pct.coerceIn(0f, 100f)
                val frac = 0.08f + 0.78f * (clamped / 100f)
                onProgress(frac, "下载音频 ${"%.1f".format(clamped)}%")
        }

        private fun findProducedMedia(workDir: File): File? {
                val files = workDir.listFiles()?.filter {
                        val ext = it.extension.lowercase()
                        it.isFile && it.length() > 0L &&
                                !it.name.endsWith(".part") &&
                                !it.name.endsWith(".ytdl") &&
                                ext !in setOf("jpg", "jpeg", "png", "webp", "srt", "vtt", "lrc", "json")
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
                                dst.outputStream().use { out -> ins.copyTo(out) }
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
                        val next = resolveSingleHop(current) ?: return current
                        current = next
                }
                return current
        }

        private fun resolveSingleHop(current: String): String? {
                val conn = openNoRedirectConn(current) ?: return null
                try {
                        if (conn.responseCode !in 300..399) {
                                return null
                        }
                        val loc = conn.getHeaderField("Location") ?: return null
                        val nextUrl = URL(URL(current), loc)
                        val nextRaw = normalizeToHttps(nextUrl.toString())
                        if (!isSupportedUrl(nextRaw)) {
                                return null
                        }
                        val host = runCatching { URI(nextRaw).host }
                                .getOrNull().orEmpty()
                        return if (isPublicHost(host)) nextRaw else null
                } catch (_: Exception) {
                        return null
                } finally {
                        conn.disconnect()
                }
        }

        private fun openNoRedirectConn(url: String): HttpURLConnection? {
                return runCatching {
                        val safeUrl = normalizeToHttps(url)
                        val host = URI(safeUrl).host.orEmpty()
                        if (!isSupportedUrl(safeUrl) || !isPublicHost(host)) {
                                return null
                        }
                        val c = URL(safeUrl).openConnection() as HttpURLConnection
                        c.instanceFollowRedirects = false
                        c.connectTimeout = 10_000
                        c.readTimeout = 10_000
                        c.setRequestProperty("User-Agent", MOBILE_UA)
                        c
                }.getOrNull()
        }

        private fun isPublicHost(host: String): Boolean {
                if (host.isBlank()) {
                        return false
                }
                val addrs = runCatching { InetAddress.getAllByName(host) }
                        .getOrNull() ?: return false
                if (addrs.isEmpty()) {
                        return false
                }
                return addrs.none { addr ->
                        addr.isAnyLocalAddress ||
                                addr.isLoopbackAddress ||
                                addr.isLinkLocalAddress ||
                                addr.isSiteLocalAddress ||
                                addr.isMulticastAddress
                }
        }

        companion object {
                internal fun buildDownloadRequest(
                        url: String,
                        outputTemplate: String,
                        cookiesFile: File?,
                ): YoutubeDLRequest {
                        val req = YoutubeDLRequest(url)
                        req.addOption("--no-playlist")
                        req.addOption("--newline")
                        req.addOption("--no-colors")
                        // 优先直接下载纯音频流（M4A/AAC），同步抓取视频封面与可选字幕
                        req.addOption("-f", "ba[ext=m4a]/ba[acodec^=mp4a]/ba/b")
                        req.addOption("--write-thumbnail")
                        req.addOption("--write-subs")
                        req.addOption("--write-auto-subs")
                        req.addOption("--sub-langs", "zh-Hans,zh-CN,zh,ja,en")
                        req.addOption("--sub-format", "srt/vtt/best")
                        req.addOption("-o", outputTemplate)
                        if (cookiesFile != null && cookiesFile.isFile &&
                                cookiesFile.length() > 0L
                        ) {
                                req.addOption("--cookies", cookiesFile.absolutePath)
                        }
                        // 将 "--" 放入 customCommandList，确保位于 YoutubeDL.execute()
                        // 自动追加参数之后、目标 URL 之前，防止 /data/app/... 被误判为 URL
                        req.addCommands(listOf("--"))
                        return req
                }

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
                        return low == domain || low.endsWith(".$domain")
                }

                /**
                 * 将受支持平台的 http 链接自动升级为 https，防止明文传输泄露会话凭据。
                 */
                internal fun normalizeToHttps(url: String): String {
                        return if (url.startsWith("http://", ignoreCase = true)) {
                                "https://" + url.substring(7)
                        } else {
                                url
                        }
                }

                /**
                 * 严格解析 URI 并校验协议、无 userInfo 与合法受支持主机名，防 SSRF / 权威欺骗。
                 */
                fun isSupportedUrl(url: String): Boolean {
                        if (url.isBlank() || url.length > 2048) {
                                return false
                        }
                        if (url.any { it.code < 0x20 || it == '\\' || it.isWhitespace() }) {
                                return false
                        }
                        val uri = runCatching { URI(url) }.getOrNull() ?: return false
                        val scheme = uri.scheme?.lowercase() ?: return false
                        if (scheme != "http" && scheme != "https") {
                                return false
                        }
                        if (uri.rawUserInfo != null) {
                                return false
                        }
                        val host = uri.host?.lowercase() ?: return false
                        return SUPPORTED_HOSTS.any { hostMatches(host, it) }
                }

                /**
                 * 从剪贴板或分享文本中提取首个受支持平台的视频链接（自动升级为 https）。
                 */
                fun extractSupportedUrl(text: String?): String? {
                        if (text.isNullOrBlank()) {
                                return null
                        }
                        var pos = 0
                        while (pos < text.length) {
                                val start = findHttpStart(text, pos)
                                if (start < 0) {
                                        return null
                                }
                                var end = start
                                while (end < text.length && isUrlChar(text[end])) {
                                        end++
                                }
                                val candidate = text.substring(start, end)
                                if (isSupportedUrl(candidate)) {
                                        return normalizeToHttps(candidate)
                                }
                                pos = end.coerceAtLeast(start + 1)
                        }
                        return null
                }

                private fun findHttpStart(text: String, from: Int): Int {
                        val iHttps = text.indexOf("https://", from)
                        val iHttp = text.indexOf("http://", from)
                        return when {
                                iHttps >= 0 && iHttp >= 0 -> minOf(iHttps, iHttp)
                                iHttps >= 0 -> iHttps
                                iHttp >= 0 -> iHttp
                                else -> -1
                        }
                }

                private fun isShortLink(url: String): Boolean {
                        val host = runCatching { URI(url).host?.lowercase() }
                                .getOrNull() ?: return false
                        return host == "b23.tv" ||
                                host == "v.douyin.com" ||
                                host == "v.kuaishou.com"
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
