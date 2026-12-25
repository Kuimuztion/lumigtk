/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.net.Uri
import dev.lumigtk.app.model.LyricLine
import org.json.JSONArray
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder

/**
 * 轻量同步歌词管理器（免本地 AI 模型，纯音乐友好）：
 * - 优先加载托管目录 lyrics/<stem>.lrc，其次回退音频同目录同名 .lrc；
 * - 支持手动导入 .lrc、清除、视频字幕 SRT/VTT 宽松转 LRC；
 * - 支持按需通过 LRCLIB 公开只读接口在线匹配同步歌词。
 */
class LyricsManager(private val context: Context) {
        fun lyricsDir(): File {
                return File(context.filesDir, "lyrics").apply { mkdirs() }
        }

        private fun stemOf(fileName: String): String {
                val dot = fileName.lastIndexOf('.')
                return if (dot > 0) fileName.substring(0, dot) else fileName
        }

        private fun managedLrcFile(trackFileName: String): File? {
                val baseName = File(trackFileName).name
                val stem = TrackLibrary.sanitizeFilename(stemOf(baseName))
                if (stem.isEmpty()) {
                        return null
                }
                return SafeFileOps.safeChildFile(lyricsDir(), "$stem.lrc")
        }

        /**
         * 为指定曲目加载同步歌词（无歌词或纯音乐安静返回空列表）。
         */
        fun loadLyrics(audioPath: String, trackFileName: String): List<LyricLine> {
                val managed = managedLrcFile(trackFileName)
                if (managed != null && managed.isFile) {
                        val txt = runCatching {
                                managed.inputStream().use {
                                        SafeFileOps.readTextBounded(
                                                it,
                                                SafeFileOps.MAX_TEXT_BYTES,
                                        )
                                }
                        }.getOrNull()
                        if (txt != null) {
                                val lines = parseLrcText(txt)
                                if (lines.size >= 2) {
                                        return lines
                                }
                        }
                }
                if (audioPath.isNotEmpty()) {
                        val af = File(audioPath)
                        val sidecar = File(af.parentFile, "${af.nameWithoutExtension}.lrc")
                        if (sidecar.isFile) {
                                val txt = runCatching {
                                        sidecar.inputStream().use {
                                                SafeFileOps.readTextBounded(
                                                        it,
                                                        SafeFileOps.MAX_TEXT_BYTES,
                                                )
                                        }
                                }.getOrNull()
                                if (txt != null) {
                                        val lines = parseLrcText(txt)
                                        if (lines.size >= 2) {
                                                return lines
                                        }
                                }
                        }
                }
                return emptyList()
        }

        /**
         * 从系统文件选择器导入 .lrc 文件（校验至少 2 条有效时间轴行）。
         */
        fun importLrcUri(trackFileName: String, uri: Uri): Boolean {
                val dst = managedLrcFile(trackFileName) ?: return false
                val text = runCatching {
                        context.contentResolver.openInputStream(uri)?.use {
                                SafeFileOps.readTextBounded(
                                        it,
                                        SafeFileOps.MAX_TEXT_BYTES,
                                )
                        }
                }.getOrNull() ?: return false
                val parsed = parseLrcText(text)
                if (parsed.size < 2) {
                        return false
                }
                return runCatching {
                        dst.writeText(text, Charsets.UTF_8)
                        true
                }.getOrDefault(false)
        }

        /**
         * 清除指定曲目的托管歌词文件。
         */
        fun clearLyrics(trackFileName: String): Boolean {
                val f = managedLrcFile(trackFileName) ?: return false
                return f.isFile && f.delete()
        }

        fun onTrackRename(oldFileName: String, newFileName: String) {
                val oldF = managedLrcFile(oldFileName) ?: return
                val newF = managedLrcFile(newFileName) ?: return
                if (oldF.absolutePath == newF.absolutePath || !oldF.isFile) {
                        return
                }
                if (!oldF.renameTo(newF)) {
                        runCatching {
                                oldF.copyTo(newF, overwrite = true)
                                oldF.delete()
                        }
                }
        }

        fun onTrackDelete(trackFileName: String) {
                clearLyrics(trackFileName)
        }

