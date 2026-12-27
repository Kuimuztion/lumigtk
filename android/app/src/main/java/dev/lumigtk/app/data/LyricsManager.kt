/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.net.Uri
import dev.lumigtk.app.importer.VideoImporter
import dev.lumigtk.app.model.LyricLine
import dev.lumigtk.app.model.LyricWord
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.net.HttpURLConnection
import java.net.URI
import java.net.URL
import java.net.URLEncoder
import java.util.zip.GZIPInputStream

/**
 * 轻量多源同步歌词管理器（免本地 AI 模型，纯音乐友好）：
 * - 优先加载托管目录 lyrics/<stem>.lrc，其次回退音频同目录同名 .lrc；
 * - 持久化曲目来源链接（track_sources.json），支持 B 站 CC / YouTube 平台字幕拉取；
 * - 兼容 1.3.0 旧版导入曲目：无来源记录时自动按标题检索 B 站字幕 + 网易云音乐 + LRCLIB；
 * - 支持多行 SRT/VTT 字幕与 B 站 JSON 字幕转换为标准 .lrc。
 */
class LyricsManager(private val context: Context) {
        private val srcLock = Any()

        fun lyricsDir(): File {
                return File(context.filesDir, "lyrics").apply { mkdirs() }
        }

        private fun sourcesFile(): File {
                return File(context.filesDir, "track_sources.json")
        }

        private fun cookiesFile(): File {
                return File(context.filesDir, "cookies.txt")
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

        /* ---------- 曲目来源链接持久化 ---------- */

        fun setTrackSource(trackFileName: String, sourceUrl: String) {
                if (trackFileName.isEmpty() || sourceUrl.isBlank()) {
                        return
                }
                if (!sourceUrl.startsWith("https://", ignoreCase = true) &&
                        !sourceUrl.startsWith("http://", ignoreCase = true)
                ) {
                        return
                }
                synchronized(srcLock) {
                        val obj = loadSourcesLocked()
                        obj.put(trackFileName, sourceUrl)
                        saveSourcesLocked(obj)
                }
        }

        fun getTrackSource(trackFileName: String): String {
                if (trackFileName.isEmpty()) {
                        return ""
                }
                synchronized(srcLock) {
                        return loadSourcesLocked().optString(trackFileName, "")
                }
        }

        private fun loadSourcesLocked(): JSONObject {
                val f = sourcesFile()
                if (!f.isFile) {
                        return JSONObject()
                }
                return runCatching {
                        JSONObject(f.readText(Charsets.UTF_8))
                }.getOrDefault(JSONObject())
        }

        private fun saveSourcesLocked(obj: JSONObject) {
                val dst = sourcesFile()
                val tmp = File(context.filesDir, "track_sources.json.tmp")
                val ok = runCatching {
                        tmp.writeText(obj.toString(), Charsets.UTF_8)
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                }.isSuccess
                if (!ok) {
                        tmp.delete()
                }
        }

        private fun renameTrackSource(oldFileName: String, newFileName: String) {
                if (oldFileName.isEmpty() || newFileName.isEmpty() ||
                        oldFileName == newFileName
                ) {
                        return
                }
                synchronized(srcLock) {
                        val obj = loadSourcesLocked()
                        if (!obj.has(oldFileName)) {
                                return
                        }
                        val v = obj.optString(oldFileName, "")
                        obj.remove(oldFileName)
                        if (v.isNotEmpty()) {
                                obj.put(newFileName, v)
                        }
                        saveSourcesLocked(obj)
                }
        }

        private fun deleteTrackSource(trackFileName: String) {
                if (trackFileName.isEmpty()) {
                        return
                }
                synchronized(srcLock) {
                        val obj = loadSourcesLocked()
                        if (obj.has(trackFileName)) {
                                obj.remove(trackFileName)
                                saveSourcesLocked(obj)
                        }
                }
        }

        /* ---------- LRC 读取与托管操作 ---------- */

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
                return writeLrcAtomic(dst, text)
        }

        fun clearLyrics(trackFileName: String): Boolean {
                val f = managedLrcFile(trackFileName) ?: return false
                return f.isFile && f.delete()
        }

        fun onTrackRename(oldFileName: String, newFileName: String) {
                renameTrackSource(oldFileName, newFileName)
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
                deleteTrackSource(trackFileName)
                clearLyrics(trackFileName)
        }

        fun readOffsetMs(audioPath: String, trackFileName: String): Int {
                val f = resolveReadableLrc(audioPath, trackFileName) ?: return 0
                val raw = runCatching {
                        f.inputStream().use {
                                SafeFileOps.readTextBounded(it, SafeFileOps.MAX_TEXT_BYTES)
                        }
                }.getOrNull() ?: return 0
                return parseOffsetMs(raw)
        }

        fun shiftOffset(
                audioPath: String,
                trackFileName: String,
                deltaMs: Int,
        ): Int? {
                val dst = managedLrcFile(trackFileName) ?: return null
                val src = resolveReadableLrc(audioPath, trackFileName) ?: return null
                val raw = runCatching {
                        src.inputStream().use {
                                SafeFileOps.readTextBounded(it, SafeFileOps.MAX_TEXT_BYTES)
                        }
                }.getOrNull() ?: return null
                val curOff = parseOffsetMs(raw)
                val newOff = (if (deltaMs == 0) 0 else curOff + deltaMs).coerceIn(-60_000, 60_000)
                val sb = StringBuilder()
                if (newOff != 0) {
                        sb.append("[offset:").append(newOff).append("]\n")
                }
                raw.removePrefix("\uFEFF").lineSequence().forEach { line ->
                        if (!line.trimStart().startsWith("[offset:", ignoreCase = true)) {
                                sb.append(line).append('\n')
                        }
                }
                return if (writeLrcAtomic(dst, sb.toString())) newOff else null
        }

