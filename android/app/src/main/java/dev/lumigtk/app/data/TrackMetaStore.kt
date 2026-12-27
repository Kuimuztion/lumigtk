/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import java.io.File

data class TrackStatRecord(
        val fileName: String,
        val playCount: Int,
        val listenSec: Long,
        val lastPlayedEpoch: Long,
)

data class ListeningStatsSummary(
        val totalPlays: Long,
        val totalListenSec: Long,
        val trackedSongs: Int,
        val topTracks: List<TrackStatRecord>,
)

/**
 * 曲目自定义标签（tags.tsv）与纯本地听歌统计（stats.tsv）存储。
 * 与 Windows / Linux 端 TSV 格式完全一致，支持跨端迁移与局域网同步合并。
 */
class TrackMetaStore(private val context: Context) {
        private val lock = Any()

        private fun tagsFile(): File = File(context.filesDir, "tags.tsv")
        private fun statsFile(): File = File(context.filesDir, "stats.tsv")

        fun getTags(trackFileName: String): String {
                if (trackFileName.isEmpty()) return ""
                synchronized(lock) {
                        return loadTagsLocked()[trackFileName].orEmpty()
                }
        }

        fun setTags(trackFileName: String, rawTags: String): Boolean {
                if (trackFileName.isEmpty()) return false
                val norm = normalizeTags(rawTags)
                synchronized(lock) {
                        val map = loadTagsLocked()
                        if (norm.isEmpty()) map.remove(trackFileName)
                        else map[trackFileName] = norm
                        return saveTagsLocked(map)
                }
        }

        fun trackHasTag(trackFileName: String, tag: String): Boolean {
                if (tag.isBlank()) return true
                val csv = getTags(trackFileName)
                if (csv.isEmpty()) return false
                return csv.split(',').any { it.equals(tag.trim(), ignoreCase = true) }
        }

        fun loadAllTagsMap(): Map<String, String> {
                synchronized(lock) {
                        return LinkedHashMap(loadTagsLocked())
                }
        }

        fun loadAllStatsMap(): Map<String, TrackStatRecord> {
                synchronized(lock) {
                        return LinkedHashMap(loadStatsLocked())
                }
        }

        fun mergeTagsTsv(tsvText: String): Int {
                if (tsvText.isBlank()) return 0
                var added = 0
                synchronized(lock) {
                        val map = loadTagsLocked()
                        tsvText.lineSequence().forEach { line ->
                                if (line.isBlank() || line.startsWith("#")) return@forEach
                                val tab = line.indexOf('\t')
                                if (tab > 0 && tab + 1 < line.length) {
                                        val fn = line.substring(0, tab).trim()
                                        val tags = normalizeTags(line.substring(tab + 1))
                                        if (SafeFileOps.isSafeBaseName(fn) &&
                                                tags.isNotEmpty() &&
                                                !map.containsKey(fn)
                                        ) {
                                                map[fn] = tags
                                                added++
                                        }
                                }
                        }
                        if (added > 0) saveTagsLocked(map)
                }
                return added
        }

        fun recordPlay(trackFileName: String, addPlay: Boolean, addSec: Long) {
                if (trackFileName.isEmpty() || (!addPlay && addSec <= 0L)) return
                synchronized(lock) {
                        val map = loadStatsLocked()
                        val old = map[trackFileName]
                        val now = System.currentTimeMillis() / 1000L
                        val updated = TrackStatRecord(
                                fileName = trackFileName,
                                playCount = (old?.playCount ?: 0) + (if (addPlay) 1 else 0),
                                listenSec = (old?.listenSec ?: 0L) + addSec.coerceAtLeast(0L),
                                lastPlayedEpoch = now,
                        )
                        map[trackFileName] = updated
                        saveStatsLocked(map)
                }
        }

        fun getSummary(): ListeningStatsSummary {
                synchronized(lock) {
                        val all = loadStatsLocked().values.toList()
                        val totalPlays = all.sumOf { it.playCount.toLong() }
                        val totalSec = all.sumOf { it.listenSec }
                        val top = all.sortedWith(
                                compareByDescending<TrackStatRecord> { it.playCount }
                                        .thenByDescending { it.listenSec },
                        ).take(10)
                        return ListeningStatsSummary(
                                totalPlays = totalPlays,
                                totalListenSec = totalSec,
                                trackedSongs = all.size,
                                topTracks = top,
                        )
                }
        }

