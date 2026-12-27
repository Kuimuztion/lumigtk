/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.io.InputStream
import java.io.OutputStream
import java.io.RandomAccessFile
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer
import java.util.Collections
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference

data class UpdateCheckResult(
        val ok: Boolean,
        val hasUpdate: Boolean,
        val currentVersion: String,
        val latestVersion: String,
        val releaseTitle: String = "",
        val publishedDate: String = "",
        val summary: String,
        val releaseNotes: String = "",
        val downloadUrl: String = UPDATE_SITE_URL,
        val assetName: String = "",
        val assetUrl: String = "",
        val assetSha256: String = "",
        val assetSizeBytes: Long = 0L,
) {
        val canAutoUpdate: Boolean
                get() = ok && hasUpdate &&
                        assetUrl.startsWith(UPDATE_DL_PREFIX) &&
                        assetName.endsWith(".apk", ignoreCase = true) &&
                        assetSha256.length == 64

        companion object {
                const val UPDATE_SITE_URL = "https://lumigtk.mikutrive.us.ci/#download"
                const val UPDATE_DL_PREFIX = "https://lumigtk.mikutrive.us.ci/downloads/"
        }
}

/**
 * 跨端 .lumibak 迁移备份（与 Windows / Linux 字节级互通）
 * 与官方服务器更新检测、完整说明解析及 APK 自动下载安全校验引擎。
 */