        fun readRawLrc(audioPath: String, trackFileName: String): String {
                val f = resolveReadableLrc(audioPath, trackFileName) ?: return ""
                return runCatching {
                        f.inputStream().use {
                                SafeFileOps.readTextBounded(it, SafeFileOps.MAX_TEXT_BYTES)
                                        .orEmpty()
                        }
                }.getOrDefault("")
        }

        fun saveRawLrc(trackFileName: String, rawLrc: String): Boolean {
                val dst = managedLrcFile(trackFileName) ?: return false
                return writeLrcAtomic(dst, rawLrc)
        }

        private fun resolveReadableLrc(audioPath: String, trackFileName: String): File? {
                val managed = managedLrcFile(trackFileName)
                if (managed != null && managed.isFile) return managed
                if (audioPath.isNotEmpty()) {
                        val af = File(audioPath)
                        val sidecar = File(af.parentFile, "${af.nameWithoutExtension}.lrc")
                        if (sidecar.isFile) return sidecar
                }
                return null
        }

        private fun writeLrcAtomic(dst: File, text: String): Boolean {
                val tmp = File(dst.parentFile, "${dst.name}.tmp")
                val ok = runCatching {
                        tmp.writeText(text, Charsets.UTF_8)
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                        true
                }.getOrDefault(false)
                if (!ok) {
                        tmp.delete()
                }
                return ok
        }

        /* ---------- SRT / VTT 与 B 站字幕 JSON 转 LRC ---------- */

        fun convertSrtToLrc(
                srtFile: File,
                trackFileName: String,
                overwrite: Boolean = false,
        ): Boolean {
                val dst = managedLrcFile(trackFileName) ?: return false
                if ((!overwrite && dst.isFile) || !srtFile.isFile) {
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
                return convertSrtTextToLrc(rawText, dst)
        }

        private fun convertSrtTextToLrc(rawText: String, dst: File): Boolean {
                val rawLines = rawText.removePrefix("\uFEFF").lines()
                val out = StringBuilder()
                val cue = StringBuilder()
                var curMs = -1L
                var written = 0

                fun flushCue() {
                        val txt = cue.toString().trim()
                        cue.setLength(0)
                        if (curMs >= 0L && txt.isNotEmpty() && txt.length <= 220) {
                                val m = curMs / 60_000L
                                val s = (curMs % 60_000L) / 1000L
                                val cs = (curMs % 1000L) / 10L
                                out.append("[%02d:%02d.%02d]%s\n".format(m, s, cs, txt))
                                written++
                        }
                }

                for (raw in rawLines) {
                        val line = raw.trim()
                        if ("-->" in line) {
                                flushCue()
                                curMs = parseSrtTimestampMs(line)
                                continue
                        }
                        if (line.isEmpty()) {
                                flushCue()
                                curMs = -1L
                                continue
                        }
                        if (curMs >= 0L) {
                                val clean = stripSubtitleTags(line).trim()
                                if (clean.isNotEmpty()) {
                                        if (cue.isNotEmpty()) {
                                                cue.append(' ')
                                        }
                                        cue.append(clean)
                                }
                        }
                }
                flushCue()
                if (written < 3) {
                        return false
                }
                return writeLrcAtomic(dst, out.toString())
        }

        fun convertBiliJsonToLrc(
                jsonText: String,
                trackFileName: String,
                overwrite: Boolean = false,
        ): Boolean {
                val dst = managedLrcFile(trackFileName) ?: return false
                if (!overwrite && dst.isFile) {
                        return false
                }
                val out = StringBuilder()
                var written = 0
                runCatching {
                        val root = JSONObject(jsonText)
                        val body = root.optJSONArray("body") ?: return false
                        for (i in 0 until body.length()) {
                                val item = body.optJSONObject(i) ?: continue
                                val fromSec = item.optDouble("from", -1.0)
                                val content = item.optString("content", "")
                                        .replace('\n', ' ')
                                        .replace('\r', ' ')
                                        .trim()
                                if (fromSec >= 0.0 && content.isNotEmpty() &&
                                        content.length <= 220
                                ) {
                                        val ms = (fromSec * 1000.0 + 0.5).toLong()
                                        val m = ms / 60_000L
                                        val s = (ms % 60_000L) / 1000L
                                        val cs = (ms % 1000L) / 10L
                                        out.append(
                                                "[%02d:%02d.%02d]%s\n".format(
                                                        m,
                                                        s,
                                                        cs,
                                                        content,
                                                ),
                                        )
                                        written++
                                }
                        }
                }
                if (written < 3) {
                        return false
                }
                return writeLrcAtomic(dst, out.toString())
        }

        /* ---------- 四层多源在线歌词匹配（零本地模型） ---------- */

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

                var biliNeedsCookie = false
                val srcUrl = getTrackSource(trackFileName)

                var ok = false
                var totalLines = 0
                var transLines = 0
                var srcLabel = ""

                // 1. 优先尝试来源视频平台字幕（B 站 CC / YouTube 字幕）
                if (srcUrl.isNotEmpty()) {
                        val bili = parseBiliRef(srcUrl)
                        if (bili != null) {
                                val (hit, locked) = tryFetchBiliSubByBvid(
                                        bvid = bili.first,
                                        page = bili.second,
                                        trackFileName = trackFileName,
                                )
                                if (locked) biliNeedsCookie = true
                                if (hit) {
                                        ok = true
                                        srcLabel = "视频字幕"
                                }
                        } else if ("youtube.com" in srcUrl || "youtu.be" in srcUrl) {
                                if (tryFetchYouTubeCaptions(srcUrl, dst)) {
                                        ok = true
                                        srcLabel = "视频字幕"
                                }
                        }
                } else {
                        // 2. 兼容 1.3.0 旧版导入曲目：无来源记录时按标题检索 B 站字幕
                        val (hit, locked) = tryFetchBiliSubBySearch(query, trackFileName)
                        if (locked) biliNeedsCookie = true
                        if (hit) {
                                ok = true
                                srcLabel = "视频字幕"
                        }
                }

                // 3. 网易云音乐公开同步歌词接口（含官方 tlyric 中文翻译自动合并）
                if (!ok) {
                        val (lc, tc) = tryFetchNetEase(query, dst)
                        if (lc >= 3) {
                                ok = true
                                totalLines = lc
                                transLines = tc
                                srcLabel = if (tc > 0) "网易云音乐·双语" else "网易云音乐"
                        }
                }
                if (!ok && !query.equals(rawTitle.trim(), ignoreCase = true)) {
                        val (lc, tc) = tryFetchNetEase(rawTitle.trim(), dst)
                        if (lc >= 3) {
                                ok = true
                                totalLines = lc
                                transLines = tc
                                srcLabel = if (tc > 0) "网易云音乐·双语" else "网易云音乐"
                        }
                }

                // 4. 回退 LRCLIB 国际公开同步歌词库
                if (!ok) {
                        val lc = tryFetchLrclib(query, dst)
                        if (lc >= 3) {
                                ok = true
                                totalLines = lc
                                srcLabel = "LRCLIB"
                        }
                }

                // 5. 若为外语歌词且无译文（含旧版本曲库已存 .lrc），自动免 Key 补全中文翻译
                if (ok && transLines == 0) {
                        val autoTr = ensureBilingualFile(dst)
                        if (autoTr > 0) {
                                transLines = autoTr
                                srcLabel = "在线翻译·双语"
                        }
                } else if (!ok) {
                        val autoTr = ensureBilingualFile(dst)
                        if (autoTr > 0) {
                                ok = true
                                transLines = autoTr
                                srcLabel = "现有歌词·已补翻译"
                        }
                }

                if (ok) {
                        val msg = when {
                                totalLines > 0 && transLines > 0 ->
                                        "已匹配双语歌词（$srcLabel，$totalLines 句 / $transLines 译）"
                                totalLines > 0 ->
                                        "已匹配同步歌词（$srcLabel，$totalLines 句）"
                                transLines > 0 ->
                                        "已补充双语翻译（$srcLabel，$transLines 句）"
                                else ->
                                        "已匹配同步歌词（$srcLabel）"
                        }
                        return Pair(true, msg)
                }

                if (biliNeedsCookie) {
                        return Pair(
                                false,
                                "该 B 站视频含 CC 字幕，请先在设置中导入 B 站 cookies.txt 后重试，或手动导入 .lrc",
                        )
                }
                return Pair(
                        false,
                        "未匹配到同步歌词（可能是纯音乐，或尝试手动导入 .lrc）",
                )
        }

