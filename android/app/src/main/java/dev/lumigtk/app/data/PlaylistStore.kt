/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.Uri
import dev.lumigtk.app.model.HomeCardKind
import dev.lumigtk.app.model.PlaylistItem
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.UUID

/**
 * 自定义歌单、我的收藏与首页三大入口封面持久化仓库（跨升级无损保留）：
 * - playlists.json：歌单名称、封面文件名、曲目顺序；
 * - favorites.json：收藏曲目文件名列表；
 * - home_covers.json：首页“歌单/收藏/曲库”大封面自定义图；
 * - 替换或删除封面时立刻清理旧文件，未引用残留文件纳入设置页“清缓存”统计。
 */
class PlaylistStore(private val context: Context) {
        private val lock = Any()

        fun playlistsDir(): File {
                return File(context.filesDir, "playlists").apply { mkdirs() }
        }

        private fun playlistsFile(): File {
                return File(context.filesDir, "playlists.json")
        }

        private fun favoritesFile(): File {
                return File(context.filesDir, "favorites.json")
        }

        private fun homeCoversFile(): File {
                return File(context.filesDir, "home_covers.json")
        }

        fun loadPlaylists(): List<PlaylistItem> {
                synchronized(lock) {
                        val f = playlistsFile()
                        if (!f.isFile) {
                                return emptyList()
                        }
                        val dir = playlistsDir()
                        return runCatching {
                                val arr = JSONArray(f.readText(Charsets.UTF_8))
                                val out = ArrayList<PlaylistItem>(arr.length())
                                for (i in 0 until arr.length()) {
                                        val obj = arr.optJSONObject(i) ?: continue
                                        val id = obj.optString("id", "")
                                        val name = obj.optString("name", "")
                                        if (id.isEmpty() || name.isEmpty()) {
                                                continue
                                        }
                                        val cf = obj.optString("cover", "")
                                        val safeCover = SafeFileOps.safeChildFile(
                                                dir,
                                                cf,
                                        )
                                        val cp = if (safeCover != null &&
                                                safeCover.isFile
                                        ) {
                                                safeCover.absolutePath
                                        } else {
                                                ""
                                        }
                                        val tArr = obj.optJSONArray("tracks")
                                        val tracks = ArrayList<String>()
                                        if (tArr != null) {
                                                for (j in 0 until tArr.length()) {
                                                        val t = tArr.optString(j, "")
                                                        if (t.isNotEmpty()) {
                                                                tracks.add(t)
                                                        }
                                                }
                                        }
                                        out.add(PlaylistItem(id, name, cp, tracks))
                                }
                                out
                        }.getOrDefault(emptyList())
                }
        }

        fun savePlaylists(items: List<PlaylistItem>) {
                synchronized(lock) {
                        val arr = JSONArray()
                        for (pl in items) {
                                val obj = JSONObject()
                                obj.put("id", pl.id)
                                obj.put("name", pl.name)
                                val cf = if (pl.coverPath.isNotEmpty()) {
                                        File(pl.coverPath).name
                                } else {
                                        ""
                                }
                                obj.put("cover", cf)
                                val tArr = JSONArray()
                                pl.trackNames.forEach { tArr.put(it) }
                                obj.put("tracks", tArr)
                                arr.put(obj)
                        }
                        atomicWrite(playlistsFile(), arr.toString())
                }
        }

        fun createPlaylist(
                @Suppress("UNUSED_PARAMETER") current: List<PlaylistItem>,
                rawName: String,
        ): Pair<List<PlaylistItem>, PlaylistItem?> {
                synchronized(lock) {
                        val latest = loadPlaylists()
                        val name = rawName.trim().take(64)
                        if (name.isEmpty()) {
                                return Pair(latest, null)
                        }
                        val id = UUID.randomUUID().toString()
                                .replace("-", "").take(12)
                        val item = PlaylistItem(id = id, name = name)
                        val updated = latest + item
                        savePlaylists(updated)
                        return Pair(updated, item)
                }
        }

