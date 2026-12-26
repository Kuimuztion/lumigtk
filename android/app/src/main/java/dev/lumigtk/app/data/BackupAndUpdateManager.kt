/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.net.Uri
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.io.InputStream
import java.io.OutputStream
import java.net.HttpURLConnection
import java.net.URL

data class UpdateCheckResult(
        val ok: Boolean,
        val hasUpdate: Boolean,
        val currentVersion: String,
        val latestVersion: String,
        val summary: String,
        val downloadUrl: String = UPDATE_SITE_URL,
) {
        companion object {
                const val UPDATE_SITE_URL = "https://lumigtk.mikutrive.us.ci/#download"
        }
}

/**
 * 跨端 .lumibak 迁移备份（与 Windows / Linux 字节级互通）与官方服务器更新检测。
 */
class BackupAndUpdateManager(
        private val context: Context,
        private val library: TrackLibrary,
        private val coverStore: CoverStore,
        private val lyricsManager: LyricsManager,
) {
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
                        "playlists.json", "track_sources.json",
                )
                for (mn in metaNames) {
                        val f = File(context.filesDir, mn)
                        if (f.isFile && f.length() <= MAX_ENTRY_BYTES) {
                                entries.add("meta/$mn" to f)
                        }
                }
                collectDir(entries, coverStore.coversDir(), "covers", false)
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
                                        if (n <= 0) break
                                        dos.write(buf, 0, n)
                                        rem -= n.toLong()
                                }
                        }
                        while (rem > 0L) {
                                dos.writeByte(0)
                                rem--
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
                for (i in 0 until count) {
                        val plen = dis.readUnsignedShort()
                        if (plen == 0 || plen > 512) {
                                throw IllegalArgumentException("备份路径字段损坏")
                        }
                        val pb = ByteArray(plen)
                        dis.readFully(pb)
                        val rel = String(pb, Charsets.UTF_8)
                        val dlen = dis.readLong()
                        if (dlen < 0L || dlen > MAX_ENTRY_BYTES) {
                                throw IllegalArgumentException("单文件长度超限")
                        }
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
                                        if (!tmp.renameTo(dst)) {
                                                tmp.copyTo(dst, overwrite = true)
                                                tmp.delete()
                                        }
                                        restored++
                                } catch (t: Throwable) {
                                        tmp.delete()
                                        throw t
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

        private fun collectDir(
                out: MutableList<Pair<String, File>>,
                dir: File,
                prefix: String,
                audioOnly: Boolean,
        ) {
                dir.listFiles()?.forEach { f ->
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
                        "covers" -> SafeFileOps.safeChildFile(coverStore.coversDir(), name)
                        "lyrics" -> SafeFileOps.safeChildFile(lyricsManager.lyricsDir(), name)
                        "audio" -> if (TrackLibrary.isSupportedAudio(name)) {
                                SafeFileOps.safeChildFile(library.audioDir(), name)
                        } else {
                                null
                        }
                        else -> null
                }
        }

        fun checkOfficialUpdate(currentVersion: String): UpdateCheckResult {
                val cur = if (currentVersion.startsWith("v", true)) currentVersion else "v$currentVersion"
                val conn = runCatching {
                        (URL(UPDATE_API_URL).openConnection() as HttpURLConnection).apply {
                                instanceFollowRedirects = false
                                connectTimeout = 8000
                                readTimeout = 12000
                                requestMethod = "GET"
                        }
                }.getOrNull() ?: return UpdateCheckResult(
                        ok = false,
                        hasUpdate = false,
                        currentVersion = cur,
                        latestVersion = cur,
                        summary = "无法连接官方服务器，请检查网络后重试。",
                )
                return try {
                        if (conn.responseCode != 200) {
                                return UpdateCheckResult(
                                        ok = false, hasUpdate = false,
                                        currentVersion = cur, latestVersion = cur,
                                        summary = "官方服务器返回 HTTP ${conn.responseCode}",
                                )
                        }
                        val body = conn.inputStream.use {
                                SafeFileOps.readTextBounded(it, 512 * 1024L)
                        }.orEmpty()
                        val root = JSONObject(body)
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
                        val msg = if (newer) {
                                "发现新版本 $latest（当前 $cur），可前往官方服务器直链下载更新。"
                        } else {
                                "当前已是最新版本 $cur（官方线上 $latest）。"
                        }
                        UpdateCheckResult(
                                ok = true,
                                hasUpdate = newer,
                                currentVersion = cur,
                                latestVersion = latest,
                                summary = msg,
                        )
                } catch (_: Throwable) {
                        UpdateCheckResult(
                                ok = false, hasUpdate = false,
                                currentVersion = cur, latestVersion = cur,
                                summary = "连接官方服务器失败，请检查网络后重试。",
                        )
                } finally {
                        conn.disconnect()
                }
        }

        companion object {
                private val BAK_MAGIC = "LUMIBAK1".toByteArray(Charsets.US_ASCII)
                private val BAK_EOF = "LUMIEOF1".toByteArray(Charsets.US_ASCII)
                private const val MAX_ENTRY_BYTES = 256L * 1024L * 1024L
                private const val MAX_ENTRIES = 20000
                private const val UPDATE_API_URL = "https://lumigtk.mikutrive.us.ci/api/overview"
                private val ALLOWED_META = setOf(
                        "tags.tsv", "stats.tsv", "replaygain.tsv",
                        "playlists.json", "track_sources.json",
                )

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