        private fun parseBiliRef(url: String): Pair<String, Int>? {
                val m = Regex("""/video/(BV[0-9A-Za-z]{10})\b""").find(url)
                        ?: return null
                val p = Regex("""[?&]p=(\d+)""").find(url)?.groupValues?.get(1)
                        ?.toIntOrNull()?.coerceAtLeast(1) ?: 1
                return Pair(m.groupValues[1], p)
        }

        private fun loadBiliCookieHeader(): String? {
                val f = cookiesFile()
                if (!f.isFile || f.length() <= 0L || f.length() > 512L * 1024L) {
                        return null
                }
                val pairs = ArrayList<String>()
                runCatching {
                        f.forEachLine(Charsets.UTF_8) { raw ->
                                val line = raw.trim()
                                if (line.isEmpty() || line.startsWith("#")) {
                                        return@forEachLine
                                }
                                val cols = line.split('\t')
                                if (cols.size < 7) {
                                        return@forEachLine
                                }
                                val dom = cols[0].trimStart('.').lowercase()
                                val k = cols[5].trim()
                                val v = cols[6].trim()
                                if (k.isNotEmpty() && !k.contains('\r') &&
                                        !k.contains('\n') && !v.contains('\r') &&
                                        !v.contains('\n') &&
                                        (dom == "bilibili.com" ||
                                                dom.endsWith(".bilibili.com"))
                                ) {
                                        pairs.add("$k=$v")
                                }
                        }
                }
                return if (pairs.isEmpty()) null else pairs.joinToString("; ")
        }

        private fun biliLangPriority(lan: String): Int = when {
                "zh-Hans" in lan || "zh-CN" in lan || lan == "zh" -> 1
                "zh" in lan -> 2
                "ja" in lan -> 3
                "en" in lan -> 4
                "ko" in lan -> 5
                else -> 10
        }