        fun renamePlaylist(
                @Suppress("UNUSED_PARAMETER") current: List<PlaylistItem>,
                id: String,
                rawName: String,
        ): List<PlaylistItem>? {
                synchronized(lock) {
                        val name = rawName.trim().take(64)
                        if (name.isEmpty()) {
                                return null
                        }
                        val latest = loadPlaylists()
                        val updated = latest.map {
                                if (it.id == id) it.copy(name = name) else it
                        }
                        savePlaylists(updated)
                        return updated
                }
        }

        fun deletePlaylist(
                @Suppress("UNUSED_PARAMETER") current: List<PlaylistItem>,
                id: String,
        ): List<PlaylistItem> {
                synchronized(lock) {
                        val latest = loadPlaylists()
                        val victim = latest.firstOrNull { it.id == id }
                        val updated = latest.filterNot { it.id == id }
                        savePlaylists(updated)
                        if (victim != null && victim.coverPath.isNotEmpty()) {
                                deleteOwnedImageIfUnused(
                                        victim.coverPath,
                                        updated,
                                )
                        }
                        return updated
                }
        }

        fun setPlaylistCover(
                @Suppress("UNUSED_PARAMETER") current: List<PlaylistItem>,
                id: String,
                uri: Uri,
        ): List<PlaylistItem>? {
                val dst = saveUriImageDedup(uri, "pl", maxDim = 640)
                        ?: return null
                synchronized(lock) {
                        val latest = loadPlaylists()
                        val target = latest.firstOrNull { it.id == id }
                        if (target == null) {
                                deleteOwnedImageIfUnused(
                                        dst.absolutePath,
                                        latest,
                                )
                                return null
                        }
                        val oldPath = target.coverPath
                        val updated = latest.map {
                                if (it.id == id) {
                                        it.copy(coverPath = dst.absolutePath)
                                } else {
                                        it
                                }
                        }
                        savePlaylists(updated)
                        if (oldPath.isNotEmpty() && oldPath != dst.absolutePath) {
                                deleteOwnedImageIfUnused(oldPath, updated)
                        }
                        return updated
                }
        }

        fun addTracksToPlaylist(
                @Suppress("UNUSED_PARAMETER") current: List<PlaylistItem>,
                playlistId: String,
                trackNames: List<String>,
        ): Pair<List<PlaylistItem>, Int> {
                synchronized(lock) {
                        val latest = loadPlaylists()
                        var added = 0
                        val updated = latest.map { pl ->
                                if (pl.id != playlistId) {
                                        pl
                                } else {
                                        val next = pl.trackNames.toMutableList()
                                        val existing = next.toHashSet()
                                        for (t in trackNames) {
                                                if (t.isNotEmpty() &&
                                                        existing.add(t)
                                                ) {
                                                        next.add(t)
                                                        added++
                                                }
                                        }
                                        pl.copy(trackNames = next)
                                }
                        }
                        if (added > 0) {
                                savePlaylists(updated)
                        }
                        return Pair(updated, added)
                }
        }

        fun removeTrackFromPlaylist(
                @Suppress("UNUSED_PARAMETER") current: List<PlaylistItem>,
                playlistId: String,
                trackName: String,
        ): List<PlaylistItem> {
                synchronized(lock) {
                        val latest = loadPlaylists()
                        val updated = latest.map { pl ->
                                if (pl.id != playlistId) {
                                        pl
                                } else {
                                        pl.copy(
                                                trackNames = pl.trackNames
                                                        .filterNot {
                                                                it == trackName
                                                        },
                                        )
                                }
                        }
                        savePlaylists(updated)
                        return updated
                }
        }