        fun onTrackRenamed(oldFileName: String, newFileName: String) {
                if (oldFileName.isEmpty() || newFileName.isEmpty() || oldFileName == newFileName) {
                        return
                }
                synchronized(lock) {
                        val tmap = loadTagsLocked()
                        val tv = tmap.remove(oldFileName)
                        if (tv != null) {
                                tmap[newFileName] = tv
                                saveTagsLocked(tmap)
                        }
                        val smap = loadStatsLocked()
                        val sv = smap.remove(oldFileName)
                        if (sv != null) {
                                smap[newFileName] = sv.copy(fileName = newFileName)
                                saveStatsLocked(smap)
                        }
                }
        }

        fun onTrackDeleted(trackFileName: String) {
                if (trackFileName.isEmpty()) return
                synchronized(lock) {
                        val tmap = loadTagsLocked()
                        if (tmap.remove(trackFileName) != null) saveTagsLocked(tmap)
                        val smap = loadStatsLocked()
                        if (smap.remove(trackFileName) != null) saveStatsLocked(smap)
                }
        }

        private fun loadTagsLocked(): MutableMap<String, String> {
                val out = LinkedHashMap<String, String>()
                val f = tagsFile()
                if (!f.isFile) return out
                runCatching {
                        f.readLines(Charsets.UTF_8).forEach { line ->
                                if (line.isBlank() || line.startsWith("#")) return@forEach
                                val tab = line.indexOf('\t')
                                if (tab > 0 && tab + 1 < line.length) {
                                        val k = line.substring(0, tab)
                                        val v = normalizeTags(line.substring(tab + 1))
                                        if (k.isNotEmpty() && v.isNotEmpty()) out[k] = v
                                }
                        }
                }
                return out
        }

        private fun saveTagsLocked(map: Map<String, String>): Boolean {
                val dst = tagsFile()
                val tmp = File(context.filesDir, "tags.tsv.tmp")
                val sb = StringBuilder("# lumigtk-tags v1\n")
                map.forEach { (k, v) -> sb.append(k).append('\t').append(v).append('\n') }
                return runCatching {
                        tmp.writeText(sb.toString(), Charsets.UTF_8)
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                        true
                }.onFailure { tmp.delete() }.getOrDefault(false)
        }

        private fun loadStatsLocked(): MutableMap<String, TrackStatRecord> {
                val out = LinkedHashMap<String, TrackStatRecord>()
                val f = statsFile()
                if (!f.isFile) return out
                runCatching {
                        f.readLines(Charsets.UTF_8).forEach { line ->
                                if (line.isBlank() || line.startsWith("#")) return@forEach
                                val cols = line.split('\t')
                                if (cols.size >= 3 && cols[0].isNotEmpty()) {
                                        out[cols[0]] = TrackStatRecord(
                                                fileName = cols[0],
                                                playCount = cols[1].toIntOrNull() ?: 0,
                                                listenSec = cols[2].toLongOrNull() ?: 0L,
                                                lastPlayedEpoch = cols.getOrNull(3)?.toLongOrNull() ?: 0L,
                                        )
                                }
                        }
                }
                return out
        }

        private fun saveStatsLocked(map: Map<String, TrackStatRecord>) {
                val dst = statsFile()
                val tmp = File(context.filesDir, "stats.tsv.tmp")
                val sb = StringBuilder("# lumigtk-stats v1\n")
                map.values.forEach { r ->
                        sb.append(r.fileName).append('\t')
                                .append(r.playCount).append('\t')
                                .append(r.listenSec).append('\t')
                                .append(r.lastPlayedEpoch).append('\n')
                }
                val ok = runCatching {
                        tmp.writeText(sb.toString(), Charsets.UTF_8)
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                }.isSuccess
                if (!ok) tmp.delete()
        }

        companion object {
                fun normalizeTags(raw: String): String {
                        val sep = raw.replace('，', ',').replace('、', ',')
                                .replace('\t', ',').replace('\n', ',')
                        val seen = LinkedHashSet<String>()
                        val result = ArrayList<String>(8)
                        for (part in sep.split(',')) {
                                val t = part.trim().trimStart('#').trim()
                                if (t.isEmpty()) continue
                                val key = t.lowercase()
                                if (seen.add(key)) {
                                        result.add(t.take(40))
                                        if (result.size >= 8) break
                                }
                        }
                        return result.joinToString(",")
                }
        }
}