        private fun pickBiliSubUrl(json: String): Pair<String?, Boolean> {
                var locked = false
                var bestUrl: String? = null
                var bestPrio = 999
                runCatching {
                        val root = JSONObject(json)
                        val data = root.optJSONObject("data") ?: return@runCatching
                        val sub = data.optJSONObject("subtitle") ?: return@runCatching
                        val arr = sub.optJSONArray("subtitles")
                                ?: sub.optJSONArray("list")
                                ?: return@runCatching
                        for (i in 0 until arr.length()) {
                                val item = arr.optJSONObject(i) ?: continue
                                val lan = item.optString("lan", "")
                                val raw = item.optString("subtitle_url", "").trim()
                                if (raw.isEmpty()) {
                                        locked = true
                                        continue
                                }
                                val pr = biliLangPriority(lan)
                                if (pr < bestPrio) {
                                        bestPrio = pr
                                        bestUrl = when {
                                                raw.startsWith("//") -> "https:$raw"
                                                raw.startsWith("http://", true) ->
                                                        "https://" + raw.substring(7)
                                                else -> raw
                                        }
                                }
                        }
                }
                return Pair(bestUrl, locked)
        }

        private fun tryFetchBiliSubByBvid(
                bvid: String,
                page: Int,
                trackFileName: String,
        ): Pair<Boolean, Boolean> {
                val cookie = loadBiliCookieHeader()
                val viewJson = httpGet(
                        "https://api.bilibili.com/x/web-interface/view?bvid=$bvid",
                        referer = "https://www.bilibili.com/",
                        cookieHeader = cookie,
                ) ?: return Pair(false, false)
                var (subUrl, locked) = pickBiliSubUrl(viewJson)
                if (subUrl == null) {
                        val cid = extractBiliCidFromView(viewJson, page)
                        if (cid > 0L) {
                                val p2 = httpGet(
                                        "https://api.bilibili.com/x/player/v2" +
                                                "?bvid=$bvid&cid=$cid",
                                        referer = "https://www.bilibili.com/",
                                        cookieHeader = cookie,
                                )
                                if (p2 != null) {
                                        val (u2, l2) = pickBiliSubUrl(p2)
                                        if (u2 != null) subUrl = u2
                                        if (l2) locked = true
                                }
                        }
                }
                if (subUrl != null) {
                        val sj = httpGet(
                                subUrl,
                                referer = "https://www.bilibili.com/",
                        )
                        if (sj != null && convertBiliJsonToLrc(
                                        sj,
                                        trackFileName,
                                        overwrite = true,
                                )
                        ) {
                                return Pair(true, false)
                        }
                }
                return Pair(false, locked)
        }

        private fun extractBiliCidFromView(viewJson: String, page: Int): Long {
                return runCatching {
                        val data = JSONObject(viewJson).optJSONObject("data")
                                ?: return@runCatching 0L
                        if (page > 1) {
                                val pages = data.optJSONArray("pages")
                                if (pages != null) {
                                        for (i in 0 until pages.length()) {
                                                val p = pages.optJSONObject(i) ?: continue
                                                if (p.optInt("page", 0) == page) {
                                                        val cid = p.optLong("cid", 0L)
                                                        if (cid > 0L) return@runCatching cid
                                                }
                                        }
                                }
                        }
                        data.optLong("cid", 0L)
                }.getOrDefault(0L)
        }

        private fun tryFetchBiliSubBySearch(
                query: String,
                trackFileName: String,
        ): Pair<Boolean, Boolean> {
                val enc = URLEncoder.encode(query, "UTF-8")
                val cookie = loadBiliCookieHeader()
                val body = httpGet(
                        "https://api.bilibili.com/x/web-interface/search/type" +
                                "?search_type=video&keyword=$enc",
                        referer = "https://www.bilibili.com/",
                        cookieHeader = cookie,
                ) ?: return Pair(false, false)
                var lockedAny = false
                val bvids = ArrayList<String>(3)
                runCatching {
                        val res = JSONObject(body)
                                .optJSONObject("data")
                                ?.optJSONArray("result") ?: return@runCatching
                        for (i in 0 until minOf(3, res.length())) {
                                val bv = res.optJSONObject(i)
                                        ?.optString("bvid", "")
                                        .orEmpty()
                                if (bv.startsWith("BV") && bv.length == 12) {
                                        bvids.add(bv)
                                }
                        }
                }
                for (bv in bvids) {
                        val (hit, locked) = tryFetchBiliSubByBvid(
                                bv,
                                1,
                                trackFileName,
                        )
                        if (locked) lockedAny = true
                        if (hit) {
                                setTrackSource(
                                        trackFileName,
                                        "https://www.bilibili.com/video/$bv",
                                )
                                return Pair(true, false)
                        }
                }
                return Pair(false, lockedAny)
        }

        private fun tryFetchYouTubeCaptions(srcUrl: String, dst: File): Boolean {
                val vid = Regex("""(?:youtu\.be/|v=|shorts/)([0-9A-Za-z_-]{11})""")
                        .find(srcUrl)?.groupValues?.get(1) ?: return false
                val html = httpGet(
                        "https://www.youtube.com/watch?v=$vid",
                        referer = "https://www.youtube.com/",
                ) ?: return false
                val idx = html.indexOf("\"captionTracks\"")
                if (idx < 0) return false
                val arrStart = html.indexOf('[', idx)
                val arrEnd = if (arrStart >= 0) {
                        VideoImporter.findMatchingBracket(html, arrStart, '[', ']')
                } else {
                        -1
                }
                if (arrEnd <= arrStart) return false
                val arrJson = html.substring(arrStart, arrEnd + 1)
                var bestBase: String? = null
                var bestPrio = 999
                runCatching {
                        val arr = JSONArray(arrJson)
                        for (i in 0 until arr.length()) {
                                val obj = arr.optJSONObject(i) ?: continue
                                val base = obj.optString("baseUrl", "")
                                val lang = obj.optString("languageCode", "")
                                if (base.startsWith("https://")) {
                                        val pr = biliLangPriority(lang)
                                        if (pr < bestPrio) {
                                                bestPrio = pr
                                                bestBase = base
                                        }
                                }
                        }
                }
                val capUrl = bestBase?.let {
                        if ("fmt=" in it) it else "$it&fmt=vtt"
                } ?: return false
                val vtt = httpGet(capUrl, referer = "https://www.youtube.com/")
                        ?: return false
                return convertSrtTextToLrc(vtt, dst)
        }