        fun moveTrackInPlaylist(
                @Suppress("UNUSED_PARAMETER") current: List<PlaylistItem>,
                playlistId: String,
                fromIndex: Int,
                toIndex: Int,
        ): List<PlaylistItem> {
                synchronized(lock) {
                        val latest = loadPlaylists()
                        val updated = latest.map { pl ->
                                if (pl.id != playlistId ||
                                        fromIndex !in pl.trackNames.indices ||
                                        toIndex !in pl.trackNames.indices ||
                                        fromIndex == toIndex
                                ) {
                                        pl
                                } else {
                                        val next = pl.trackNames.toMutableList()
                                        next.add(toIndex, next.removeAt(fromIndex))
                                        pl.copy(trackNames = next)
                                }
                        }
                        savePlaylists(updated)
                        return updated
                }
        }

        fun loadFavorites(): List<String> {
                synchronized(lock) {
                        val f = favoritesFile()
                        if (!f.isFile) {
                                return emptyList()
                        }
                        return runCatching {
                                val arr = JSONArray(f.readText(Charsets.UTF_8))
                                List(arr.length()) { idx -> arr.getString(idx) }
                                        .filter { it.isNotEmpty() }
                        }.getOrDefault(emptyList())
                }
        }

        fun saveFavorites(trackNames: List<String>) {
                synchronized(lock) {
                        val arr = JSONArray()
                        trackNames.forEach { arr.put(it) }
                        atomicWrite(favoritesFile(), arr.toString())
                }
        }

        fun toggleFavorite(
                @Suppress("UNUSED_PARAMETER") current: List<String>,
                trackName: String,
        ): Pair<List<String>, Boolean> {
                synchronized(lock) {
                        val latest = loadFavorites()
                        if (trackName.isEmpty()) {
                                return Pair(latest, false)
                        }
                        val added = trackName !in latest
                        val next = if (added) {
                                listOf(trackName) + latest
                        } else {
                                latest.filterNot { it == trackName }
                        }
                        saveFavorites(next)
                        return Pair(next, added)
                }
        }

        fun loadHomeCovers(): Map<HomeCardKind, String> {
                synchronized(lock) {
                        val f = homeCoversFile()
                        if (!f.isFile) {
                                return emptyMap()
                        }
                        val dir = playlistsDir()
                        return runCatching {
                                val obj = JSONObject(f.readText(Charsets.UTF_8))
                                val out = LinkedHashMap<HomeCardKind, String>()
                                for (k in HomeCardKind.entries) {
                                        val name = obj.optString(k.id, "")
                                        val img = SafeFileOps.safeChildFile(
                                                dir,
                                                name,
                                        )
                                        if (img != null && img.isFile) {
                                                out[k] = img.absolutePath
                                        }
                                }
                                out
                        }.getOrDefault(emptyMap())
                }
        }

        fun setHomeCover(
                @Suppress("UNUSED_PARAMETER") current: Map<HomeCardKind, String>,
                kind: HomeCardKind,
                uri: Uri,
        ): Map<HomeCardKind, String>? {
                val dst = saveUriImageDedup(uri, "home", maxDim = 960)
                        ?: return null
                synchronized(lock) {
                        val latest = loadHomeCovers()
                        val old = latest[kind].orEmpty()
                        val next = latest.toMutableMap()
                        next[kind] = dst.absolutePath
                        saveHomeCovers(next)
                        if (old.isNotEmpty() && old != dst.absolutePath) {
                                deleteOwnedImageIfUnused(old)
                        }
                        return next
                }
        }

        fun clearHomeCover(
                @Suppress("UNUSED_PARAMETER") current: Map<HomeCardKind, String>,
                kind: HomeCardKind,
        ): Pair<Map<HomeCardKind, String>, Boolean> {
                synchronized(lock) {
                        val latest = loadHomeCovers()
                        val old = latest[kind] ?: return Pair(latest, false)
                        val next = latest.toMutableMap()
                        next.remove(kind)
                        saveHomeCovers(next)
                        deleteOwnedImageIfUnused(old)
                        return Pair(next, true)
                }
        }

