/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.importer

import android.content.Context
import com.yausername.youtubedl_android.YoutubeDL
import com.yausername.youtubedl_android.YoutubeDLRequest
import dev.lumigtk.app.data.AudioOptimizer
import dev.lumigtk.app.data.CoverStore
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.data.SafeFileOps
import dev.lumigtk.app.data.TrackLibrary
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.URI
import java.net.URL
import java.util.UUID
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference
import java.util.zip.GZIPInputStream

/**
 * 端侧视频链接导入引擎：
 * - B 站视频采用原生轻量 HTTP API 直连快路径（跳过 Python/yt-dlp 冷启动，
 *   直取纯 DASH AAC 音轨并由 MediaExtractor/MediaMuxer 零重编码毫秒封装）；
 * - 抖音、快手或受限/番剧视频自动无缝回退至提速配置后的内置 yt-dlp；
 * - 支持即时取消导入，取消时的临时残留保留于 cacheDir 供设置页“清理缓存”统一回收。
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
        private val cancelled = AtomicBoolean(false)
        private val activeConn = AtomicReference<HttpURLConnection?>(null)

        /**
         * 视频导入完成结果。
         */
        data class ImportResult(
                val ok: Boolean,
                val message: String,
                val audioPath: String = "",
        )

        /**
         * B 站视频链接解析出的 BV 号与可选分 P 页码（1 起）。
         */
        internal data class BiliVideoRef(
                val bvid: String,
                val page: Int = 1,
        )

        /**
         * B 站 DASH 纯音轨流候选条目。
         */
        internal data class BiliAudioStream(
                val id: Int,
                val bandwidth: Long,
                val urls: List<String>,
        )

        /**
         * 立即取消当前进行中的导入任务（断开直连 HTTP 流并终止 yt-dlp 子进程）。
         */
        fun cancelActive() {
                cancelled.set(true)
                runCatching { activeConn.getAndSet(null)?.disconnect() }
                if (engineReady) {
                        runCatching {
                                YoutubeDL.getInstance()
                                        .destroyProcessById("lumi_import")
                        }
                }
        }

        private fun checkCancelled() {
                if (cancelled.get() || Thread.currentThread().isInterrupted) {
                        throw CancellationException("导入已取消")
                }
        }

        /**
         * 懒加载初始化内置 Python / yt-dlp 运行时（仅在回退链路按需触发）。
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
         * 执行完整导入流程：解析短链 -> B 站直连快路径或 yt-dlp 回退 -> 快速封装/转码 -> 原子落盘曲库。
         * 正常完成自动清理工作目录；用户中途取消时保留 cacheDir 临时目录供“清理缓存”统计与清理。
         */
        suspend fun importUrl(
                rawUrl: String,
                audioDir: File,
                cookiesFile: File?,
                startSec: Double = -1.0,
                endSec: Double = -1.0,
                targetBitrateKbps: Int = 128,
                onProgress: (Float, String) -> Unit,
        ): ImportResult = withContext(Dispatchers.IO) {
                cancelled.set(false)
                val id = UUID.randomUUID().toString().take(8)
                val workDir = File(context.cacheDir, "lumi_imp_$id")
                workDir.mkdirs()
                var keepResidualCache = false
                try {
                        runImportPipeline(
                                rawUrl = rawUrl,
                                audioDir = audioDir,
                                workDir = workDir,
                                cookiesFile = cookiesFile,
                                startSec = startSec,
                                endSec = endSec,
                                targetBitrateKbps = targetBitrateKbps,
                                onProgress = onProgress,
                        )
                } catch (e: CancellationException) {
                        keepResidualCache = true
                        cancelActive()
                        throw e
                } catch (e: Throwable) {
                        if (cancelled.get()) {
                                keepResidualCache = true
                                throw CancellationException("导入已取消")
                        }
                        ImportResult(false, "导入失败: ${extractErrorLine(e)}")
                } finally {
                        activeConn.set(null)
                        if (!keepResidualCache) {
                                workDir.deleteRecursively()
                        }
                }
        }

        private fun runImportPipeline(
                rawUrl: String,
                audioDir: File,
                workDir: File,
                cookiesFile: File?,
                startSec: Double,
                endSec: Double,
                targetBitrateKbps: Int,
                onProgress: (Float, String) -> Unit,
        ): ImportResult {
                checkCancelled()
                onProgress(0.03f, "解析链接")
                if (!isSupportedUrl(rawUrl)) {
                        return ImportResult(false, "不受支持或不安全的视频链接")
                }
                val safeRaw = normalizeToHttps(rawUrl)
                val resolved = resolveShortLink(safeRaw)
                checkCancelled()
                if (!isSupportedUrl(resolved)) {
                        return ImportResult(false, "短链重定向目标不受支持")
                }

                // 1. 优先走 B 站原生 HTTP 直连快路径（跳过 Python/yt-dlp 冷启动）
                val biliRef = parseBilibiliVideoRef(resolved)
                if (biliRef != null) {
                        val fastRes = tryBilibiliFastImport(
                                ref = biliRef,
                                resolvedUrl = resolved,
                                audioDir = audioDir,
                                workDir = workDir,
                                cookiesFile = cookiesFile,
                                startSec = startSec,
                                endSec = endSec,
                                targetBitrateKbps = targetBitrateKbps,
                                onProgress = onProgress,
                        )
                        if (fastRes != null) {
                                return fastRes
                        }
                        checkCancelled()
                }

                // 2. 抖音原生免 Cookies 快路径（iesdouyin _ROUTER_DATA）
                val dyId = parseDouyinVideoId(resolved)
                if (dyId != null) {
                        val fastRes = tryDouyinFastImport(
                                dyId = dyId,
                                resolvedUrl = resolved,
                                audioDir = audioDir,
                                workDir = workDir,
                                startSec = startSec,
                                endSec = endSec,
                                onProgress = onProgress,
                        )
                        if (fastRes != null) {
                                return fastRes
                        }
                        checkCancelled()
                }

                // 3. 快手原生免 Cookies / 免验证码快路径（m.gifshow.com）
                val ksId = parseKuaishouPhotoId(resolved)
                if (ksId != null) {
                        val fastRes = tryKuaishouFastImport(
                                ksId = ksId,
                                resolvedUrl = resolved,
                                audioDir = audioDir,
                                workDir = workDir,
                                startSec = startSec,
                                endSec = endSec,
                                onProgress = onProgress,
                        )
                        if (fastRes != null) {
                                return fastRes
                        }
                        checkCancelled()
                }

                // 4. 回退至提速配置后的内置 yt-dlp（YouTube/TikTok/番剧/特殊受限链接）
                onProgress(0.06f, "初始化解析组件")
                ensureEngineInit()
                checkCancelled()

                onProgress(0.10f, "获取媒体信息")
                val template = File(workDir, "%(title).60s [%(id)s].%(ext)s")
                        .absolutePath
                val req = buildDownloadRequest(resolved, template, cookiesFile)
                var lastErr: Throwable? = null
                for (attempt in 0 until 2) {
                        val res = runCatching {
                                YoutubeDL.getInstance().execute(req, "lumi_import") {
                                        pct, _, line ->
                                        reportDownloadProgress(pct, line, onProgress)
                                }
                        }
                        if (res.isSuccess || findProducedMedia(workDir) != null) {
                                lastErr = null
                                break
                        }
                        checkCancelled()
                        lastErr = res.exceptionOrNull()
                        val msg = lastErr?.message.orEmpty()
                        if (attempt == 0 && msg.contains("403")) {
                                onProgress(0.10f, "节点返回 403，正在重试")
                                continue
                        }
                        break
                }
                if (lastErr != null && findProducedMedia(workDir) == null) {
                        throw lastErr
                }
                checkCancelled()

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
                lyricsManager.setTrackSource(saved.name, resolved)
                attachDownloadedExtras(
                        workDir,
                        saved.name,
                        wantLyrics = startSec <= 0.0,
                )
                onProgress(1.0f, "导入完成")
                return ImportResult(true, "已导入: $title", saved.absolutePath)
        }

        private fun tryBilibiliFastImport(
                ref: BiliVideoRef,
                resolvedUrl: String,
                audioDir: File,
                workDir: File,
                cookiesFile: File?,
                startSec: Double,
                endSec: Double,
                targetBitrateKbps: Int,
                onProgress: (Float, String) -> Unit,
        ): ImportResult? {
                val cookieHeader = loadCookieHeader(cookiesFile, "bilibili.com")
                onProgress(0.08f, "极速解析 B 站音轨")
                val viewUrl = "https://api.bilibili.com/x/web-interface/view" +
                        "?bvid=${ref.bvid}"
                val viewJson = httpGetText(viewUrl, cookieHeader) ?: return null
                checkCancelled()
                val rawTitle = extractJsonString(viewJson, "title")
                        ?.takeIf { it.isNotBlank() } ?: return null
                val picUrl = extractJsonString(viewJson, "pic").orEmpty()
                val cid = extractBiliCid(viewJson, ref.page) ?: return null

                val playUrl = "https://api.bilibili.com/x/player/playurl" +
                        "?bvid=${ref.bvid}&cid=$cid&fnval=16&fnver=0&fourk=1"
                val playJson = httpGetText(playUrl, cookieHeader) ?: return null
                checkCancelled()
                val streams = parseBiliDashAudioStreams(playJson)
                val ordered = orderBiliStreams(streams, targetBitrateKbps)
                if (ordered.isEmpty()) return null

                val m4sFile = File(workDir, "bili_${ref.bvid}.m4s")
                var downloaded = false
                outer@ for (stream in ordered) {
                        for (u in stream.urls) {
                                checkCancelled()
                                if (downloadBinaryStream(
                                                rawUrl = u,
                                                dstFile = m4sFile,
                                                cookieHeader = cookieHeader,
                                                referer = BILI_REFERER,
                                                onProgress = { pct ->
                                                        val frac = 0.14f + 0.72f * pct
                                                        onProgress(
                                                                frac,
                                                                "下载音频 ${"%.1f".format(pct * 100f)}%",
                                                        )
                                                },
                                        ) && isValidMediaFile(m4sFile)
                                ) {
                                        downloaded = true
                                        break@outer
                                }
                                m4sFile.delete()
                        }
                }
                if (!downloaded) {
                        return null
                }
                checkCancelled()

                if (picUrl.isNotBlank()) {
                        val safePic = normalizeToHttps(picUrl)
                        val coverFile = File(workDir, "cover.jpg")
                        runCatching {
                                downloadBinaryStream(
                                        rawUrl = safePic,
                                        dstFile = coverFile,
                                        cookieHeader = null,
                                        referer = BILI_REFERER,
                                        maxBytes = 8L * 1024L * 1024L,
                                        onProgress = null,
                                )
                        }
                }
                checkCancelled()

                var biliSubJson: String? = null
                if (startSec <= 0.0) {
                        val subUrl = extractFirstBiliSubUrl(viewJson) ?: run {
                                val p2 = httpGetText(
                                        "https://api.bilibili.com/x/player/v2" +
                                                "?bvid=${ref.bvid}&cid=$cid",
                                        cookieHeader,
                                )
                                p2?.let(::extractFirstBiliSubUrl)
                        }
                        if (!subUrl.isNullOrBlank()) {
                                biliSubJson = httpGetText(subUrl, null)
                        }
                }
                checkCancelled()

                onProgress(0.90f, "快速封装 M4A")
                val cleanTitle = TrackLibrary.sanitizeFilename(rawTitle)
                        .ifEmpty { ref.bvid }
                val saved = commitImportedAudio(
                        produced = m4sFile,
                        audioDir = audioDir,
                        workDir = workDir,
                        title = cleanTitle,
                        startSec = startSec,
                        endSec = endSec,
                ) ?: return null
                lyricsManager.setTrackSource(saved.name, resolvedUrl)
                attachDownloadedExtras(
                        workDir,
                        saved.name,
                        wantLyrics = startSec <= 0.0,
                )
                if (!biliSubJson.isNullOrBlank()) {
                        lyricsManager.convertBiliJsonToLrc(
                                biliSubJson,
                                saved.name,
                                overwrite = false,
                        )
                }
                onProgress(1.0f, "导入完成")
                return ImportResult(true, "已导入: $cleanTitle", saved.absolutePath)
        }

        private fun tryDouyinFastImport(
                dyId: String,
                resolvedUrl: String,
                audioDir: File,
                workDir: File,
                startSec: Double,
                endSec: Double,
                onProgress: (Float, String) -> Unit,
        ): ImportResult? {
                onProgress(0.08f, "解析抖音视频流")
                val pageUrl = "https://www.iesdouyin.com/share/video/$dyId/"
                val html = httpGetText(
                        pageUrl,
                        cookieHeader = null,
                        userAgent = IOS_MOBILE_UA,
                        referer = DY_REFERER,
                        maxBytes = 4 * 1024 * 1024,
                ) ?: return null
                checkCancelled()
                val rdPos = html.indexOf("_ROUTER_DATA")
                if (rdPos < 0) return null
                val objStart = html.indexOf('{', rdPos)
                val objEnd = if (objStart >= 0) {
                        findMatchingBracket(html, objStart, '{', '}')
                } else {
                        -1
                }
                if (objEnd <= objStart) return null
                val slice = html.substring(objStart, objEnd + 1)
                val paPos = slice.indexOf("\"play_addr\"")
                if (paPos < 0) return null
                val mediaUrls = extractStringArray(slice.substring(paPos), "url_list")
                        .asSequence()
                        .filter { it.isNotBlank() }
                        .map { normalizeToHttps(it.replace("/playwm/", "/play/")) }
                        .distinct()
                        .toList()
                if (mediaUrls.isEmpty()) return null
                val desc = extractJsonString(slice, "desc").orEmpty()
                        .substringBefore(" #").trim()
                val covPos = slice.indexOf("\"cover\"")
                val picUrl = if (covPos >= 0) {
                        extractStringArray(slice.substring(covPos), "url_list")
                                .firstOrNull().orEmpty()
                } else {
                        ""
                }

                val mp4File = File(workDir, "dy_$dyId.mp4")
                var downloaded = false
                for (mediaUrl in mediaUrls) {
                        checkCancelled()
                        if (downloadBinaryStream(
                                        rawUrl = mediaUrl,
                                        dstFile = mp4File,
                                        cookieHeader = null,
                                        referer = DY_REFERER,
                                        userAgent = IOS_MOBILE_UA,
                                        onProgress = { pct ->
                                                val frac = 0.14f + 0.72f * pct
                                                onProgress(
                                                        frac,
                                                        "下载音频 ${"%.1f".format(pct * 100f)}%",
                                                )
                                        },
                                ) && isValidMediaFile(mp4File)
                        ) {
                                downloaded = true
                                break
                        }
                        mp4File.delete()
                }
                if (!downloaded) {
                        return null
                }
                checkCancelled()
                if (picUrl.isNotBlank()) {
                        val coverFile = File(workDir, "cover.jpg")
                        runCatching {
                                downloadBinaryStream(
                                        rawUrl = normalizeToHttps(picUrl),
                                        dstFile = coverFile,
                                        cookieHeader = null,
                                        referer = DY_REFERER,
                                        userAgent = IOS_MOBILE_UA,
                                        maxBytes = 8L * 1024L * 1024L,
                                        onProgress = null,
                                )
                        }
                }
                checkCancelled()
                onProgress(0.90f, "快速封装 M4A")
                val cleanTitle = TrackLibrary.sanitizeFilename(desc)
                        .ifEmpty { "抖音_$dyId" }
                val saved = commitImportedAudio(
                        produced = mp4File,
                        audioDir = audioDir,
                        workDir = workDir,
                        title = cleanTitle,
                        startSec = startSec,
                        endSec = endSec,
                ) ?: return null
                lyricsManager.setTrackSource(saved.name, resolvedUrl)
                attachDownloadedExtras(workDir, saved.name, wantLyrics = false)
                onProgress(1.0f, "导入完成")
                return ImportResult(true, "已导入: $cleanTitle", saved.absolutePath)
        }

        private fun tryKuaishouFastImport(
                ksId: String,
                resolvedUrl: String,
                audioDir: File,
                workDir: File,
                startSec: Double,
                endSec: Double,
                onProgress: (Float, String) -> Unit,
        ): ImportResult? {
                onProgress(0.08f, "解析快手视频流")
                val pageUrl = "https://m.gifshow.com/fw/photo/$ksId"
                val html = httpGetText(
                        pageUrl,
                        cookieHeader = null,
                        userAgent = IOS_MOBILE_UA,
                        referer = KS_REFERER,
                        maxBytes = 4 * 1024 * 1024,
                ) ?: return null
                checkCancelled()
                val mediaUrls = ArrayList<String>()
                val mvPos = html.indexOf("\"mainMvUrls\"")
                if (mvPos >= 0) {
                        val arrStart = html.indexOf('[', mvPos)
                        val arrEnd = if (arrStart >= 0) {
                                findMatchingBracket(html, arrStart, '[', ']')
                        } else {
                                -1
                        }
                        if (arrEnd > arrStart) {
                                var p = arrStart + 1
                                while (p < arrEnd && mediaUrls.size < 6) {
                                        val objStart = html.indexOf('{', p)
                                        if (objStart < 0 || objStart >= arrEnd) break
                                        val objEnd = findMatchingBracket(
                                                html, objStart, '{', '}',
                                        )
                                        if (objEnd <= objStart || objEnd > arrEnd) break
                                        val u = extractJsonString(
                                                html.substring(objStart, objEnd + 1),
                                                "url",
                                        )
                                        if (!u.isNullOrBlank()) {
                                                val norm = normalizeToHttps(u)
                                                if (norm !in mediaUrls) mediaUrls.add(norm)
                                        }
                                        p = objEnd + 1
                                }
                        }
                }
                extractJsonString(html, "photoUrl")?.takeIf { it.isNotBlank() }?.let {
                        val norm = normalizeToHttps(it)
                        if (norm !in mediaUrls) mediaUrls.add(norm)
                }
                if (mediaUrls.isEmpty()) return null
                val caption = extractJsonString(html, "caption").orEmpty()
                        .substringBefore(" #").trim()
                val covPos = html.indexOf("\"coverUrls\"")
                val picUrl = if (covPos >= 0) {
                        val arrStart = html.indexOf('[', covPos)
                        val arrEnd = if (arrStart >= 0) {
                                findMatchingBracket(html, arrStart, '[', ']')
                        } else {
                                -1
                        }
                        if (arrEnd > arrStart) {
                                extractJsonString(
                                        html.substring(arrStart, arrEnd + 1),
                                        "url",
                                ).orEmpty()
                        } else {
                                ""
                        }
                } else {
                        ""
                }

                val mp4File = File(workDir, "ks_$ksId.mp4")
                var downloaded = false
                for (mediaUrl in mediaUrls) {
                        checkCancelled()
                        if (downloadBinaryStream(
                                        rawUrl = mediaUrl,
                                        dstFile = mp4File,
                                        cookieHeader = null,
                                        referer = KS_REFERER,
                                        userAgent = IOS_MOBILE_UA,
                                        onProgress = { pct ->
                                                val frac = 0.14f + 0.72f * pct
                                                onProgress(
                                                        frac,
                                                        "下载音频 ${"%.1f".format(pct * 100f)}%",
                                                )
                                        },
                                ) && isValidMediaFile(mp4File)
                        ) {
                                downloaded = true
                                break
                        }
                        mp4File.delete()
                }
                if (!downloaded) {
                        return null
                }
                checkCancelled()
                if (picUrl.isNotBlank()) {
                        val coverFile = File(workDir, "cover.jpg")
                        runCatching {
                                downloadBinaryStream(
                                        rawUrl = normalizeToHttps(picUrl),
                                        dstFile = coverFile,
                                        cookieHeader = null,
                                        referer = KS_REFERER,
                                        userAgent = IOS_MOBILE_UA,
                                        maxBytes = 8L * 1024L * 1024L,
                                        onProgress = null,
                                )
                        }
                }
                checkCancelled()
                onProgress(0.90f, "快速封装 M4A")
                val cleanTitle = TrackLibrary.sanitizeFilename(caption)
                        .ifEmpty { "快手_$ksId" }
                val saved = commitImportedAudio(
                        produced = mp4File,
                        audioDir = audioDir,
                        workDir = workDir,
                        title = cleanTitle,
                        startSec = startSec,
                        endSec = endSec,
                ) ?: return null
                lyricsManager.setTrackSource(saved.name, resolvedUrl)
                attachDownloadedExtras(workDir, saved.name, wantLyrics = false)
                onProgress(1.0f, "导入完成")
                return ImportResult(true, "已导入: $cleanTitle", saved.absolutePath)
        }

        private fun httpGetText(
                urlStr: String,
                cookieHeader: String?,
                userAgent: String = DESKTOP_UA,
                referer: String = BILI_REFERER,
                maxBytes: Int = MAX_JSON_BYTES,
        ): String? {
                var current = normalizeToHttps(urlStr)
                repeat(4) {
                        var conn: HttpURLConnection? = null
                        try {
                                checkCancelled()
                                val uri = URI(current)
                                val host = uri.host.orEmpty()
                                if (uri.scheme?.lowercase() != "https" ||
                                        uri.rawUserInfo != null ||
                                        !isPublicHost(host)
                                ) {
                                        return null
                                }
                                conn = (URL(current).openConnection() as HttpURLConnection)
                                        .apply {
                                                instanceFollowRedirects = false
                                                connectTimeout = 8_000
                                                readTimeout = 10_000
                                                setRequestProperty("User-Agent", userAgent)
                                                setRequestProperty("Referer", referer)
                                                setRequestProperty("Accept-Encoding", "gzip")
                                                if (!cookieHeader.isNullOrBlank() &&
                                                        hostMatches(host.lowercase(), "bilibili.com")
                                                ) {
                                                        setRequestProperty("Cookie", cookieHeader)
                                                }
                                        }
                                activeConn.set(conn)
                                val code = conn.responseCode
                                if (code in 300..399) {
                                        val loc = conn.getHeaderField("Location")
                                                ?: return null
                                        current = normalizeToHttps(
                                                URL(URL(current), loc).toString(),
                                        )
                                        return@repeat
                                }
                                if (code != HttpURLConnection.HTTP_OK) {
                                        return null
                                }
                                val rawStream = conn.inputStream
                                val stream = if (conn.contentEncoding
                                                .equals("gzip", ignoreCase = true)
                                ) {
                                        GZIPInputStream(rawStream)
                                } else {
                                        rawStream
                                }
                                return stream.use { ins ->
                                        val baos = ByteArrayOutputStream()
                                        val buf = ByteArray(8192)
                                        var total = 0
                                        while (true) {
                                                checkCancelled()
                                                val n = ins.read(buf)
                                                if (n < 0) {
                                                        break
                                                }
                                                total += n
                                                if (total > maxBytes) {
                                                        return@use null
                                                }
                                                baos.write(buf, 0, n)
                                        }
                                        baos.toString(Charsets.UTF_8.name())
                                }
                        } catch (e: CancellationException) {
                                throw e
                        } catch (_: Exception) {
                                return null
                        } finally {
                                activeConn.compareAndSet(conn, null)
                                runCatching { conn?.disconnect() }
                        }
                }
                return null
        }

        private fun downloadBinaryStream(
                rawUrl: String,
                dstFile: File,
                cookieHeader: String?,
                referer: String,
                userAgent: String = DESKTOP_UA,
                maxBytes: Long = 200L * 1024L * 1024L,
                onProgress: ((Float) -> Unit)?,
        ): Boolean {
                var current = normalizeToHttps(rawUrl)
                repeat(5) {
                        checkCancelled()
                        var conn: HttpURLConnection? = null
                        try {
                                val uri = URI(current)
                                val scheme = uri.scheme?.lowercase()
                                val host = uri.host.orEmpty()
                                if (scheme != "https" || uri.rawUserInfo != null ||
                                        !isPublicHost(host)
                                ) {
                                        return false
                                }
                                conn = (URL(current).openConnection() as HttpURLConnection)
                                        .apply {
                                                instanceFollowRedirects = false
                                                connectTimeout = 10_000
                                                readTimeout = 15_000
                                                setRequestProperty(
                                                        "User-Agent",
                                                        userAgent,
                                                )
                                                setRequestProperty("Referer", referer)
                                                if (!cookieHeader.isNullOrBlank() &&
                                                        hostMatches(host.lowercase(), "bilibili.com")
                                                ) {
                                                        setRequestProperty(
                                                                "Cookie",
                                                                cookieHeader,
                                                        )
                                                }
                                        }
                                activeConn.set(conn)
                                val code = conn.responseCode
                                if (code in 300..399) {
                                        val loc = conn.getHeaderField("Location")
                                                ?: return false
                                        current = normalizeToHttps(
                                                URL(URL(current), loc).toString(),
                                        )
                                        return@repeat
                                }
                                if (code !in 200..206) {
                                        return false
                                }
                                val totalLen = conn.contentLengthLong
                                var copied = 0L
                                var lastReportMs = 0L
                                BufferedInputStream(conn.inputStream, 32768).use { ins ->
                                        FileOutputStream(dstFile).use { out ->
                                                val buf = ByteArray(32768)
                                                while (true) {
                                                        checkCancelled()
                                                        val n = ins.read(buf)
                                                        if (n < 0) {
                                                                break
                                                        }
                                                        copied += n
                                                        if (copied > maxBytes) {
                                                                return false
                                                        }
                                                        out.write(buf, 0, n)
                                                        if (onProgress != null &&
                                                                totalLen > 0L
                                                        ) {
                                                                val now = System.currentTimeMillis()
                                                                if (now - lastReportMs >= 80L) {
                                                                        lastReportMs = now
                                                                        onProgress(
                                                                                (copied.toFloat() / totalLen.toFloat())
                                                                                        .coerceIn(0f, 1f),
                                                                        )
                                                                }
                                                        }
                                                }
                                        }
                                }
                                onProgress?.invoke(1f)
                                return copied >= 1024L
                        } catch (e: CancellationException) {
                                throw e
                        } catch (_: Exception) {
                                return false
                        } finally {
                                activeConn.compareAndSet(conn, null)
                                runCatching { conn?.disconnect() }
                        }
                }
                return false
        }

        private fun attachDownloadedExtras(
                workDir: File,
                trackFileName: String,
                wantLyrics: Boolean = true,
        ) {
                val files = workDir.listFiles()?.filter {
                        it.isFile && it.length() > 0L &&
                                SafeFileOps.isWithinDir(workDir, it)
                } ?: return
                val thumb = files.firstOrNull { f ->
                        f.extension.lowercase() in setOf("jpg", "jpeg", "png", "webp")
                }
                if (thumb != null) {
                        coverStore.setAutoCover(trackFileName, thumb)
                }
                if (wantLyrics) {
                        val sub = files.firstOrNull { f ->
                                f.extension.lowercase() in setOf("srt", "vtt")
                        }
                        if (sub != null) {
                                lyricsManager.convertSrtToLrc(sub, trackFileName)
                        }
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
                        )
                ) {
                        checkCancelled()
                        if (moveFile(tmpM4a, dstM4a)) {
                                optimizer.markOptimized(dstM4a)
                                return dstM4a
                        }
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
                val frac = 0.12f + 0.74f * (clamped / 100f)
                onProgress(frac, "下载音频 ${"%.1f".format(clamped)}%")
        }

        private fun findProducedMedia(workDir: File): File? {
                val files = workDir.listFiles()?.filter {
                        val ext = it.extension.lowercase()
                        it.isFile && it.length() > 0L &&
                                SafeFileOps.isWithinDir(workDir, it) &&
                                !it.name.endsWith(".part") &&
                                !it.name.endsWith(".ytdl") &&
                                ext !in setOf(
                                        "jpg", "jpeg", "png", "webp",
                                        "srt", "vtt", "lrc", "json",
                                )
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
                        checkCancelled()
                        val next = resolveSingleHop(current) ?: return current
                        current = next
                }
                return current
        }

        private fun resolveSingleHop(current: String): String? {
                val conn = openNoRedirectConn(current) ?: return null
                activeConn.set(conn)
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
                        activeConn.compareAndSet(conn, null)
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
                        c.connectTimeout = 8_000
                        c.readTimeout = 8_000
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
                        val b = addr.address
                        val isIpv4Special = b.size == 4 && (
                                (b[0].toInt() and 0xFF) == 0 ||
                                        ((b[0].toInt() and 0xFF) == 100 &&
                                                (b[1].toInt() and 0xC0) == 64)
                                )
                        val isIpv6Ula = b.size == 16 &&
                                (b[0].toInt() and 0xFE) == 0xFC
                        addr.isAnyLocalAddress ||
                                addr.isLoopbackAddress ||
                                addr.isLinkLocalAddress ||
                                addr.isSiteLocalAddress ||
                                addr.isMulticastAddress ||
                                isIpv4Special ||
                                isIpv6Ula
                }
        }

        companion object {
                private const val MAX_JSON_BYTES = 2 * 1024 * 1024
                private const val BILI_REFERER = "https://www.bilibili.com/"
                private const val DY_REFERER = "https://www.iesdouyin.com/"
                private const val KS_REFERER = "https://m.gifshow.com/"
                private const val DESKTOP_UA =
                        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 " +
                                "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
                private const val MOBILE_UA =
                        "Mozilla/5.0 (Linux; Android 15) AppleWebKit/537.36 " +
                                "(KHTML, like Gecko) Chrome/131.0.0.0 " +
                                "Mobile Safari/537.36"
                private const val IOS_MOBILE_UA =
                        "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) " +
                                "AppleWebKit/605.1.15 (KHTML, like Gecko) " +
                                "Version/17.0 Mobile/15E148 Safari/604.1"

                private val BVID_REGEX = Regex("""/video/(BV[0-9A-Za-z]{10})\b""")
                private val PAGE_REGEX = Regex("""[?&]p=(\d+)""")
                private val DOUYIN_ID_REGEX = Regex(
                        """(?:/video/|/note/|modal_id=)(\d{10,30})""",
                )
                private val KUAISHOU_ID_REGEX = Regex(
                        """(?:/short-video/|/fw/photo/|photoId=)([0-9A-Za-z_-]{6,60})""",
                )

                internal fun parseDouyinVideoId(url: String): String? {
                        val uri = runCatching { URI(url) }.getOrNull() ?: return null
                        val host = uri.host?.lowercase() ?: return null
                        if (!hostMatches(host, "douyin.com") &&
                                !hostMatches(host, "iesdouyin.com")
                        ) {
                                return null
                        }
                        return DOUYIN_ID_REGEX.find(url)?.groupValues?.get(1)
                }

                internal fun parseKuaishouPhotoId(url: String): String? {
                        val uri = runCatching { URI(url) }.getOrNull() ?: return null
                        val host = uri.host?.lowercase() ?: return null
                        if (!hostMatches(host, "kuaishou.com") &&
                                !hostMatches(host, "gifshow.com") &&
                                !hostMatches(host, "chenzhongtech.com") &&
                                !hostMatches(host, "chenzhongtv.com") &&
                                !hostMatches(host, "kwai.com")
                        ) {
                                return null
                        }
                        return KUAISHOU_ID_REGEX.find(url)?.groupValues?.get(1)
                }

                internal fun extractFirstBiliSubUrl(json: String): String? {
                        val key = json.indexOf("\"subtitles\"")
                                .takeIf { it >= 0 }
                                ?: json.indexOf("\"subtitle\"")
                        if (key < 0) return null
                        val arrStart = json.indexOf('[', key)
                        val arrEnd = if (arrStart >= 0) {
                                findMatchingBracket(json, arrStart, '[', ']')
                        } else {
                                -1
                        }
                        if (arrEnd <= arrStart) return null
                        var pos = arrStart + 1
                        while (pos < arrEnd) {
                                val objStart = json.indexOf('{', pos)
                                if (objStart < 0 || objStart >= arrEnd) break
                                val objEnd = findMatchingBracket(json, objStart, '{', '}')
                                if (objEnd <= objStart || objEnd > arrEnd) break
                                val slice = json.substring(objStart, objEnd + 1)
                                val surl = extractJsonString(slice, "subtitle_url")
                                if (!surl.isNullOrBlank()) {
                                        return normalizeToHttps(surl)
                                }
                                pos = objEnd + 1
                        }
                        return null
                }

                /**
                 * 从 B 站视频链接中提取 BV 号与分 P 页码（仅匹配普通视频 /video/BV...）。
                 */
                internal fun parseBilibiliVideoRef(url: String): BiliVideoRef? {
                        val uri = runCatching { URI(url) }.getOrNull() ?: return null
                        val host = uri.host?.lowercase() ?: return null
                        if (!hostMatches(host, "bilibili.com")) {
                                return null
                        }
                        val m = BVID_REGEX.find(uri.rawPath.orEmpty()) ?: return null
                        val bvid = m.groupValues[1]
                        val p = PAGE_REGEX.find(url)?.groupValues?.get(1)
                                ?.toIntOrNull()?.coerceAtLeast(1) ?: 1
                        return BiliVideoRef(bvid, p)
                }

                /**
                 * 从 Netscape 格式 cookies.txt 仅提取匹配目标域名的 Cookie 头，防凭据外泄。
                 */
                internal fun loadCookieHeader(
                        cookiesFile: File?,
                        targetDomain: String,
                ): String? {
                        if (cookiesFile == null || !cookiesFile.isFile ||
                                cookiesFile.length() == 0L ||
                                cookiesFile.length() > 512L * 1024L
                        ) {
                                return null
                        }
                        val pairs = ArrayList<String>()
                        runCatching {
                                cookiesFile.forEachLine(Charsets.UTF_8) { raw ->
                                        val line = raw.trim()
                                        if (line.isEmpty() || line.startsWith("#")) {
                                                return@forEachLine
                                        }
                                        val cols = line.split('\t')
                                        if (cols.size < 7) {
                                                return@forEachLine
                                        }
                                        val dom = cols[0].trimStart('.').lowercase()
                                        val name = cols[5].trim()
                                        val value = cols[6].trim()
                                        if (name.isNotEmpty() &&
                                                !name.contains('\r') &&
                                                !name.contains('\n') &&
                                                !value.contains('\r') &&
                                                !value.contains('\n') &&
                                                hostMatches(dom, targetDomain)
                                        ) {
                                                pairs.add("$name=$value")
                                        }
                                }
                        }
                        return if (pairs.isEmpty()) null else pairs.joinToString("; ")
                }

                /**
                 * 轻量零依赖 JSON 字符串值提取（兼容 JVM 单测与 Android 运行时）。
                 */
                internal fun extractJsonString(
                        json: String,
                        key: String,
                        fromIndex: Int = 0,
                ): String? {
                        val needle = "\"$key\""
                        var pos = fromIndex
                        while (pos < json.length) {
                                val hit = json.indexOf(needle, pos)
                                if (hit < 0) {
                                        return null
                                }
                                var i = hit + needle.length
                                while (i < json.length && json[i].isWhitespace()) {
                                        i++
                                }
                                if (i >= json.length || json[i] != ':') {
                                        pos = hit + needle.length
                                        continue
                                }
                                i++
                                while (i < json.length && json[i].isWhitespace()) {
                                        i++
                                }
                                if (i >= json.length || json[i] != '"') {
                                        pos = i
                                        continue
                                }
                                return decodeJsonStringAt(json, i)?.first
                        }
                        return null
                }

                private fun decodeJsonStringAt(
                        json: String,
                        quotePos: Int,
                ): Pair<String, Int>? {
                        if (quotePos >= json.length || json[quotePos] != '"') {
                                return null
                        }
                        val sb = StringBuilder()
                        var i = quotePos + 1
                        while (i < json.length) {
                                val c = json[i++]
                                if (c == '"') {
                                        return sb.toString() to i
                                }
                                if (c != '\\') {
                                        sb.append(c)
                                        continue
                                }
                                if (i >= json.length) {
                                        return null
                                }
                                when (val esc = json[i++]) {
                                        '"', '\\', '/' -> sb.append(esc)
                                        'b' -> sb.append('\b')
                                        'f' -> sb.append('\u000C')
                                        'n' -> sb.append('\n')
                                        'r' -> sb.append('\r')
                                        't' -> sb.append('\t')
                                        'u' -> {
                                                if (i + 4 <= json.length) {
                                                        val cp = json.substring(i, i + 4)
                                                                .toIntOrNull(16)
                                                        if (cp != null) {
                                                                sb.append(cp.toChar())
                                                        }
                                                        i += 4
                                                }
                                        }
                                        else -> sb.append(esc)
                                }
                        }
                        return null
                }

                internal fun extractJsonLong(
                        json: String,
                        key: String,
                        fromIndex: Int = 0,
                ): Long? {
                        val needle = "\"$key\""
                        var pos = fromIndex
                        while (pos < json.length) {
                                val hit = json.indexOf(needle, pos)
                                if (hit < 0) {
                                        return null
                                }
                                var i = hit + needle.length
                                while (i < json.length && json[i].isWhitespace()) {
                                        i++
                                }
                                if (i >= json.length || json[i] != ':') {
                                        pos = hit + needle.length
                                        continue
                                }
                                i++
                                while (i < json.length && json[i].isWhitespace()) {
                                        i++
                                }
                                val start = i
                                if (i < json.length && json[i] == '-') {
                                        i++
                                }
                                while (i < json.length && json[i] in '0'..'9') {
                                        i++
                                }
                                if (i > start) {
                                        return json.substring(start, i).toLongOrNull()
                                }
                                pos = i
                        }
                        return null
                }

                internal fun extractBiliCid(viewJson: String, page: Int): Long? {
                        if (page > 1) {
                                val pagesPos = viewJson.indexOf("\"pages\"")
                                val arrStart = if (pagesPos >= 0) {
                                        viewJson.indexOf('[', pagesPos)
                                } else {
                                        -1
                                }
                                val arrEnd = if (arrStart >= 0) {
                                        findMatchingBracket(viewJson, arrStart, '[', ']')
                                } else {
                                        -1
                                }
                                if (arrEnd > arrStart) {
                                        var pos = arrStart + 1
                                        while (pos < arrEnd) {
                                                val objStart = viewJson.indexOf('{', pos)
                                                if (objStart < 0 || objStart >= arrEnd) {
                                                        break
                                                }
                                                val objEnd = findMatchingBracket(
                                                        viewJson, objStart, '{', '}',
                                                )
                                                if (objEnd <= objStart || objEnd > arrEnd) {
                                                        break
                                                }
                                                val slice = viewJson.substring(
                                                        objStart,
                                                        objEnd + 1,
                                                )
                                                val pNum = extractJsonLong(slice, "page")
                                                if (pNum == page.toLong()) {
                                                        val cid = extractJsonLong(slice, "cid")
                                                        if (cid != null && cid > 0L) {
                                                                return cid
                                                        }
                                                }
                                                pos = objEnd + 1
                                        }
                                }
                        }
                        return extractJsonLong(viewJson, "cid")?.takeIf { it > 0L }
                }

                internal fun parseBiliDashAudioStreams(
                        playJson: String,
                ): List<BiliAudioStream> {
                        val dashPos = playJson.indexOf("\"dash\"")
                        if (dashPos < 0) {
                                return emptyList()
                        }
                        val audioKey = playJson.indexOf("\"audio\"", dashPos)
                        if (audioKey < 0) {
                                return emptyList()
                        }
                        val arrStart = playJson.indexOf('[', audioKey)
                        if (arrStart < 0) {
                                return emptyList()
                        }
                        val arrEnd = findMatchingBracket(playJson, arrStart, '[', ']')
                        if (arrEnd <= arrStart) {
                                return emptyList()
                        }
                        val result = ArrayList<BiliAudioStream>()
                        var pos = arrStart + 1
                        while (pos < arrEnd) {
                                val objStart = playJson.indexOf('{', pos)
                                if (objStart < 0 || objStart >= arrEnd) {
                                        break
                                }
                                val objEnd = findMatchingBracket(
                                        playJson,
                                        objStart,
                                        '{',
                                        '}',
                                )
                                if (objEnd <= objStart || objEnd > arrEnd) {
                                        break
                                }
                                val slice = playJson.substring(objStart, objEnd + 1)
                                val id = extractJsonLong(slice, "id")?.toInt() ?: 0
                                val bw = extractJsonLong(slice, "bandwidth") ?: 0L
                                val urls = ArrayList<String>()
                                val base = extractJsonString(slice, "baseUrl")
                                        ?: extractJsonString(slice, "base_url")
                                if (!base.isNullOrBlank()) {
                                        urls.add(base)
                                }
                                extractStringArray(slice, "backupUrl").forEach {
                                        if (it.isNotBlank()) urls.add(it)
                                }
                                extractStringArray(slice, "backup_url").forEach {
                                        if (it.isNotBlank()) urls.add(it)
                                }
                                if (urls.isNotEmpty()) {
                                        val dedup = urls.distinct()
                                        val prioritized = dedup.filterNot(::isPcdnUrl) +
                                                dedup.filter(::isPcdnUrl)
                                        result.add(BiliAudioStream(id, bw, prioritized))
                                }
                                pos = objEnd + 1
                        }
                        return result
                }

                internal fun isPcdnUrl(url: String): Boolean {
                        val host = runCatching { URI(normalizeToHttps(url)).host?.lowercase() }
                                .getOrNull() ?: return false
                        return hostMatches(host, "mcdn.bilivideo.cn") ||
                                hostMatches(host, "mcdn.bilivideo.com") ||
                                hostMatches(host, "szbdyd.com")
                }

                /**
                 * 校验已下载媒体文件的最小体积与容器魔数，拒绝 302 HTML 跳转页及 JSON/XML 错误正文。
                 */
                internal fun isValidMediaFile(file: File): Boolean {
                        if (!file.isFile || file.length() < 1024L) {
                                return false
                        }
                        val hdr = ByteArray(32)
                        val n = runCatching {
                                file.inputStream().use { it.read(hdr) }
                        }.getOrDefault(0)
                        if (n < 12) {
                                return false
                        }
                        var i = if (n >= 3 &&
                                (hdr[0].toInt() and 0xFF) == 0xEF &&
                                (hdr[1].toInt() and 0xFF) == 0xBB &&
                                (hdr[2].toInt() and 0xFF) == 0xBF
                        ) 3 else 0
                        while (i < n && hdr[i].toInt().toChar() in charArrayOf(' ', '\t', '\r', '\n')) {
                                i++
                        }
                        if (i < n && hdr[i].toInt().toChar() in charArrayOf('<', '{', '[')) {
                                return false
                        }
                        val box = String(hdr, 4, 4, Charsets.ISO_8859_1)
                        if (box in setOf("ftyp", "styp", "moov", "moof", "mdat", "free", "sidx")) {
                                return true
                        }
                        val b0 = hdr[0].toInt() and 0xFF
                        val b1 = hdr[1].toInt() and 0xFF
                        val b2 = hdr[2].toInt() and 0xFF
                        val b3 = hdr[3].toInt() and 0xFF
                        if (b0 == 0x1A && b1 == 0x45 && b2 == 0xDF && b3 == 0xA3) {
                                return true
                        }
                        val head4 = String(hdr, 0, 4, Charsets.ISO_8859_1)
                        if (head4 in setOf("OggS", "fLaC", "RIFF", "FLV\u0001") ||
                                head4.startsWith("ID3")
                        ) {
                                return true
                        }
                        return b0 == 0xFF && (b1 and 0xE0) == 0xE0
                }

                internal fun orderBiliStreams(
                        streams: List<BiliAudioStream>,
                        targetBitrateKbps: Int,
                ): List<BiliAudioStream> {
                        val best = pickBestBiliStream(streams, targetBitrateKbps)
                                ?: return emptyList()
                        return listOf(best) + streams.filter { it !== best }
                }

                internal fun pickBestBiliStream(
                        streams: List<BiliAudioStream>,
                        targetBitrateKbps: Int,
                ): BiliAudioStream? {
                        if (streams.isEmpty()) {
                                return null
                        }
                        val maxPreferredBps = (targetBitrateKbps.toLong() * 1000L) +
                                56_000L
                        val withinBudget = streams.filter {
                                it.bandwidth in 1L..maxPreferredBps
                        }
                        return withinBudget.maxByOrNull { it.bandwidth }
                                ?: streams.minByOrNull {
                                        if (it.bandwidth > 0L) it.bandwidth
                                        else Long.MAX_VALUE
                                }
                }

                private fun extractStringArray(
                        json: String,
                        key: String,
                ): List<String> {
                        val hit = json.indexOf("\"$key\"")
                        if (hit < 0) {
                                return emptyList()
                        }
                        val arrStart = json.indexOf('[', hit + key.length + 2)
                        if (arrStart < 0) {
                                return emptyList()
                        }
                        val arrEnd = findMatchingBracket(json, arrStart, '[', ']')
                        if (arrEnd <= arrStart) {
                                return emptyList()
                        }
                        val out = ArrayList<String>()
                        var i = arrStart + 1
                        while (i < arrEnd) {
                                val q = json.indexOf('"', i)
                                if (q < 0 || q >= arrEnd) {
                                        break
                                }
                                val dec = decodeJsonStringAt(json, q) ?: break
                                out.add(dec.first)
                                i = dec.second
                        }
                        return out
                }

                internal fun findMatchingBracket(
                        s: String,
                        openPos: Int,
                        openCh: Char,
                        closeCh: Char,
                ): Int {
                        var depth = 0
                        var inStr = false
                        var i = openPos
                        while (i < s.length) {
                                val c = s[i]
                                if (inStr) {
                                        if (c == '\\') {
                                                i += 2
                                                continue
                                        }
                                        if (c == '"') {
                                                inStr = false
                                        }
                                } else {
                                        if (c == '"') {
                                                inStr = true
                                        } else if (c == openCh) {
                                                depth++
                                        } else if (c == closeCh) {
                                                depth--
                                                if (depth == 0) {
                                                        return i
                                                }
                                        }
                                }
                                i++
                        }
                        return -1
                }

                internal fun buildDownloadRequest(
                        url: String,
                        outputTemplate: String,
                        cookiesFile: File?,
                ): YoutubeDLRequest {
                        val req = YoutubeDLRequest(url)
                        req.addOption("--no-playlist")
                        req.addOption("--newline")
                        req.addOption("--no-colors")
                        req.addOption("--no-warnings")
                        req.addOption("--no-check-formats")
                        req.addOption("--concurrent-fragments", "4")
                        req.addOption("--extractor-retries", "1")
                        req.addOption("--fragment-retries", "2")
                        req.addOption("--socket-timeout", "15")
                        // 优先直接下载纯音频流（M4A/AAC），同步抓取封面与平台官方字幕
                        req.addOption("-f", "ba[ext=m4a]/ba[acodec^=mp4a]/ba/b")
                        req.addOption("--write-thumbnail")
                        req.addOption("--write-subs")
                        req.addOption("--sub-langs", "zh-Hans,zh-CN,zh,ja,en,ko")
                        req.addOption("--sub-format", "vtt/srt/best")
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

                private val SUPPORTED_HOSTS = listOf(
                        "bilibili.com",
                        "b23.tv",
                        "douyin.com",
                        "iesdouyin.com",
                        "kuaishou.com",
                        "chenzhongtv.com",
                        "chenzhongtech.com",
                        "gifshow.com",
                        "kwai.com",
                        "youtube.com",
                        "youtu.be",
                        "tiktok.com",
                )

                private fun isUrlChar(c: Char): Boolean {
                        if (c in 'a'..'z' || c in 'A'..'Z' || c in '0'..'9') {
                                return true
                        }
                        return c in "-._~:/?#&=%+@!*;,'"
                }

                private fun hostMatches(host: String, domain: String): Boolean {
                        val low = host.trimEnd('.').lowercase()
                        return low == domain || low.endsWith(".$domain")
                }

                /**
                 * 将受支持平台的 http 或协议相对链接自动升级为 https，防止明文传输泄露会话凭据。
                 */
                internal fun normalizeToHttps(url: String): String {
                        return when {
                                url.startsWith("//") -> "https:$url"
                                url.startsWith("http://", ignoreCase = true) ->
                                        "https://" + url.substring(7)
                                else -> url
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

                /**
                 * 从粘贴文本中提取全部去重后的受支持平台视频链接（最多 30 条）。
                 */
                fun extractAllSupportedUrls(text: String?): List<String> {
                        if (text.isNullOrBlank()) return emptyList()
                        val out = ArrayList<String>()
                        val seen = HashSet<String>()
                        var pos = 0
                        while (pos < text.length && out.size < 30) {
                                val start = findHttpStart(text, pos)
                                if (start < 0) break
                                var end = start
                                while (end < text.length && isUrlChar(text[end])) end++
                                val cand = text.substring(start, end)
                                if (isSupportedUrl(cand)) {
                                        val norm = normalizeToHttps(cand)
                                        if (seen.add(norm.lowercase())) out.add(norm)
                                }
                                pos = end.coerceAtLeast(start + 1)
                        }
                        return out
                }

                /**
                 * 对 B 站多 P 视频通过官方 pagelist API 展开所有分 P 链接（最多 30 集）。
                 */
                fun expandBiliMultiPartUrls(url: String): List<String> {
                        if (!isSupportedUrl(url) || url.contains("?p=") || url.contains("&p=")) {
                                return emptyList()
                        }
                        val m = Regex("BV1[0-9A-Za-z]{9}").find(url) ?: return emptyList()
                        val bvid = m.value
                        return runCatching {
                                val api = java.net.URL(
                                        "https://api.bilibili.com/x/player/pagelist?bvid=$bvid",
                                )
                                val conn = (api.openConnection() as java.net.HttpURLConnection).apply {
                                        instanceFollowRedirects = false
                                        connectTimeout = 6000
                                        readTimeout = 8000
                                        setRequestProperty(
                                                "User-Agent",
                                                "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/131.0.0.0",
                                        )
                                }
                                try {
                                        if (conn.responseCode != 200) return emptyList()
                                        val body = conn.inputStream.use {
                                                dev.lumigtk.app.data.SafeFileOps.readTextBounded(
                                                        it, 256 * 1024L,
                                                )
                                        }.orEmpty()
                                        val data = org.json.JSONObject(body).optJSONArray("data")
                                                ?: return emptyList()
                                        if (data.length() <= 1) return emptyList()
                                        val n = minOf(data.length(), 30)
                                        List(n) { i ->
                                                "https://www.bilibili.com/video/$bvid?p=${i + 1}"
                                        }
                                } finally {
                                        conn.disconnect()
                                }
                        }.getOrDefault(emptyList())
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
                                host == "v.kuaishou.com" ||
                                host == "vm.tiktok.com" ||
                                host == "vt.tiktok.com"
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