        private fun normalizeTitle(s: String): String {
                val sb = StringBuilder(s.length)
                for (ch in s) {
                        if (ch.code > 0x20 && ch !in "()[]【】（）-—_·.,!?\"'") {
                                sb.append(ch.lowercaseChar())
                        }
                }
                return sb.toString()
        }

        private fun isTitleRelevant(query: String, songName: String): Boolean {
                val ql = normalizeTitle(query)
                val nl = normalizeTitle(songName)
                if (ql.isEmpty() || nl.isEmpty()) return false
                if (ql in nl || nl in ql) return true
                if (ql.length >= 2 && nl.length >= 2) {
                        for (i in 0 until nl.length - 1) {
                                if (ql.contains(nl.substring(i, i + 2))) {
                                        return true
                                }
                        }
                }
                return false
        }

        private fun tryFetchNetEase(query: String, dst: File): Pair<Int, Int> {
                val enc = URLEncoder.encode(query, "UTF-8")
                val sbody = httpGet(
                        "https://music.163.com/api/search/get/web" +
                                "?s=$enc&type=1&limit=5",
                        referer = "https://music.163.com/",
                ) ?: return Pair(0, 0)
                val primaryIds = ArrayList<Long>(5)
                val fallbackIds = ArrayList<Long>(5)
                val qLower = query.lowercase()
                val wantsInst = "instrumental" in qLower || "伴奏" in query || "纯音乐" in query
                runCatching {
                        val songs = JSONObject(sbody)
                                .optJSONObject("result")
                                ?.optJSONArray("songs") ?: return@runCatching
                        for (i in 0 until minOf(5, songs.length())) {
                                val obj = songs.optJSONObject(i) ?: continue
                                val id = obj.optLong("id", 0L)
                                if (id <= 0L) continue
                                val rawName = obj.optString("name", "")
                                if (!isTitleRelevant(query, rawName)) continue
                                val nm = rawName.lowercase()
                                val isInst = "instrumental" in nm || "伴奏" in nm || "纯音乐" in nm
                                if (!wantsInst && isInst) {
                                        fallbackIds.add(id)
                                } else {
                                        primaryIds.add(id)
                                }
                        }
                }
                for (id in (primaryIds + fallbackIds)) {
                        val lbody = httpGet(
                                "https://music.163.com/api/song/lyric" +
                                        "?os=pc&id=$id&lv=-1&kv=-1&tv=-1",
                                referer = "https://music.163.com/",
                        ) ?: continue
                        val (lyric, tlyric) = runCatching {
                                val root = JSONObject(lbody)
                                val l = root.optJSONObject("lrc")
                                        ?.optString("lyric", "").orEmpty()
                                val t = root.optJSONObject("tlyric")
                                        ?.optString("lyric", "").orEmpty()
                                Pair(l, t)
                        }.getOrNull() ?: continue
                        if (lyric.isBlank()) continue
                        val parsed = parseLrcText(lyric)
                        if (parsed.size < 3) continue
                        val (mergedText, transCount) = if (tlyric.isNotBlank()) {
                                mergeTlyric(lyric, parsed, tlyric)
                        } else {
                                Pair(lyric, 0)
                        }
                        if (writeLrcAtomic(dst, mergedText)) {
                                return Pair(parsed.size, transCount)
                        }
                }
                return Pair(0, 0)
        }

        private fun mergeTlyric(
                rawOrig: String,
                orig: List<LyricLine>,
                tlyricText: String,
        ): Pair<String, Int> {
                val tLines = parseLrcText(tlyricText)
                if (tLines.isEmpty()) return Pair(rawOrig, 0)
                var merged = 0
                val out = orig.map { ln ->
                        if (ln.trans.isNotEmpty() || ln.text.isBlank()) return@map ln
                        var bestDiff = 201L
                        var bestText = ""
                        for (tl in tLines) {
                                if (tl.text.isBlank()) continue
                                val diff = kotlin.math.abs(tl.timeMs - ln.timeMs)
                                if (diff < bestDiff) {
                                        bestDiff = diff
                                        bestText = tl.text
                                        if (diff == 0L) break
                                }
                        }
                        if (bestText.isNotEmpty() && bestText != ln.text) {
                                merged++
                                ln.copy(trans = bestText)
                        } else {
                                ln
                        }
                }
                return Pair(
                        if (merged > 0) injectTranslationsIntoRawLrc(rawOrig, out) else rawOrig,
                        merged,
                )
        }