class BackupAndUpdateManager(
        private val context: Context,
        private val library: TrackLibrary,
        private val coverStore: CoverStore,
        private val lyricsManager: LyricsManager,
) {
        private val activeConns = Collections.synchronizedList(ArrayList<HttpURLConnection>())

        fun cancelActiveDownload() {
                val snap = synchronized(activeConns) { activeConns.toList() }
                snap.forEach { conn -> runCatching { conn.disconnect() } }
        }

        private fun playlistsDir(): File =
                File(context.filesDir, "playlists").apply { mkdirs() }

        fun exportToUri(dstUri: Uri, includeAudio: Boolean): Result<Int> {
                return runCatching {
                        context.contentResolver.openOutputStream(dstUri)?.use { os ->
                                exportToStream(os, includeAudio)
                        } ?: throw IllegalStateException("无法打开导出文件流")
                }
        }

        fun importFromUri(srcUri: Uri): Result<Int> {
                return runCatching {
                        context.contentResolver.openInputStream(srcUri)?.use { ins ->
                                importFromStream(ins)
                        } ?: throw IllegalStateException("无法读取备份文件流")
                }
        }

        fun exportToStream(os: OutputStream, includeAudio: Boolean): Int {
                val entries = ArrayList<Pair<String, File>>()
                val metaNames = listOf(
                        "tags.tsv", "stats.tsv", "replaygain.tsv",
                        "playlists.json", "favorites.json", "home_covers.json",
                        "track_sources.json",
                )
                for (mn in metaNames) {
                        val f = File(context.filesDir, mn)
                        if (f.isFile && f.length() <= MAX_ENTRY_BYTES) {
                                entries.add("meta/$mn" to f)
                        }
                }
                collectDir(entries, coverStore.coversDir(), "covers", false)
                collectDir(entries, playlistsDir(), "playlists", false)
                collectDir(entries, lyricsManager.lyricsDir(), "lyrics", false)
                if (includeAudio) {
                        collectDir(entries, library.audioDir(), "audio", true)
                }

                val dos = DataOutputStream(BufferedOutputStream(os, 65536))
                dos.write(BAK_MAGIC)
                dos.writeInt(entries.size)
                val buf = ByteArray(65536)
                for ((rel, file) in entries) {
                        val pb = rel.toByteArray(Charsets.UTF_8)
                        dos.writeShort(pb.size)
                        dos.write(pb)
                        val sz = file.length()
                        dos.writeLong(sz)
                        var rem = sz
                        file.inputStream().use { fis ->
                                while (rem > 0L) {
                                        val want = minOf(rem, buf.size.toLong()).toInt()
                                        val n = fis.read(buf, 0, want)
                                        if (n < 0) break
                                        if (n == 0) continue
                                        dos.write(buf, 0, n)
                                        rem -= n.toLong()
                                }
                        }
                        if (rem != 0L) {
                                throw IllegalStateException("导出期间源文件发生变化，请重试")
                        }
                }
                dos.write(BAK_EOF)
                dos.flush()
                return entries.size
        }

        fun importFromStream(ins: InputStream): Int {
                val dis = DataInputStream(BufferedInputStream(ins, 65536))
                val magic = ByteArray(8)
                dis.readFully(magic)
                if (!magic.contentEquals(BAK_MAGIC)) {
                        throw IllegalArgumentException("无效的 .lumibak 备份文件")
                }
                val count = dis.readInt()
                if (count < 0 || count > MAX_ENTRIES) {
                        throw IllegalArgumentException("备份文件条目数量异常")
                }
                val buf = ByteArray(65536)
                var restored = 0
                var totalBytes = 0L
                for (i in 0 until count) {
                        val plen = dis.readUnsignedShort()
                        if (plen == 0 || plen > 512) {
                                throw IllegalArgumentException("备份路径字段损坏")
                        }
                        val pb = ByteArray(plen)
                        dis.readFully(pb)
                        val rel = String(pb, Charsets.UTF_8)
                        val dlen = dis.readLong()
                        if (dlen < 0L || dlen > MAX_ENTRY_BYTES ||
                                totalBytes + dlen > MAX_TOTAL_BYTES
                        ) {
                                throw IllegalArgumentException("备份文件体积超出安全上限")
                        }
                        totalBytes += dlen
                        val dst = resolveRestoreTarget(rel)
                        val tmp = dst?.let { File(it.parentFile, "${it.name}.bak_tmp") }
                        var rem = dlen
                        if (dst != null && tmp != null) {
                                dst.parentFile?.mkdirs()
                                try {
                                        tmp.outputStream().use { fos ->
                                                while (rem > 0L) {
                                                        val want = minOf(rem, buf.size.toLong()).toInt()
                                                        dis.readFully(buf, 0, want)
                                                        fos.write(buf, 0, want)
                                                        rem -= want.toLong()
                                                }
                                        }
                                        val isImg = rel.startsWith("covers/") ||
                                                rel.startsWith("playlists/")
                                        if (isImg && !SafeFileOps.isSafeImageFile(tmp)) {
                                                tmp.delete()
                                        } else {
                                                if (!tmp.renameTo(dst)) {
                                                        tmp.copyTo(dst, overwrite = true)
                                                        tmp.delete()
                                                }
                                                restored++
                                        }
                                } catch (t: Throwable) {
                                        tmp.delete()
                                        throw t
                                }
                        } else if (rel == "meta/favorites.tsv" || rel == "meta/playlists.tsv") {
                                // 兼容桌面端导出的 TSV 收藏与歌单，实现真正三端 .lumibak 互通
                                if (dlen <= 2L * 1024L * 1024L) {
                                        val raw = ByteArray(dlen.toInt())
                                        dis.readFully(raw)
                                        val text = String(raw, Charsets.UTF_8)
                                        if (importDesktopTsvMeta(rel, text)) restored++
                                } else {
                                        while (rem > 0L) {
                                                val want = minOf(rem, buf.size.toLong()).toInt()
                                                dis.readFully(buf, 0, want)
                                                rem -= want.toLong()
                                        }
                                }
                        } else {
                                while (rem > 0L) {
                                        val want = minOf(rem, buf.size.toLong()).toInt()
                                        dis.readFully(buf, 0, want)
                                        rem -= want.toLong()
                                }
                        }
                }
                dis.readFully(magic)
                if (!magic.contentEquals(BAK_EOF)) {
                        throw IllegalArgumentException("备份尾部校验失败")
                }
                return restored
        }

        private fun importDesktopTsvMeta(rel: String, text: String): Boolean {
                val pStore = PlaylistStore(context)
                return if (rel == "meta/favorites.tsv") {
                        var cur = pStore.loadFavorites()
                        var changed = false
                        text.lineSequence().forEach { line ->
                                val s = line.trim()
                                if (s.isNotEmpty() && !s.startsWith("#") &&
                                        SafeFileOps.isSafeBaseName(s) && s !in cur
                                ) {
                                        val (next, added) = pStore.toggleFavorite(cur, s)
                                        cur = next
                                        if (added) changed = true
                                }
                        }
                        changed
                } else {
                        var changed = false
                        text.lineSequence().forEach { line ->
                                val s = line.trim()
                                if (s.isEmpty() || s.startsWith("#")) return@forEach
                                val cols = s.split('\t')
                                if (cols.size >= 2 && cols[1].isNotBlank()) {
                                        val name = cols[1].trim()
                                        val tracks = if (cols.size >= 4 && cols[3].isNotBlank()) {
                                                cols[3].split('|').map { it.trim() }
                                                        .filter { SafeFileOps.isSafeBaseName(it) }
                                        } else {
                                                emptyList()
                                        }
                                        val existing = pStore.loadPlaylists()
                                        val match = existing.firstOrNull { it.name == name }
                                        if (match == null) {
                                                val (plList, created) = pStore.createPlaylist(
                                                        existing, name,
                                                )
                                                if (created != null && tracks.isNotEmpty()) {
                                                        pStore.addTracksToPlaylist(
                                                                plList, created.id, tracks,
                                                        )
                                                }
                                                changed = true
                                        } else if (tracks.isNotEmpty()) {
                                                pStore.addTracksToPlaylist(
                                                        existing, match.id, tracks,
                                                )
                                                changed = true
                                        }
                                }
                        }
                        changed
                }
        }

        private fun collectDir(
                out: MutableList<Pair<String, File>>,
                dir: File,
                prefix: String,
                audioOnly: Boolean,
        ) {
                dir.listFiles()?.forEach { f ->
                        if (out.size >= MAX_ENTRIES) return@forEach
                        if (!f.isFile || !SafeFileOps.isSafeBaseName(f.name)) return@forEach
                        if (f.name.contains(".tmp") || f.length() > MAX_ENTRY_BYTES) return@forEach
                        if (audioOnly && !TrackLibrary.isSupportedAudio(f.name)) return@forEach
                        out.add("$prefix/${f.name}" to f)
                }
        }

        internal fun resolveRestoreTarget(rel: String): File? {
                if (rel.isEmpty() || rel.contains('\\') || rel.contains("..")) return null
                val slash = rel.indexOf('/')
                if (slash <= 0 || rel.indexOf('/', slash + 1) >= 0) return null
                val cat = rel.substring(0, slash)
                val name = rel.substring(slash + 1)
                if (!SafeFileOps.isSafeBaseName(name)) return null
                return when (cat) {
                        "meta" -> if (name in ALLOWED_META) {
                                SafeFileOps.safeChildFile(context.filesDir, name)
                        } else {
                                null
                        }
                        "covers" -> if (SafeFileOps.isAllowedImageExt(name)) {
                                SafeFileOps.safeChildFile(coverStore.coversDir(), name)
                        } else {
                                null
                        }
                        "playlists" -> if (SafeFileOps.isAllowedImageExt(name)) {
                                SafeFileOps.safeChildFile(playlistsDir(), name)
                        } else {
                                null
                        }
                        "lyrics" -> if (SafeFileOps.isAllowedLrcExt(name)) {
                                SafeFileOps.safeChildFile(lyricsManager.lyricsDir(), name)
                        } else {
                                null
                        }
                        "audio" -> if (TrackLibrary.isSupportedAudio(name)) {
                                SafeFileOps.safeChildFile(library.audioDir(), name)
                        } else {
                                null
                        }
                        else -> null
                }
        }

        private fun fetchOfficialJson(url: String, maxBytes: Long = 512L * 1024L): String? {
                val conn = runCatching {
                        (URL(url).openConnection() as HttpURLConnection).apply {
                                instanceFollowRedirects = false
                                connectTimeout = 8000
                                readTimeout = 12000
                                requestMethod = "GET"
                        }
                }.getOrNull() ?: return null
                return try {
                        if (conn.responseCode != 200) return null
                        conn.inputStream.use { SafeFileOps.readTextBounded(it, maxBytes) }
                } catch (_: Throwable) {
                        null
                } finally {
                        activeConns.remove(conn)
                        conn.disconnect()
                }
        }

        fun checkOfficialUpdate(currentVersion: String): UpdateCheckResult {
                val cur = if (currentVersion.startsWith("v", true)) currentVersion else "v$currentVersion"
                /* 优先单次请求极速边缘接口（1 次 TLS 握手返回版本、APK 校验与更新说明） */
                fetchOfficialJson(UPDATE_FAST_URL)?.let { fastBody ->
                        runCatching {
                                val root = JSONObject(fastBody)
                                val latest = root.optString("version", "")
                                if (latest.isNotEmpty()) {
                                        val newer = isVersionNewer(latest, cur)
                                        if (!newer) {
                                                return UpdateCheckResult(
                                                        ok = true,
                                                        hasUpdate = false,
                                                        currentVersion = cur,
                                                        latestVersion = latest,
                                                        summary = "当前已是最新版本 $cur（官方线上 $latest）。",
                                                )
                                        }
                                        var assetName = ""
                                        var assetUrl = ""
                                        var assetSha = ""
                                        var assetSize = 0L
                                        root.optJSONObject("asset")?.let { aObj ->
                                                val nm = aObj.optString("name", "")
                                                val sha = aObj.optString("sha256", "")
                                                val edge = aObj.optString("edgeUrl", "")
                                                val sz = aObj.optLong("size", 0L)
                                                if (SafeFileOps.isSafeBaseName(nm) &&
                                                        nm.endsWith(".apk", ignoreCase = true) &&
                                                        isValidSha256Hex(sha) &&
                                                        edge.startsWith("/downloads/")
                                                ) {
                                                        assetName = nm
                                                        assetSha = sha.uppercase()
                                                        assetUrl = "https://lumigtk.mikutrive.us.ci$edge"
                                                        assetSize = sz
                                                }
                                        }
                                        var relTitle = "LumiGTK $latest"
                                        var relPub = ""
                                        var relNotes = ""
                                        root.optJSONObject("release")?.let { rel ->
                                                val nm = rel.optString("name", "")
                                                if (nm.isNotEmpty()) relTitle = nm
                                                relPub = rel.optString("publishedAt", "").take(10)
                                                relNotes = formatMarkdownNotes(rel.optString("body", ""))
                                        }
                                        if (relNotes.isEmpty()) {
                                                relNotes = "暂无详细更新说明，可前往官方服务器查看完整发布记录。"
                                        }
                                        return UpdateCheckResult(
                                                ok = true,
                                                hasUpdate = true,
                                                currentVersion = cur,
                                                latestVersion = latest,
                                                releaseTitle = relTitle,
                                                publishedDate = relPub,
                                                summary = "发现新版本 $latest（当前 $cur），点击下方按钮可自动下载校验并安装更新。",
                                                releaseNotes = relNotes,
                                                assetName = assetName,
                                                assetUrl = assetUrl,
                                                assetSha256 = assetSha,
                                                assetSizeBytes = assetSize,
                                        )
                                }
                        }
                }

                val ovBody = fetchOfficialJson(UPDATE_API_URL)
                        ?: return UpdateCheckResult(
                                ok = false,
                                hasUpdate = false,
                                currentVersion = cur,
                                latestVersion = cur,
                                summary = "无法连接官方服务器，请检查网络后重试。",
                        )
                return try {
                        val root = JSONObject(ovBody)
                        val arr = root.optJSONArray("branches")
                        var latest = ""
                        if (arr != null) {
                                for (i in 0 until arr.length()) {
                                        val b = arr.optJSONObject(i) ?: continue
                                        if (b.optString("id") == "android") {
                                                latest = b.optString("version")
                                                break
                                        }
                                }
                        }
                        if (latest.isEmpty()) {
                                return UpdateCheckResult(
                                        ok = false, hasUpdate = false,
                                        currentVersion = cur, latestVersion = cur,
                                        summary = "未能解析线上 Android 版本号",
                                )
                        }
                        val newer = isVersionNewer(latest, cur)
                        if (!newer) {
                                return UpdateCheckResult(
                                        ok = true,
                                        hasUpdate = false,
                                        currentVersion = cur,
                                        latestVersion = latest,
                                        summary = "当前已是最新版本 $cur（官方线上 $latest）。",
                                )
                        }
                        var assetName = ""
                        var assetUrl = ""
                        var assetSha = ""
                        var assetSize = 0L
                        fetchOfficialJson(UPDATE_DL_META_URL)?.let { dlStr ->
                                runCatching {
                                        val dlRoot = JSONObject(dlStr)
                                        val aObj = dlRoot.optJSONObject("latestByPlatform")
                                                ?.optJSONObject("android")
                                        if (aObj != null) {
                                                val nm = aObj.optString("name", "")
                                                val sha = aObj.optString("sha256", "")
                                                val edge = aObj.optString("edgeUrl", "")
                                                val sz = aObj.optLong("size", 0L)
                                                if (SafeFileOps.isSafeBaseName(nm) &&
                                                        nm.endsWith(".apk", ignoreCase = true) &&
                                                        isValidSha256Hex(sha) &&
                                                        edge.startsWith("/downloads/")
                                                ) {
                                                        assetName = nm
                                                        assetSha = sha.uppercase()
                                                        assetUrl = "https://lumigtk.mikutrive.us.ci$edge"
                                                        assetSize = sz
                                                }
                                        }
                                }
                        }

                        var relTitle = "LumiGTK $latest"
                        var relPub = ""
                        var relNotes = ""
                        val relStr = fetchOfficialJson(UPDATE_RELEASES_FALL, 1024L * 1024L)
                                ?: fetchOfficialJson(UPDATE_RELEASES_URL, 1024L * 1024L)
                        if (!relStr.isNullOrEmpty()) {
                                runCatching {
                                        val rRoot = JSONObject(relStr)
                                        val rArr = rRoot.optJSONArray("releases")
                                        var target: JSONObject? = null
                                        if (rArr != null && rArr.length() > 0) {
                                                for (i in 0 until rArr.length()) {
                                                        val item = rArr.optJSONObject(i) ?: continue
                                                        if (item.optString("tag").equals(latest, ignoreCase = true)) {
                                                                target = item
                                                                break
                                                        }
                                                }
                                                if (target == null) {
                                                        target = rArr.optJSONObject(0)
                                                }
                                        }
                                        if (target != null) {
                                                val nm = target.optString("name", "")
                                                if (nm.isNotEmpty()) relTitle = nm
                                                relPub = target.optString("published", "")
                                                        .ifEmpty { target.optString("publishedAt", "") }
                                                        .take(10)
                                                relNotes = formatMarkdownNotes(
                                                        target.optString("body", ""),
                                                )
                                        }
                                }
                        }
                        if (relNotes.isEmpty()) {
                                relNotes = "暂无详细更新说明，可前往官方服务器查看完整发布记录。"
                        }

                        UpdateCheckResult(
                                ok = true,
                                hasUpdate = true,
                                currentVersion = cur,
                                latestVersion = latest,
                                releaseTitle = relTitle,
                                publishedDate = relPub,
                                summary = "发现新版本 $latest（当前 $cur），点击下方按钮可自动下载校验并安装更新。",
                                releaseNotes = relNotes,
                                assetName = assetName,
                                assetUrl = assetUrl,
                                assetSha256 = assetSha,
                                assetSizeBytes = assetSize,
                        )
                } catch (_: Throwable) {
                        UpdateCheckResult(
                                ok = false, hasUpdate = false,
                                currentVersion = cur, latestVersion = cur,
                                summary = "连接官方服务器失败，请检查网络后重试。",
                        )
                }
        }

        /**
         * 从官方服务器直链下载 APK，并强制验证：
         * 1) HTTPS 官方域直链（禁止重定向与非官方源）；
         * 2) 字节数 + ZIP/APK 魔数 + 完整 64 位 SHA-256 常量时间比对；
         * 3) PackageManager 校验包名与当前应用完全一致且不降级。
         */
        fun downloadAndVerifyApk(
                info: UpdateCheckResult,
                onProgress: (downloaded: Long, total: Long, status: String) -> Unit,
                isCancelled: () -> Boolean,
        ): Result<File> {
                if (!info.canAutoUpdate ||
                        !SafeFileOps.isSafeBaseName(info.assetName) ||
                        !isValidSha256Hex(info.assetSha256)
                ) {
                        return Result.failure(IllegalArgumentException("更新包校验元数据不完整，请改用网页下载"))
                }
                val updDir = File(context.cacheDir, "updates").apply { mkdirs() }
                // 清理旧版本残留安装包，防止长期占用存储
                updDir.listFiles()?.forEach { old ->
                        if (old.isFile) runCatching { old.delete() }
                }
                val dstFile = SafeFileOps.safeChildFile(updDir, info.assetName)
                        ?: return Result.failure(IllegalArgumentException("非法安装包文件名"))
                val tmpFile = File(updDir, "${info.assetName}.dl.tmp")
                tmpFile.delete()

                return runCatching {
                        onProgress(0L, info.assetSizeBytes, "正在建立多通道高速连接下载 APK…")
                        val total = info.assetSizeBytes
                        val parallelOk = if (total in PARALLEL_MIN_BYTES..MAX_APK_BYTES) {
                                downloadParallelRanges(
                                        url = info.assetUrl,
                                        tmpFile = tmpFile,
                                        totalBytes = total,
                                        onProgress = onProgress,
                                        isCancelled = isCancelled,
                                )
                        } else {
                                false
                        }
                        if (!parallelOk) {
                                tmpFile.delete()
                                downloadSingleStream(
                                        url = info.assetUrl,
                                        tmpFile = tmpFile,
                                        expectedSize = total,
                                        onProgress = onProgress,
                                        isCancelled = isCancelled,
                                )
                        }

                        onProgress(total, total, "正在校验 SHA-256 与签名完整性…")
                        if (!isValidApkZipHeader(tmpFile)) {
                                throw IllegalStateException("文件头非法（非标准 APK 安装包）")
                        }
                        val actualSha = SafeFileOps.sha256FullHex(tmpFile, MAX_APK_BYTES)
                                ?: throw IllegalStateException("无法计算 APK SHA-256")
                        if (!constantTimeHexEq(actualSha, info.assetSha256)) {
                                throw SecurityException("SHA-256 安全校验不匹配！已自动删除安装包")
                        }
                        verifyApkPackageIdentity(tmpFile)

                        if (dstFile.exists()) dstFile.delete()
                        if (!tmpFile.renameTo(dstFile)) {
                                tmpFile.copyTo(dstFile, overwrite = true)
                                tmpFile.delete()
                        }
                        dstFile
                }.onFailure {
                        tmpFile.delete()
                }
        }

        private fun formatProgressText(
                downloaded: Long,
                total: Long,
                elapsedMs: Long,
        ): String {
                val mb = downloaded / (1024.0 * 1024.0)
                val speedMbps = if (elapsedMs >= 300L) {
                        downloaded / (1024.0 * 1024.0) / (elapsedMs / 1000.0)
                } else {
                        0.0
                }
                val speedStr = if (speedMbps >= 0.05) {
                        " · %.1f MB/s".format(speedMbps)
                } else {
                        ""
                }
                return if (total > 0L) {
                        val tmb = total / (1024.0 * 1024.0)
                        val pct = ((downloaded * 100L) / total).coerceIn(0L, 100L)
                        "正在下载 %.2f / %.2f MB (%d%%)%s".format(mb, tmb, pct, speedStr)
                } else {
                        "正在下载 %.2f MB%s…".format(mb, speedStr)
                }
        }

        /**
         * 4 路并发 HTTP Range 分片下载（直写预分配文件偏移，无额外合并拷贝）：
         * 仅在服务器返回 206 Partial Content 时启用；若节点不支持 Range 则返回 false 回退单流。
         */
        private fun downloadParallelRanges(
                url: String,
                tmpFile: File,
                totalBytes: Long,
                onProgress: (downloaded: Long, total: Long, status: String) -> Unit,
                isCancelled: () -> Boolean,
        ): Boolean {
                val parts = PARALLEL_CHUNKS
                val chunkSize = (totalBytes + parts - 1L) / parts
                val downloaded = AtomicLong(0L)
                val lastCb = AtomicLong(0L)
                val aborted = AtomicBoolean(false)
                val rangeUnsupported = AtomicBoolean(false)
                val firstErr = AtomicReference<Throwable?>(null)
                val startMs = System.currentTimeMillis()
                val latch = CountDownLatch(parts)
                val pool = Executors.newFixedThreadPool(parts)

                RandomAccessFile(tmpFile, "rw").use { raf ->
                        raf.setLength(totalBytes)
                        val ch = raf.channel
                        try {
                                for (i in 0 until parts) {
                                        val start = i * chunkSize
                                        val end = ((i + 1L) * chunkSize - 1L).coerceAtMost(totalBytes - 1L)
                                        if (start > end) {
                                                latch.countDown()
                                                continue
                                        }
                                        pool.execute {
                                                var conn: HttpURLConnection? = null
                                                try {
                                                        conn = (URL(url).openConnection() as HttpURLConnection).apply {
                                                                instanceFollowRedirects = false
                                                                connectTimeout = 12_000
                                                                readTimeout = 25_000
                                                                requestMethod = "GET"
                                                                setRequestProperty("Range", "bytes=$start-$end")
                                                                setRequestProperty("Accept-Encoding", "identity")
                                                        }
                                                        activeConns.add(conn)
                                                        if (isCancelled()) throw CancellationMarker()
                                                        val code = conn.responseCode
                                                        if (code == 200) {
                                                                rangeUnsupported.set(true)
                                                                aborted.set(true)
                                                                return@execute
                                                        }
                                                        if (code != 206) {
                                                                throw IllegalStateException("分片返回 HTTP $code")
                                                        }
                                                        val buf = ByteArray(65536)
                                                        var pos = start
                                                        val expectEnd = end + 1L
                                                        conn.inputStream.use { ins ->
                                                                while (pos < expectEnd) {
                                                                        if (isCancelled() || aborted.get()) {
                                                                                if (isCancelled()) throw CancellationMarker()
                                                                                return@execute
                                                                        }
                                                                        val maxRead = minOf(buf.size.toLong(), expectEnd - pos).toInt()
                                                                        val n = ins.read(buf, 0, maxRead)
                                                                        if (n < 0) break
                                                                        if (n == 0) continue
                                                                        val bb = ByteBuffer.wrap(buf, 0, n)
                                                                        while (bb.hasRemaining()) {
                                                                                pos += ch.write(bb, pos).toLong()
                                                                        }
                                                                        val cur = downloaded.addAndGet(n.toLong())
                                                                        val now = System.currentTimeMillis()
                                                                        val prev = lastCb.get()
                                                                        if (now - prev >= 120L && lastCb.compareAndSet(prev, now)) {
                                                                                onProgress(
                                                                                        cur,
                                                                                        totalBytes,
                                                                                        formatProgressText(cur, totalBytes, now - startMs),
                                                                                )
                                                                        }
                                                                }
                                                        }
                                                        if (pos != expectEnd) {
                                                                throw IllegalStateException("分片未下载完整")
                                                        }
                                                } catch (t: Throwable) {
                                                        firstErr.compareAndSet(null, t)
                                                        aborted.set(true)
                                                } finally {
                                                        conn?.let {
                                                                activeConns.remove(it)
                                                                runCatching { it.disconnect() }
                                                        }
                                                        latch.countDown()
                                                }
                                        }
                                }
                                latch.await()
                        } finally {
                                pool.shutdownNow()
                        }
                }

                if (isCancelled()) {
                        throw CancellationMarker()
                }
                if (rangeUnsupported.get()) {
                        return false
                }
                val err = firstErr.get()
                if (err != null) {
                        if (err is CancellationMarker) throw err
                        return false
                }
                return downloaded.get() == totalBytes && tmpFile.length() == totalBytes
        }

        private fun downloadSingleStream(
                url: String,
                tmpFile: File,
                expectedSize: Long,
                onProgress: (downloaded: Long, total: Long, status: String) -> Unit,
                isCancelled: () -> Boolean,
        ) {
                val startMs = System.currentTimeMillis()
                val conn = (URL(url).openConnection() as HttpURLConnection).apply {
                        instanceFollowRedirects = false
                        connectTimeout = 15_000
                        readTimeout = 30_000
                        requestMethod = "GET"
                        setRequestProperty("Accept-Encoding", "identity")
                }
                activeConns.add(conn)
                try {
                        val code = conn.responseCode
                        if (code != 200) {
                                throw IllegalStateException("服务器返回 HTTP $code")
                        }
                        val total = if (expectedSize > 0L) {
                                expectedSize
                        } else {
                                conn.contentLengthLong.coerceAtLeast(0L)
                        }
                        val buf = ByteArray(65536)
                        var downloaded = 0L
                        var lastCb = 0L
                        conn.inputStream.use { ins ->
                                BufferedOutputStream(tmpFile.outputStream(), 262144).use { bos ->
                                        while (true) {
                                                if (isCancelled()) {
                                                        throw CancellationMarker()
                                                }
                                                val n = ins.read(buf)
                                                if (n < 0) break
                                                if (n == 0) continue
                                                downloaded += n.toLong()
                                                if (downloaded > MAX_APK_BYTES) {
                                                        throw IllegalStateException("安装包体积超出安全上限")
                                                }
                                                bos.write(buf, 0, n)
                                                val now = System.currentTimeMillis()
                                                if (now - lastCb >= 120L) {
                                                        lastCb = now
                                                        onProgress(
                                                                downloaded,
                                                                total,
                                                                formatProgressText(downloaded, total, now - startMs),
                                                        )
                                                }
                                        }
                                }
                        }
                        if (expectedSize > 0L && downloaded != expectedSize) {
                                throw IllegalStateException("安装包体积不匹配，已拒绝安装")
                        }
                } finally {
                        activeConns.remove(conn)
                        conn.disconnect()
                }
        }

        private fun isValidApkZipHeader(file: File): Boolean {
                val hdr = ByteArray(4)
                val n = runCatching {
                        file.inputStream().use { it.read(hdr) }
                }.getOrDefault(0)
                return n == 4 && hdr[0] == 0x50.toByte() && hdr[1] == 0x4B.toByte() &&
                        hdr[2] == 0x03.toByte() && hdr[3] == 0x04.toByte()
        }

        private fun verifyApkPackageIdentity(apkFile: File) {
                val pm = context.packageManager
                val sigFlag = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                        android.content.pm.PackageManager.GET_SIGNING_CERTIFICATES
                } else {
                        @Suppress("DEPRECATION")
                        android.content.pm.PackageManager.GET_SIGNATURES
                }
                @Suppress("DEPRECATION")
                val arch = pm.getPackageArchiveInfo(apkFile.absolutePath, sigFlag)
                        ?: throw IllegalStateException("无法解析 APK 安装包信息")
                if (arch.packageName != context.packageName) {
                        throw SecurityException("APK 包名不匹配，已拒绝安装")
                }
                @Suppress("DEPRECATION")
                val curInfo = pm.getPackageInfo(context.packageName, sigFlag)
                val curCode = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                        curInfo.longVersionCode
                } else {
                        @Suppress("DEPRECATION")
                        curInfo.versionCode.toLong()
                }
                val newCode = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                        arch.longVersionCode
                } else {
                        @Suppress("DEPRECATION")
                        arch.versionCode.toLong()
                }
                if (newCode < curCode) {
                        throw SecurityException("检测到降级 APK（versionCode=$newCode < $curCode），已拒绝安装")
                }
                if (!verifySigningCertMatch(curInfo, arch)) {
                        throw SecurityException("APK 签名证书与当前应用不匹配，已拒绝安装")
                }
        }

        private fun verifySigningCertMatch(
                curInfo: android.content.pm.PackageInfo,
                archInfo: android.content.pm.PackageInfo,
        ): Boolean {
                return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                        val curSigs = curInfo.signingInfo?.apkContentsSigners
                                ?.map { it.toCharsString() }?.toSet().orEmpty()
                        val newSigs = archInfo.signingInfo?.apkContentsSigners
                                ?.map { it.toCharsString() }?.toSet().orEmpty()
                        curSigs.isNotEmpty() && curSigs == newSigs
                } else {
                        @Suppress("DEPRECATION")
                        val curSigs = curInfo.signatures
                                ?.map { it.toCharsString() }?.toSet().orEmpty()
                        @Suppress("DEPRECATION")
                        val newSigs = archInfo.signatures
                                ?.map { it.toCharsString() }?.toSet().orEmpty()
                        curSigs.isNotEmpty() && curSigs == newSigs
                }
        }

        private class CancellationMarker : RuntimeException("已取消更新下载")

        companion object {
                private val BAK_MAGIC = "LUMIBAK1".toByteArray(Charsets.US_ASCII)
                private val BAK_EOF = "LUMIEOF1".toByteArray(Charsets.US_ASCII)
                private const val MAX_ENTRY_BYTES = 256L * 1024L * 1024L
                private const val MAX_TOTAL_BYTES = 4L * 1024L * 1024L * 1024L
                private const val MAX_APK_BYTES = 128L * 1024L * 1024L
                private const val PARALLEL_MIN_BYTES = 512L * 1024L
                private const val PARALLEL_CHUNKS = 4
                private const val MAX_ENTRIES = 20000
                private const val UPDATE_FAST_URL = "https://lumigtk.mikutrive.us.ci/api/update-check?platform=android"
                private const val UPDATE_API_URL = "https://lumigtk.mikutrive.us.ci/api/overview"
                private const val UPDATE_DL_META_URL = "https://lumigtk.mikutrive.us.ci/source/downloads.json"
                private const val UPDATE_RELEASES_URL = "https://lumigtk.mikutrive.us.ci/api/releases"
                private const val UPDATE_RELEASES_FALL = "https://lumigtk.mikutrive.us.ci/source/releases.json"
                private val ALLOWED_META = setOf(
                        "tags.tsv", "stats.tsv", "replaygain.tsv",
                        "playlists.json", "favorites.json", "home_covers.json",
                        "track_sources.json",
                )

                fun isValidSha256Hex(s: String): Boolean {
                        if (s.length != 64) return false
                        return s.all { c ->
                                c in '0'..'9' || c in 'a'..'f' || c in 'A'..'F'
                        }
                }

                fun constantTimeHexEq(a: String, b: String): Boolean {
                        if (a.length != 64 || b.length != 64) return false
                        var diff = 0
                        for (i in 0 until 64) {
                                diff = diff or (a[i].uppercaseChar().code xor b[i].uppercaseChar().code)
                        }
                        return diff == 0
                }

                fun formatMarkdownNotes(md: String): String {
                        if (md.isBlank()) return ""
                        val sb = StringBuilder(md.length + 32)
                        md.replace("\r\n", "\n").replace("\r", "\n").lines().forEach { raw ->
                                val t = raw.trim()
                                when {
                                        t == "---" -> {}
                                        t.startsWith("#") -> {
                                                val h = t.trimStart('#').trim()
                                                if (h.isNotEmpty()) {
                                                        if (sb.isNotEmpty()) sb.append('\n')
                                                        sb.append("▌ ").append(h).append('\n')
                                                }
                                        }
                                        t.startsWith("- ") || t.startsWith("* ") -> {
                                                val item = t.substring(2)
                                                        .replace("**", "")
                                                        .replace("`", "")
                                                sb.append(" • ").append(item).append('\n')
                                        }
                                        else -> {
                                                sb.append(raw.replace("**", "").replace("`", ""))
                                                        .append('\n')
                                        }
                                }
                        }
                        return sb.toString().trim()
                }

                fun isVersionNewer(remote: String, local: String): Boolean {
                        val rv = parseSemver(remote) ?: return false
                        val lv = parseSemver(local) ?: intArrayOf(0, 0, 0)
                        for (i in 0 until 3) {
                                if (rv[i] != lv[i]) return rv[i] > lv[i]
                        }
                        return false
                }

                private fun parseSemver(v: String): IntArray? {
                        val clean = v.trim().removePrefix("v").removePrefix("V")
                        val parts = clean.split('.')
                        if (parts.size < 2) return null
                        return intArrayOf(
                                parts.getOrNull(0)?.toIntOrNull() ?: return null,
                                parts.getOrNull(1)?.toIntOrNull() ?: return null,
                                parts.getOrNull(2)?.takeWhile { it.isDigit() }?.toIntOrNull() ?: 0,
                        )
                }
        }
}