        private fun deleteOwnedImageIfUnused(
                path: String,
                playlistsOverride: List<PlaylistItem>? = null,
        ) {
                val target = File(path)
                if (!SafeFileOps.isWithinDir(playlistsDir(), target)) {
                        return
                }
                val live = HashSet<String>()
                val pls = playlistsOverride ?: loadPlaylists()
                for (pl in pls) {
                        if (pl.coverPath.isNotEmpty()) {
                                live.add(File(pl.coverPath).name)
                        }
                }
                for (hp in loadHomeCovers().values) {
                        if (hp.isNotEmpty()) {
                                live.add(File(hp).name)
                        }
                }
                if (target.name !in live) {
                        target.delete()
                }
        }

        private fun saveHomeCovers(map: Map<HomeCardKind, String>) {
                synchronized(lock) {
                        val obj = JSONObject()
                        for ((k, path) in map) {
                                if (path.isNotEmpty()) {
                                        obj.put(k.id, File(path).name)
                                }
                        }
                        atomicWrite(homeCoversFile(), obj.toString())
                }
        }

        fun onTrackRename(
                @Suppress("UNUSED_PARAMETER") playlists: List<PlaylistItem>,
                @Suppress("UNUSED_PARAMETER") favorites: List<String>,
                oldName: String,
                newName: String,
        ): Pair<List<PlaylistItem>, List<String>> {
                synchronized(lock) {
                        val latestPl = loadPlaylists()
                        val latestFav = loadFavorites()
                        if (oldName.isEmpty() || newName.isEmpty() ||
                                oldName == newName
                        ) {
                                return Pair(latestPl, latestFav)
                        }
                        val nextPl = latestPl.map { pl ->
                                if (oldName in pl.trackNames) {
                                        pl.copy(
                                                trackNames = pl.trackNames.map {
                                                        if (it == oldName) {
                                                                newName
                                                        } else {
                                                                it
                                                        }
                                                },
                                        )
                                } else {
                                        pl
                                }
                        }
                        val nextFav = latestFav.map {
                                if (it == oldName) newName else it
                        }
                        savePlaylists(nextPl)
                        saveFavorites(nextFav)
                        return Pair(nextPl, nextFav)
                }
        }

        fun onTrackDelete(
                @Suppress("UNUSED_PARAMETER") playlists: List<PlaylistItem>,
                @Suppress("UNUSED_PARAMETER") favorites: List<String>,
                trackName: String,
        ): Pair<List<PlaylistItem>, List<String>> {
                synchronized(lock) {
                        val latestPl = loadPlaylists()
                        val latestFav = loadFavorites()
                        if (trackName.isEmpty()) {
                                return Pair(latestPl, latestFav)
                        }
                        val nextPl = latestPl.map { pl ->
                                if (trackName in pl.trackNames) {
                                        pl.copy(
                                                trackNames = pl.trackNames
                                                        .filterNot {
                                                                it == trackName
                                                        },
                                        )
                                } else {
                                        pl
                                }
                        }
                        val nextFav = latestFav.filterNot { it == trackName }
                        savePlaylists(nextPl)
                        saveFavorites(nextFav)
                        return Pair(nextPl, nextFav)
                }
        }

        /**
         * 统计 playlists 目录中未被引用的残留封面字节数。
         */
        fun getOrphanBytes(): Long {
                synchronized(lock) {
                        val dir = playlistsDir()
                        val files = dir.listFiles() ?: return 0L
                        val live = referencedFileNames()
                        var total = 0L
                        for (f in files) {
                                if (f.isFile && f.name !in live &&
                                        !f.name.endsWith(".tmp")
                                ) {
                                        total += f.length()
                                }
                        }
                        return total
                }
        }

        /**
         * 清理 playlists 目录中未被引用的残留封面文件，返回释放字节数。
         */
        fun gcOrphans(): Long {
                synchronized(lock) {
                        val dir = playlistsDir()
                        val files = dir.listFiles() ?: return 0L
                        val live = referencedFileNames()
                        var freed = 0L
                        for (f in files) {
                                if (f.isFile && f.name !in live &&
                                        !f.name.endsWith(".tmp")
                                ) {
                                        val sz = f.length()
                                        if (f.delete()) {
                                                freed += sz
                                        }
                                }
                        }
                        return freed
                }
        }