        private fun serializeBilingual(lines: List<LyricLine>): String {
                val sb = StringBuilder(lines.size * 64)
                for (ln in lines) {
                        val ms = ln.timeMs.coerceAtLeast(0L)
                        val mins = ms / 60_000L
                        val secs = (ms / 1000L) % 60L
                        val rem = ms % 1000L
                        sb.append(String.format("[%02d:%02d.%03d]%s", mins, secs, rem, ln.text))
                        if (ln.trans.isNotEmpty()) {
                                sb.append(" // ").append(ln.trans)
                        }
                        sb.append('\n')
                }
                return sb.toString()
        }

        private fun hasCjkHanzi(s: String): Boolean =
                s.any { it in '\u4E00'..'\u9FFF' }

        private fun isMetaLyricLine(s: String): Boolean {
                val t = s.trim()
                if (t.isEmpty()) return true
                if (t.contains("作词") || t.contains("作曲") || t.contains("编曲") ||
                        t.contains("混音") || t.contains("母带") || t.contains("制作人") ||
                        t.contains("翻译") || t.contains("演唱")
                ) return true
                return t.startsWith("Lyric") || t.startsWith("Composer") ||
                        t.startsWith("Arrang") || t.startsWith("Vocal")
        }

        private fun detectForeignLang(lines: List<LyricLine>): String? {
                var total = 0
                var foreign = 0
                var jaHits = 0
                var koHits = 0
                var enHits = 0
                for (ln in lines) {
                        val txt = ln.text
                        if (isMetaLyricLine(txt)) continue
                        total++
                        val hasCjk = hasCjkHanzi(txt)
                        val hasJa = txt.any { it in '\u3040'..'\u30FF' }
                        val hasKo = txt.any {
                                it in '\uAC00'..'\uD7AF' || it in '\u1100'..'\u11FF'
                        }
                        val hasEn = txt.any { it in 'a'..'z' || it in 'A'..'Z' }
                        if (hasCjk && !hasJa && !hasKo) continue
                        when {
                                hasJa -> { foreign++; jaHits++ }
                                hasKo -> { foreign++; koHits++ }
                                hasEn && !hasCjk -> { foreign++; enHits++ }
                        }
                }
                if (foreign < 3 || total <= 0 || foreign * 10 < total * 5) return null
                return when {
                        jaHits >= koHits && jaHits >= enHits && jaHits > 0 -> "ja"
                        koHits >= jaHits && koHits >= enHits && koHits > 0 -> "ko"
                        else -> "en"
                }
        }

        private fun translateBatchMyMemory(lang: String, joined: String): String? {
                val enc = URLEncoder.encode(joined, "UTF-8")
                val url = "https://api.mymemory.translated.net/get?q=$enc&langpair=$lang%7Czh-CN"
                val body = httpGet(url) ?: return null
                return runCatching {
                        val txt = JSONObject(body)
                                .optJSONObject("responseData")
                                ?.optString("translatedText", "").orEmpty()
                        if (txt.isBlank() ||
                                txt.contains("MYMEMORY WARNING") ||
                                txt.contains("PLEASE SELECT TWO DISTINCT") ||
                                txt.contains("QUERY LENGTH LIMIT")
                        ) null else txt
                }.getOrNull()
        }

        private fun shouldTranslateLine(txt: String, lang: String): Boolean {
                if (txt.isBlank() || isMetaLyricLine(txt)) return false
                val hasCjk = hasCjkHanzi(txt)
                val hasJa = txt.any { it in '\u3040'..'\u30FF' }
                val hasKo = txt.any {
                        it in '\uAC00'..'\uD7AF' || it in '\u1100'..'\u11FF'
                }
                val hasEn = txt.any { it in 'a'..'z' || it in 'A'..'Z' }
                return when (lang) {
                        "ja" -> hasJa
                        "ko" -> hasKo && !hasJa
                        else -> hasEn && !hasCjk && !hasJa && !hasKo
                }
        }

        private fun stripInlineElrc(raw: String): String {
                val sb = StringBuilder(raw.length)
                var inTag = false
                for (ch in raw) {
                        if (ch == '<') {
                                inTag = true
                                continue
                        }
                        if (inTag) {
                                if (ch == '>') inTag = false
                                continue
                        }
                        sb.append(ch)
                }
                return sb.toString().trim()
        }

        private fun parseRawLrcTsMs(tag: String): Long? {
                val inner = tag.trim()
                val colon = inner.indexOf(':')
                if (colon <= 0) return null
                val mins = inner.substring(0, colon).toLongOrNull() ?: return null
                val rest = inner.substring(colon + 1)
                val dot = rest.indexOfFirst { it == '.' || it == ':' }
                val secs = (if (dot >= 0) rest.substring(0, dot) else rest).toLongOrNull() ?: return null
                var ms = 0L
                if (dot >= 0) {
                        val f = rest.substring(dot + 1).take(3).filter { it.isDigit() }
                        if (f.isNotEmpty()) {
                                ms = when (f.length) {
                                        1 -> f.toLong() * 100L
                                        2 -> f.toLong() * 10L
                                        else -> f.toLong()
                                }
                        }
                }
                return mins * 60_000L + secs * 1000L + ms
        }