        /**
         * 宽松将视频字幕 (SRT/VTT) 转为托管 .lrc；若不足 3 句则安静丢弃以免污染纯音乐。
         */
        fun convertSrtToLrc(srtFile: File, trackFileName: String): Boolean {
                val dst = managedLrcFile(trackFileName) ?: return false
                if (dst.isFile || !srtFile.isFile) {
                        return false
                }
                val rawText = runCatching {
                        srtFile.inputStream().use {
                                SafeFileOps.readTextBounded(
                                        it,
                                        SafeFileOps.MAX_TEXT_BYTES,
                                )
                        }
                }.getOrNull() ?: return false
                val rawLines = rawText.lines()
                val out = StringBuilder()
                var curMs = -1L
                var written = 0
                for (raw in rawLines) {
                        val line = raw.trim()
                        if ("-->" in line) {
                                curMs = parseSrtTimestampMs(line)
                                continue
                        }
                        if (line.isEmpty()) {
                                curMs = -1L
                                continue
                        }
                        if (curMs >= 0L) {
                                val clean = stripSubtitleTags(line).trim()
                                if (clean.isNotEmpty() && clean.length <= 220) {
                                        val m = curMs / 60_000L
                                        val s = (curMs % 60_000L) / 1000L
                                        val cs = (curMs % 1000L) / 10L
                                        out.append(
                                                "[%02d:%02d.%02d]%s\n".format(
                                                        m,
                                                        s,
                                                        cs,
                                                        clean,
                                                ),
                                        )
                                        written++
                                        curMs = -1L
                                }
                        }
                }
                if (written < 3) {
                        return false
                }
                return runCatching {
                        dst.writeText(out.toString(), Charsets.UTF_8)
                        true
                }.getOrDefault(false)
        }

        /**
         * 按需在线查询 LRCLIB 公开只读接口匹配同步歌词（纯 HTTP，无本地模型）。
         */
        fun fetchOnlineLyrics(
                trackFileName: String,
                rawTitle: String,
        ): Pair<Boolean, String> {
                val dst = managedLrcFile(trackFileName)
                        ?: return Pair(false, "无效曲目名称")
                val query = cleanQueryTitle(rawTitle)
                if (query.isEmpty()) {
                        return Pair(false, "曲目标题为空，无法匹配歌词")
                }
                val encoded = URLEncoder.encode(query, "UTF-8")
                val url = "https://lrclib.net/api/search?q=$encoded"
                val body = httpGet(url)
                        ?: return Pair(false, "在线歌词接口暂不可用（可手动导入 .lrc）")
                val lrc = pickSyncedLyricsFromJson(body)
                        ?: return Pair(false, "未匹配到同步歌词（可能是纯音乐，或尝试手动导入 .lrc）")
                val parsed = parseLrcText(lrc)
                if (parsed.size < 2) {
                        return Pair(false, "匹配结果缺少有效时间轴")
                }
                val ok = runCatching {
                        dst.writeText(lrc, Charsets.UTF_8)
                        true
                }.getOrDefault(false)
                return if (ok) {
                        Pair(true, "已在线匹配同步歌词（${parsed.size} 句）")
                } else {
                        Pair(false, "保存歌词文件失败")
                }
        }

        private fun httpGet(urlStr: String): String? {
                if (!urlStr.startsWith("https://")) {
                        return null
                }
                val conn = runCatching {
                        URL(urlStr).openConnection() as HttpURLConnection
                }.getOrNull() ?: return null
                return try {
                        conn.instanceFollowRedirects = false
                        conn.connectTimeout = 10_000
                        conn.readTimeout = 12_000
                        conn.setRequestProperty(
                                "User-Agent",
                                "LumiGTK/1.3.2 (https://github.com/Kuimuztion/lumigtk)",
                        )
                        if (conn.responseCode !in 200..299) {
                                return null
                        }
                        conn.inputStream.use { ins ->
                                SafeFileOps.readTextBounded(
                                        ins,
                                        SafeFileOps.MAX_TEXT_BYTES,
                                )
                        }
                } catch (_: Throwable) {
                        null
                } finally {
                        conn.disconnect()
                }
        }

        private fun pickSyncedLyricsFromJson(json: String): String? {
                return runCatching {
                        val arr = JSONArray(json)
                        for (i in 0 until arr.length()) {
                                val obj = arr.optJSONObject(i) ?: continue
                                val synced = obj.optString("syncedLyrics", "")
                                if (synced.isNotBlank() && synced != "null") {
                                        return@runCatching synced
                                }
                        }
                        null
                }.getOrNull()
        }