        private fun referencedFileNames(): Set<String> {
                val set = HashSet<String>()
                for (pl in loadPlaylists()) {
                        if (pl.coverPath.isNotEmpty()) {
                                set.add(File(pl.coverPath).name)
                        }
                }
                for (path in loadHomeCovers().values) {
                        if (path.isNotEmpty()) {
                                set.add(File(path).name)
                        }
                }
                return set
        }

        private fun saveUriImageDedup(
                uri: Uri,
                prefix: String,
                maxDim: Int,
        ): File? {
                val id = UUID.randomUUID().toString().replace("-", "").take(8)
                val tmp = File(context.cacheDir, "pl_src_$id.tmp")
                val tmpOut = File(playlistsDir(), ".${prefix}_$id.tmp")
                return try {
                        val copied = context.contentResolver
                                .openInputStream(uri)
                                ?.use { ins ->
                                        SafeFileOps.copyStreamBounded(
                                                ins,
                                                tmp,
                                                SafeFileOps.MAX_IMAGE_BYTES,
                                        )
                                } ?: false
                        if (!copied || !tmp.isFile || tmp.length() == 0L) {
                                return null
                        }
                        val bounds = BitmapFactory.Options().apply {
                                inJustDecodeBounds = true
                        }
                        BitmapFactory.decodeFile(tmp.absolutePath, bounds)
                        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) {
                                return null
                        }
                        var sample = 1
                        val longest = maxOf(bounds.outWidth, bounds.outHeight)
                        while (longest / (sample * 2) >= maxDim) {
                                sample *= 2
                        }
                        val bmp = BitmapFactory.decodeFile(
                                tmp.absolutePath,
                                BitmapFactory.Options().apply {
                                        inSampleSize = sample
                                },
                        ) ?: return null
                        val finalBmp = scaleDownIfNeeded(bmp, maxDim)
                        tmpOut.outputStream().use { out ->
                                finalBmp.compress(
                                        Bitmap.CompressFormat.JPEG,
                                        88,
                                        out,
                                )
                        }
                        if (finalBmp !== bmp) {
                                finalBmp.recycle()
                        }
                        bmp.recycle()
                        if (!tmpOut.isFile || tmpOut.length() <= 0L) {
                                tmpOut.delete()
                                return null
                        }
                        val hex = SafeFileOps.sha256ShortHex(tmpOut)
                        if (hex == null) {
                                tmpOut.delete()
                                return null
                        }
                        val dst = File(playlistsDir(), "${prefix}_$hex.jpg")
                        if (dst.isFile && dst.length() > 0L) {
                                tmpOut.delete()
                                dst
                        } else if (tmpOut.renameTo(dst)) {
                                dst
                        } else {
                                tmpOut.copyTo(dst, overwrite = true)
                                tmpOut.delete()
                                if (dst.isFile && dst.length() > 0L) dst else null
                        }
                } catch (_: Throwable) {
                        tmpOut.delete()
                        null
                } finally {
                        tmp.delete()
                }
        }

        private fun scaleDownIfNeeded(bmp: Bitmap, maxDim: Int): Bitmap {
                val longest = maxOf(bmp.width, bmp.height)
                if (longest <= maxDim) {
                        return bmp
                }
                val scale = maxDim.toFloat() / longest.toFloat()
                val nw = (bmp.width * scale).toInt().coerceAtLeast(1)
                val nh = (bmp.height * scale).toInt().coerceAtLeast(1)
                return Bitmap.createScaledBitmap(bmp, nw, nh, true)
        }

        private fun atomicWrite(dst: File, content: String) {
                val tmp = File(dst.parentFile, "${dst.name}.tmp")
                val ok = runCatching {
                        tmp.writeText(content, Charsets.UTF_8)
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                }.isSuccess
                if (!ok) {
                        tmp.delete()
                }
        }
}