        private fun injectTranslationsIntoRawLrc(
                rawLrc: String,
                lines: List<LyricLine>,
        ): String {
                if (lines.none { it.trans.isNotEmpty() && it.text.isNotEmpty() }) return rawLrc
                val used = BooleanArray(lines.size)
                val sb = StringBuilder(rawLrc.length + 1024)
                val parts = rawLrc.split('\n')
                for (idx in parts.indices) {
                        val rawLine = parts[idx]
                        val hadCr = rawLine.endsWith('\r')
                        val line = if (hadCr) rawLine.dropLast(1) else rawLine
                        var tr: String? = null
                        if (line.startsWith('[')) {
                                var pos = 0
                                var hasTs = false
                                var rawTs: Long? = null
                                while (pos < line.length && line[pos] == '[') {
                                        val rb = line.indexOf(']', pos)
                                        if (rb <= pos + 1 || !line[pos + 1].isDigit()) break
                                        if (rawTs == null) {
                                                rawTs = parseRawLrcTsMs(line.substring(pos + 1, rb))
                                        }
                                        hasTs = true
                                        pos = rb + 1
                                }
                                if (hasTs && pos < line.length) {
                                        val body = line.substring(pos)
                                        if (!body.contains(" // ")) {
                                                val clean = stripInlineElrc(body)
                                                var best = -1
                                                var bestDiff = Long.MAX_VALUE
                                                for (k in lines.indices) {
                                                        val ln = lines[k]
                                                        if (used[k] || ln.trans.isEmpty() || ln.text != clean) {
                                                                continue
                                                        }
                                                        if (rawTs != null) {
                                                                val d = kotlin.math.abs(ln.timeMs - rawTs)
                                                                if (d < bestDiff) {
                                                                        bestDiff = d
                                                                        best = k
                                                                }
                                                        } else {
                                                                best = k
                                                                break
                                                        }
                                                }
                                                if (best >= 0) {
                                                        used[best] = true
                                                        tr = lines[best].trans
                                                }
                                        }
                                }
                        }
                        sb.append(line)
                        if (!tr.isNullOrEmpty()) {
                                sb.append(" // ").append(tr)
                        }
                        if (hadCr) sb.append('\r')
                        if (idx < parts.lastIndex) sb.append('\n')
                }
                return sb.toString()
        }

        private fun ensureBilingualFile(dst: File): Int {
                if (!dst.isFile) return 0
                val raw = runCatching { dst.readText(Charsets.UTF_8) }.getOrNull() ?: return 0
                val lines = parseLrcText(raw).toMutableList()
                if (lines.isEmpty()) return 0
                val lang = detectForeignLang(lines) ?: return 0
                if (lines.none { it.trans.isEmpty() && shouldTranslateLine(it.text, lang) }) {
                        return 0
                }
                var i = 0
                var chunksDone = 0
                var totalTr = 0
                while (i < lines.size && chunksDone < 25) {
                        val idxs = ArrayList<Int>(10)
                        val chunk = StringBuilder()
                        var bytes = 0
                        while (i < lines.size && idxs.size < 10) {
                                val txt = lines[i].text
                                if (txt.isBlank() || lines[i].trans.isNotEmpty() ||
                                        !shouldTranslateLine(txt, lang)
                                ) {
                                        i++
                                        continue
                                }
                                val blen = txt.toByteArray(Charsets.UTF_8).size
                                if (idxs.isNotEmpty() && bytes + blen + 1 > 340) break
                                if (idxs.isNotEmpty()) {
                                        chunk.append('\n')
                                        bytes++
                                }
                                chunk.append(txt)
                                bytes += blen
                                idxs.add(i++)
                        }
                        if (idxs.isEmpty()) break
                        chunksDone++
                        val translated = translateBatchMyMemory(lang, chunk.toString()) ?: continue
                        val parts = translated.split('\n').map { it.trimEnd('\r').trim() }
                        if (parts.size == idxs.size) {
                                for (k in idxs.indices) {
                                        val tr = parts[k]
                                        val idx = idxs[k]
                                        if (tr.isNotEmpty() && tr != lines[idx].text) {
                                                lines[idx] = lines[idx].copy(trans = tr)
                                                totalTr++
                                        }
                                }
                        }
                }
                if (totalTr > 0) {
                        val merged = injectTranslationsIntoRawLrc(raw, lines)
                        if (writeLrcAtomic(dst, merged)) return totalTr
                }
                return 0
        }

        private fun tryFetchLrclib(query: String, dst: File): Int {
                val enc = URLEncoder.encode(query, "UTF-8")
                val body = httpGet("https://lrclib.net/api/search?q=$enc")
                        ?: return 0
                val lrc = pickSyncedLyricsFromJson(body) ?: return 0
                val parsed = parseLrcText(lrc)
                if (parsed.size < 3) return 0
                return if (writeLrcAtomic(dst, lrc)) parsed.size else 0
        }