        private fun cleanQueryTitle(raw: String): String {
                val sb = StringBuilder()
                var depth = 0
                for (ch in raw) {
                        when (ch) {
                                '(', '[', '【', '（', '「', '『' -> depth++
                                ')', ']', '】', '）', '」', '』' ->
                                        if (depth > 0) depth--
                                else -> if (depth == 0) sb.append(ch)
                        }
                }
                val cleaned = sb.toString()
                        .replace('|', ' ')
                        .replace('_', ' ')
                        .replace(Regex("\\s+"), " ")
                        .trim()
                return cleaned.ifEmpty { raw.trim() }
        }

        private fun stripSubtitleTags(s: String): String {
                val sb = StringBuilder(s.length)
                var inAngle = false
                var inBrace = false
                for (ch in s) {
                        when {
                                ch == '<' -> inAngle = true
                                ch == '>' && inAngle -> inAngle = false
                                ch == '{' -> inBrace = true
                                ch == '}' && inBrace -> inBrace = false
                                !inAngle && !inBrace -> sb.append(ch)
                        }
                }
                return sb.toString()
        }

        private fun parseSrtTimestampMs(line: String): Long {
                val part = line.substringBefore("-->").trim()
                val segs = part.split(':', ',', '.')
                return when (segs.size) {
                        4 -> {
                                val h = segs[0].trim().toLongOrNull() ?: return -1L
                                val m = segs[1].trim().toLongOrNull() ?: return -1L
                                val s = segs[2].trim().toLongOrNull() ?: return -1L
                                val ms = segs[3].trim().padEnd(3, '0')
                                        .take(3).toLongOrNull() ?: 0L
                                if (h !in 0L..999L || m !in 0L..59L ||
                                        s !in 0L..59L || ms !in 0L..999L
                                ) {
                                        return -1L
                                }
                                ((h * 3600L + m * 60L + s) * 1000L) + ms
                        }
                        3 -> {
                                val m = segs[0].trim().toLongOrNull() ?: return -1L
                                val s = segs[1].trim().toLongOrNull() ?: return -1L
                                val ms = segs[2].trim().padEnd(3, '0')
                                        .take(3).toLongOrNull() ?: 0L
                                if (m !in 0L..999L || s !in 0L..59L ||
                                        ms !in 0L..999L
                                ) {
                                        return -1L
                                }
                                ((m * 60L + s) * 1000L) + ms
                        }
                        else -> -1L
                }
        }

        companion object {
                private val LRC_TAG = Regex("\\[(\\d+):(\\d{1,2})(?:[.:](\\d{1,3}))?\\]")

                /**
                 * 解析标准 .lrc 文本（支持单行多时间戳与 UTF-8 BOM）。
                 */
                fun parseLrcText(raw: String): List<LyricLine> {
                        val cleaned = raw.removePrefix("\uFEFF")
                        val out = ArrayList<LyricLine>()
                        for (line in cleaned.lineSequence()) {
                                val matches = LRC_TAG.findAll(line).toList()
                                if (matches.isEmpty()) {
                                        continue
                                }
                                val textStart = matches.last().range.last + 1
                                val lyric = line.substring(textStart).trim()
                                if (lyric.isEmpty()) {
                                        continue
                                }
                                for (m in matches) {
                                        val min = m.groupValues[1].toLongOrNull()
                                                ?: continue
                                        val sec = m.groupValues[2].toLongOrNull()
                                                ?: continue
                                        if (min !in 0L..99_999L || sec !in 0L..99L) {
                                                continue
                                        }
                                        val fracRaw = m.groupValues[3]
                                        val ms = when (fracRaw.length) {
                                                0 -> 0L
                                                1 -> (fracRaw.toLongOrNull() ?: 0L) * 100L
                                                2 -> (fracRaw.toLongOrNull() ?: 0L) * 10L
                                                else -> fracRaw.take(3).toLongOrNull() ?: 0L
                                        }
                                        out.add(
                                                LyricLine(
                                                        timeMs = min * 60_000L +
                                                                sec * 1000L + ms,
                                                        text = lyric,
                                                ),
                                        )
                                }
                        }
                        out.sortBy { it.timeMs }
                        return out
                }

                /**
                 * 按当前播放毫秒数二分查找当前高亮歌词下标。
                 */
                fun activeIndex(lines: List<LyricLine>, posMs: Long): Int {
                        if (lines.isEmpty() || posMs < 0L) {
                                return -1
                        }
                        var lo = 0
                        var hi = lines.lastIndex
                        var ans = -1
                        while (lo <= hi) {
                                val mid = (lo + hi) ushr 1
                                if (lines[mid].timeMs <= posMs) {
                                        ans = mid
                                        lo = mid + 1
                                } else {
                                        hi = mid - 1
                                }
                        }
                        return ans
                }
        }
}