        private fun httpGet(
                urlStr: String,
                referer: String? = null,
                cookieHeader: String? = null,
        ): String? {
                if (!urlStr.startsWith("https://")) {
                        return null
                }
                val uri = runCatching { URI(urlStr) }.getOrNull() ?: return null
                val host = uri.host.orEmpty()
                if (uri.rawUserInfo != null || !SafeFileOps.isPublicHost(host)) {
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
                                "Mozilla/5.0 (Linux; Android 15) AppleWebKit/537.36 " +
                                        "(KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36",
                        )
                        conn.setRequestProperty("Accept-Encoding", "gzip")
                        if (!referer.isNullOrBlank()) {
                                conn.setRequestProperty("Referer", referer)
                        }
                        if (!cookieHeader.isNullOrBlank()) {
                                conn.setRequestProperty("Cookie", cookieHeader)
                        }
                        if (conn.responseCode !in 200..299) {
                                return null
                        }
                        val raw = conn.inputStream
                        val ins = if (conn.contentEncoding.equals("gzip", true)) {
                                GZIPInputStream(raw)
                        } else {
                                raw
                        }
                        ins.use {
                                SafeFileOps.readTextBounded(
                                        it,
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
                private val ELRC_WORD_TAG = Regex("<(\\d+):(\\d{1,2})(?:[.:](\\d{1,3}))?>")
                private val OFFSET_TAG = Regex("^\\[offset:\\s*([+-]?\\d+)\\s*\\]", RegexOption.IGNORE_CASE)

                private fun stripElrcWords(raw: String, offsetMs: Long): Pair<String, List<LyricWord>> {
                        if (!raw.contains('<')) return Pair(raw, emptyList())
                        val sb = StringBuilder(raw.length)
                        val words = ArrayList<LyricWord>()
                        var cursor = 0
                        for (m in ELRC_WORD_TAG.findAll(raw)) {
                                if (m.range.first > cursor) {
                                        sb.append(raw, cursor, m.range.first)
                                }
                                val min = m.groupValues[1].toLongOrNull()
                                val sec = m.groupValues[2].toLongOrNull()
                                if (min != null && sec != null &&
                                        min in 0L..99_999L && sec in 0L..99L &&
                                        words.size < 48
                                ) {
                                        val fracRaw = m.groupValues[3]
                                        val ms = when (fracRaw.length) {
                                                0 -> 0L
                                                1 -> (fracRaw.toLongOrNull() ?: 0L) * 100L
                                                2 -> (fracRaw.toLongOrNull() ?: 0L) * 10L
                                                else -> fracRaw.take(3).toLongOrNull() ?: 0L
                                        }
                                        val tMs = (min * 60_000L + sec * 1000L + ms - offsetMs)
                                                .coerceAtLeast(0L)
                                        words.add(LyricWord(timeMs = tMs, charPos = sb.length))
                                }
                                cursor = m.range.last + 1
                        }
                        if (cursor < raw.length) {
                                sb.append(raw, cursor, raw.length)
                        }
                        return Pair(sb.toString().trim(), words)
                }

                fun lineProgress(lines: List<LyricLine>, idx: Int, posMs: Long): Float {
                        if (idx !in lines.indices) return 0f
                        val ln = lines[idx]
                        val nextMs = lines.getOrNull(idx + 1)?.timeMs ?: (ln.timeMs + 4000L)
                        val endMs = if (nextMs > ln.timeMs + 100L) nextMs else (ln.timeMs + 3000L)
                        if (posMs <= ln.timeMs) return 0f
                        if (posMs >= endMs) return 1f
                        if (ln.words.isNotEmpty() && ln.text.isNotEmpty()) {
                                val tlen = ln.text.length.toFloat()
                                for (k in ln.words.indices) {
                                        val t0 = ln.words[k].timeMs
                                        val t1 = ln.words.getOrNull(k + 1)?.timeMs ?: endMs
                                        val p0 = ln.words[k].charPos
                                        val p1 = ln.words.getOrNull(k + 1)?.charPos ?: ln.text.length
                                        if (posMs < t0) return (p0 / tlen).coerceIn(0f, 1f)
                                        if (posMs <= t1) {
                                                val f = if (t1 > t0) (posMs - t0).toFloat() / (t1 - t0) else 1f
                                                return ((p0 + (p1 - p0) * f) / tlen).coerceIn(0f, 1f)
                                        }
                                }
                                return 1f
                        }
                        return ((posMs - ln.timeMs).toFloat() / (endMs - ln.timeMs)).coerceIn(0f, 1f)
                }

                fun parseOffsetMs(raw: String): Int {
                        val cleaned = raw.removePrefix("\uFEFF")
                        for (line in cleaned.lineSequence()) {
                                val m = OFFSET_TAG.find(line.trim()) ?: continue
                                return (m.groupValues[1].toIntOrNull() ?: 0)
                                        .coerceIn(-60_000, 60_000)
                        }
                        return 0
                }

                fun parseLrcText(raw: String): List<LyricLine> {
                        val cleaned = raw.removePrefix("\uFEFF")
                        val offsetMs = parseOffsetMs(cleaned).toLong()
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
                                val sepIdx = lyric.indexOf(" // ")
                                val mainTxt = if (sepIdx > 0 && sepIdx + 4 < lyric.length) {
                                        lyric.substring(0, sepIdx).trim()
                                } else {
                                        lyric
                                }
                                val inlineTrans = if (sepIdx > 0 && sepIdx + 4 < lyric.length) {
                                        lyric.substring(sepIdx + 4).trim()
                                } else {
                                        ""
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
                                        val rawMs = min * 60_000L + sec * 1000L + ms
                                        val (cleanMain, words) = stripElrcWords(mainTxt, offsetMs)
                                        out.add(
                                                LyricLine(
                                                        timeMs = (rawMs - offsetMs).coerceAtLeast(0L),
                                                        text = cleanMain,
                                                        trans = inlineTrans,
                                                        words = words,
                                                ),
                                        )
                                }
                        }
                        out.sortBy { it.timeMs }
                        // 合并同时间戳（<= 20ms）的原文与译文双行
                        val merged = ArrayList<LyricLine>(out.size)
                        for (ln in out) {
                                val prev = merged.lastOrNull()
                                if (prev != null &&
                                        prev.trans.isEmpty() &&
                                        ln.trans.isEmpty() &&
                                        kotlin.math.abs(ln.timeMs - prev.timeMs) <= 20L &&
                                        ln.text != prev.text
                                ) {
                                        merged[merged.lastIndex] = prev.copy(trans = ln.text)
                                } else {
                                        merged.add(ln)
                                }
                        }
                        return merged
                }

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
