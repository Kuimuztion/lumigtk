/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.media.MediaMetadataRetriever
import android.net.Uri
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.theme.MonetEngine
import org.json.JSONObject
import java.io.File
import java.io.InputStream
import java.util.UUID

/**
 * 歌曲封面持久化与氛围模糊管理仓库（与 Windows win_covers.c 行为 1:1 一致）：
 * - 全量内存缓存 covers_index.json，消除列表滚动时的重复磁盘读取；
 * - 支持自动抓取视频封面、本地音频内嵌封面提取与用户自定义封面持久记录；
 * - 更换自定义封面时立即删除被替换的旧自定义封面与被遮盖的自动封面，不留冗余；
 * - 任何异常残留的孤立封面文件纳入设置页“清缓存”实时统计并支持一键彻底清理。
 */
class CoverStore(private val context: Context) {
        private val lock = Any()
        private var loaded = false
        private val entries = LinkedHashMap<String, CoverEntry>()

        private data class CoverEntry(
                var customFile: String = "",
                var autoFile: String = "",
        )

        fun coversDir(): File {
                return File(context.filesDir, "covers").apply { mkdirs() }
        }

        private fun indexFile(): File {
                return File(context.filesDir, "covers_index.json")
        }

        private fun audioDir(): File {
                val base = context.getExternalFilesDir(null) ?: context.filesDir
                return File(base, "audio")
        }

        private fun ensureLoadedLocked() {
                if (loaded) {
                        return
                }
                loaded = true
                entries.clear()
                val f = indexFile()
                if (!f.isFile) {
                        return
                }
                runCatching {
                        val root = JSONObject(f.readText(Charsets.UTF_8))
                        val keys = root.keys()
                        while (keys.hasNext()) {
                                val k = keys.next()
                                val obj = root.optJSONObject(k) ?: continue
                                entries[k] = CoverEntry(
                                        customFile = obj.optString("custom", ""),
                                        autoFile = obj.optString("auto", ""),
                                )
                        }
                }
                dedupAndPruneLocked(pruneMissingAudio = false)
        }

        private fun dedupAndPruneLocked(pruneMissingAudio: Boolean) {
                val dir = coversDir()
                val adir = if (pruneMissingAudio) audioDir() else null
                var dirty = false
                val toDelete = HashSet<String>()
                val keys = entries.keys.toList()
                for (trackName in keys) {
                        val e = entries[trackName] ?: continue
                        if (adir != null && adir.isDirectory) {
                                val af = SafeFileOps.safeChildFile(adir, trackName)
                                if (af == null || !af.isFile) {
                                        if (e.customFile.isNotEmpty()) toDelete.add(e.customFile)
                                        if (e.autoFile.isNotEmpty()) toDelete.add(e.autoFile)
                                        entries.remove(trackName)
                                        dirty = true
                                        continue
                                }
                        }
                        if (e.customFile.isNotEmpty() && e.autoFile.isNotEmpty()) {
                                toDelete.add(e.autoFile)
                                e.autoFile = ""
                                dirty = true
                        }
                        val isCustom = e.customFile.isNotEmpty()
                        val curName = if (isCustom) e.customFile else e.autoFile
                        if (curName.isEmpty() ||
                                (curName.startsWith("img_") && curName.length == 40)
                        ) {
                                continue
                        }
                        val oldFile = SafeFileOps.safeChildFile(dir, curName) ?: continue
                        if (!oldFile.isFile) {
                                continue
                        }
                        val hex = SafeFileOps.sha256ShortHex(oldFile) ?: continue
                        val canonName = "img_$hex.jpg"
                        val canonFile = File(dir, canonName)
                        if (!canonFile.isFile) {
                                if (!oldFile.renameTo(canonFile)) {
                                        val copied = runCatching {
                                                oldFile.copyTo(canonFile, overwrite = true)
                                                true
                                        }.getOrDefault(false)
                                        if (!copied) {
                                                continue
                                        }
                                }
                        }
                        if (isCustom) {
                                e.customFile = canonName
                        } else {
                                e.autoFile = canonName
                        }
                        dirty = true
                        if (curName != canonName) {
                                for (other in entries.values) {
                                        if (other.customFile == curName) {
                                                other.customFile = canonName
                                        }
                                        if (other.autoFile == curName) {
                                                other.autoFile = canonName
                                        }
                                }
                                toDelete.add(curName)
                        }
                }
                if (dirty) {
                        saveIndexLocked()
                }
                if (toDelete.isNotEmpty()) {
                        val active = activeFileNamesLocked(pruneMissingAudio = false)
                        for (name in toDelete) {
                                if (name !in active) {
                                        SafeFileOps.safeChildFile(dir, name)?.delete()
                                }
                        }
                }
        }

        private fun saveIndexLocked() {
                val root = JSONObject()
                for ((k, v) in entries) {
                        if (v.customFile.isEmpty() && v.autoFile.isEmpty()) {
                                continue
                        }
                        val obj = JSONObject()
                        if (v.customFile.isNotEmpty()) {
                                obj.put("custom", v.customFile)
                        }
                        if (v.autoFile.isNotEmpty()) {
                                obj.put("auto", v.autoFile)
                        }
                        root.put(k, obj)
                }
                val dst = indexFile()
                val tmp = File(context.filesDir, "covers_index.json.tmp")
                val ok = runCatching {
                        tmp.writeText(root.toString(), Charsets.UTF_8)
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                }.isSuccess
                if (!ok) {
                        tmp.delete()
                }
        }

        /**
         * 返回所有曲目文件名 -> 当前有效封面绝对路径的只读快照。
         */
        fun snapshotMap(): Map<String, String> {
                val dir = coversDir()
                val out = LinkedHashMap<String, String>()
                synchronized(lock) {
                        ensureLoadedLocked()
                        for ((k, e) in entries) {
                                val chosen = pickValidFile(dir, e)
                                if (chosen != null) {
                                        out[k] = chosen.absolutePath
                                }
                        }
                }
                return out
        }

        /**
         * 查询单首曲目当前生效的封面绝对路径。
         */
        fun getCoverPath(trackFileName: String): String {
                if (trackFileName.isEmpty()) {
                        return ""
                }
                val dir = coversDir()
                synchronized(lock) {
                        ensureLoadedLocked()
                        val e = entries[trackFileName] ?: return ""
                        return pickValidFile(dir, e)?.absolutePath.orEmpty()
                }
        }

        /**
         * 判断指定曲目当前是否使用用户自定义封面。
         */
        fun isCustomCover(trackFileName: String): Boolean {
                if (trackFileName.isEmpty()) {
                        return false
                }
                val dir = coversDir()
                synchronized(lock) {
                        ensureLoadedLocked()
                        val cf = entries[trackFileName]?.customFile.orEmpty()
                        val safe = SafeFileOps.safeChildFile(dir, cf)
                        return safe != null && safe.isFile
                }
        }

        /**
         * 从图库 Uri 保存用户自定义封面（居中裁剪正方形 640px JPEG，基于 SHA-256 去重）。
         */
        fun setCustomCover(trackFileName: String, uri: Uri): String? {
                if (trackFileName.isEmpty()) {
                        return null
                }
                val tmpFile = File(
                        coversDir(),
                        ".cov_${UUID.randomUUID().toString().take(8)}.tmp",
                )
                val saved = decodeUriToSquareJpeg(uri, tmpFile, COVER_MAX_DIM)
                if (!saved) {
                        tmpFile.delete()
                        return null
                }
                val dstName = finalizeContentAddressedCover(tmpFile) ?: return null
                return commitCoverFile(trackFileName, dstName, isCustom = true)
        }

        /**
         * 从已裁剪区域保存曲目自定义封面（基于 SHA-256 去重）。
         */
        fun setCustomCoverCropped(
                trackFileName: String,
                srcFile: File,
                cx: Float,
                cy: Float,
                cw: Float,
                ch: Float,
        ): String? {
                if (trackFileName.isEmpty() || !srcFile.isFile) {
                        return null
                }
                val tmpFile = File(
                        coversDir(),
                        ".cov_${UUID.randomUUID().toString().take(8)}.tmp",
                )
                val saved = SafeFileOps.saveCroppedImageFile(
                        srcFile, tmpFile, cx, cy, cw, ch, COVER_MAX_DIM,
                )
                if (!saved) {
                        tmpFile.delete()
                        return null
                }
                val dstName = finalizeContentAddressedCover(tmpFile) ?: return null
                return commitCoverFile(trackFileName, dstName, isCustom = true)
        }

        /**
         * 从本地图片文件登记自动抓取的视频/音频封面（不覆盖用户自定义封面，基于 SHA-256 去重）。
         */
        fun setAutoCover(trackFileName: String, srcImage: File): String? {
                if (trackFileName.isEmpty() || !srcImage.isFile) {
                        return null
                }
                synchronized(lock) {
                        ensureLoadedLocked()
                        val cur = entries[trackFileName]
                        val curCustom = cur?.customFile.orEmpty()
                        val safeCur = SafeFileOps.safeChildFile(
                                coversDir(),
                                curCustom,
                        )
                        if (safeCur != null && safeCur.isFile) {
                                return safeCur.absolutePath
                        }
                }
                val tmpFile = File(
                        coversDir(),
                        ".cov_${UUID.randomUUID().toString().take(8)}.tmp",
                )
                val saved = decodeFileToSquareJpeg(
                        srcImage,
                        tmpFile,
                        COVER_MAX_DIM,
                )
                if (!saved) {
                        tmpFile.delete()
                        return null
                }
                val dstName = finalizeContentAddressedCover(tmpFile) ?: return null
                return commitCoverFile(trackFileName, dstName, isCustom = false)
        }

        /**
         * 清除用户自定义封面（若有自动封面则回退，否则无封面），并立即删除旧自定义文件。
         */
        fun clearCustomCover(trackFileName: String): Boolean {
                if (trackFileName.isEmpty()) {
                        return false
                }
                var oldCustom = ""
                synchronized(lock) {
                        ensureLoadedLocked()
                        val e = entries[trackFileName] ?: return false
                        if (e.customFile.isEmpty()) {
                                return false
                        }
                        oldCustom = e.customFile
                        e.customFile = ""
                        if (e.autoFile.isEmpty()) {
                                entries.remove(trackFileName)
                        }
                        saveIndexLocked()
                }
                deleteIfUnreferenced(oldCustom)
                return true
        }

        /**
         * 若曲目尚无封面，尝试从音频文件内嵌专辑标签提取封面。
         */
        fun extractEmbeddedCoverIfMissing(
                audioPath: String,
                trackFileName: String,
        ): String? {
                if (audioPath.isEmpty() || trackFileName.isEmpty()) {
                        return null
                }
                val existing = getCoverPath(trackFileName)
                if (existing.isNotEmpty()) {
                        return existing
                }
                val bytes = extractEmbeddedPictureBytes(audioPath)
                        ?: return null
                val tmpFile = File(
                        coversDir(),
                        ".cov_${UUID.randomUUID().toString().take(8)}.tmp",
                )
                val ok = decodeBytesToSquareJpeg(bytes, tmpFile, COVER_MAX_DIM)
                if (!ok) {
                        tmpFile.delete()
                        return null
                }
                val dstName = finalizeContentAddressedCover(tmpFile) ?: return null
                return commitCoverFile(trackFileName, dstName, isCustom = false)
        }

        /**
         * 曲目重命名或音频优化换扩展名时同步迁移封面索引。
         */
        fun onTrackRename(oldFileName: String, newFileName: String) {
                if (oldFileName.isEmpty() || newFileName.isEmpty() ||
                        oldFileName == newFileName
                ) {
                        return
                }
                synchronized(lock) {
                        ensureLoadedLocked()
                        val old = entries.remove(oldFileName) ?: return
                        entries[newFileName] = old
                        saveIndexLocked()
                }
        }

        /**
         * 删除曲目时清理封面索引并删除孤立封面文件。
         */
        fun onTrackDelete(trackFileName: String) {
                if (trackFileName.isEmpty()) {
                        return
                }
                var oldCustom = ""
                var oldAuto = ""
                synchronized(lock) {
                        ensureLoadedLocked()
                        val old = entries.remove(trackFileName) ?: return
                        oldCustom = old.customFile
                        oldAuto = old.autoFile
                        saveIndexLocked()
                }
                deleteIfUnreferenced(oldCustom)
                deleteIfUnreferenced(oldAuto)
        }

        /**
         * 统计 covers 目录中已被替换、曲目已删除或未被引用的残留封面字节数。
         */
        fun getOrphanBytes(): Long {
                val dir = coversDir()
                val files = dir.listFiles() ?: return 0L
                val live = referencedFileNames(pruneMissingAudio = true)
                var total = 0L
                for (f in files) {
                        if (f.isFile && f.name !in live) {
                                total += f.length()
                        }
                }
                return total
        }

        /**
         * 彻底清理 covers 目录中未被引用的残留封面文件并去重旧封面，返回释放字节数。
         */
        fun gcOrphans(): Long {
                synchronized(lock) {
                        ensureLoadedLocked()
                        dedupAndPruneLocked(pruneMissingAudio = true)
                }
                val dir = coversDir()
                val files = dir.listFiles() ?: return 0L
                val live = referencedFileNames(pruneMissingAudio = true)
                var freed = 0L
                for (f in files) {
                        if (f.isFile && f.name !in live) {
                                val sz = f.length()
                                if (f.delete()) {
                                        freed += sz
                                }
                        }
                }
                return freed
        }

        /**
         * 为全屏播放页生成柔和的封面氛围模糊底图与独立 Monet 种子色。
         */
        fun loadBackdropAndSeed(
                coverPath: String,
        ): Pair<Bitmap?, RgbColor?> {
                if (coverPath.isEmpty()) {
                        return Pair(null, null)
                }
                val file = File(coverPath)
                if (!file.isFile) {
                        return Pair(null, null)
                }
                val small = decodeSampledBitmap(file, 160) ?: return Pair(null, null)
                val seed = MonetEngine.extractSeedFromBitmap(small)
                val blurred = fastBoxBlur(small, radius = 14, passes = 3)
                if (blurred !== small) {
                        small.recycle()
                }
                return Pair(blurred, seed)
        }

        private fun commitCoverFile(
                trackFileName: String,
                newFileName: String,
                isCustom: Boolean,
        ): String {
                val toDelete = ArrayList<String>(2)
                synchronized(lock) {
                        ensureLoadedLocked()
                        val e = entries.getOrPut(trackFileName) { CoverEntry() }
                        if (isCustom) {
                                if (e.customFile.isNotEmpty() &&
                                        e.customFile != newFileName
                                ) {
                                        toDelete.add(e.customFile)
                                }
                                // 更换自定义封面时同步清理被遮盖的自动封面，不留磁盘垃圾
                                if (e.autoFile.isNotEmpty() &&
                                        e.autoFile != newFileName
                                ) {
                                        toDelete.add(e.autoFile)
                                        e.autoFile = ""
                                }
                                e.customFile = newFileName
                        } else {
                                if (e.autoFile.isNotEmpty() &&
                                        e.autoFile != newFileName
                                ) {
                                        toDelete.add(e.autoFile)
                                }
                                e.autoFile = newFileName
                        }
                        saveIndexLocked()
                }
                toDelete.forEach(::deleteIfUnreferenced)
                return File(coversDir(), newFileName).absolutePath
        }

        private fun activeFileNamesLocked(pruneMissingAudio: Boolean): Set<String> {
                val set = HashSet<String>()
                val adir = if (pruneMissingAudio) audioDir() else null
                for ((track, e) in entries) {
                        if (adir != null && adir.isDirectory) {
                                val af = SafeFileOps.safeChildFile(adir, track)
                                if (af == null || !af.isFile) {
                                        continue
                                }
                        }
                        val act = e.customFile.ifEmpty { e.autoFile }
                        if (act.isNotEmpty()) {
                                set.add(act)
                        }
                }
                return set
        }

        private fun referencedFileNames(pruneMissingAudio: Boolean = false): Set<String> {
                synchronized(lock) {
                        ensureLoadedLocked()
                        return activeFileNamesLocked(pruneMissingAudio)
                }
        }

        private fun finalizeContentAddressedCover(tmpFile: File): String? {
                val hex = SafeFileOps.sha256ShortHex(tmpFile)
                if (hex == null) {
                        tmpFile.delete()
                        return null
                }
                val canonName = "img_$hex.jpg"
                val canonFile = File(coversDir(), canonName)
                if (canonFile.isFile && canonFile.length() > 0L) {
                        tmpFile.delete()
                        return canonName
                }
                if (tmpFile.renameTo(canonFile)) {
                        return canonName
                }
                val ok = runCatching {
                        tmpFile.copyTo(canonFile, overwrite = true)
                        tmpFile.delete()
                        canonFile.isFile && canonFile.length() > 0L
                }.getOrDefault(false)
                if (!ok) {
                        tmpFile.delete()
                        return null
                }
                return canonName
        }

        private fun deleteIfUnreferenced(fileName: String) {
                if (fileName.isEmpty()) {
                        return
                }
                if (fileName !in referencedFileNames(false)) {
                        SafeFileOps.safeChildFile(coversDir(), fileName)
                                ?.delete()
                }
        }

        private fun pickValidFile(dir: File, e: CoverEntry): File? {
                val cf = SafeFileOps.safeChildFile(dir, e.customFile)
                if (cf != null && cf.isFile) {
                        return cf
                }
                val af = SafeFileOps.safeChildFile(dir, e.autoFile)
                if (af != null && af.isFile) {
                        return af
                }
                return null
        }

        private fun extractEmbeddedPictureBytes(audioPath: String): ByteArray? {
                val mmr = MediaMetadataRetriever()
                return try {
                        mmr.setDataSource(audioPath)
                        mmr.embeddedPicture
                } catch (_: Throwable) {
                        null
                } finally {
                        runCatching { mmr.release() }
                }
        }

        private fun decodeUriToSquareJpeg(
                uri: Uri,
                dst: File,
                maxDim: Int,
        ): Boolean {
                val tmp = File(
                        context.cacheDir,
                        "cov_${UUID.randomUUID().toString().take(8)}.tmp",
                )
                return try {
                        val copied = context.contentResolver
                                .openInputStream(uri)
                                ?.use { ins: InputStream ->
                                        SafeFileOps.copyStreamBounded(
                                                ins,
                                                tmp,
                                                SafeFileOps.MAX_IMAGE_BYTES,
                                        )
                                } ?: false
                        if (!copied || !tmp.isFile || tmp.length() == 0L) {
                                false
                        } else {
                                decodeFileToSquareJpeg(tmp, dst, maxDim)
                        }
                } catch (_: Throwable) {
                        false
                } finally {
                        tmp.delete()
                }
        }

        private fun decodeFileToSquareJpeg(
                src: File,
                dst: File,
                maxDim: Int,
        ): Boolean {
                val raw = decodeSampledBitmap(src, maxDim * 2) ?: return false
                return writeSquareJpeg(raw, dst, maxDim)
        }

        private fun decodeBytesToSquareJpeg(
                bytes: ByteArray,
                dst: File,
                maxDim: Int,
        ): Boolean {
                val bounds = BitmapFactory.Options().apply {
                        inJustDecodeBounds = true
                }
                BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
                val sample = calcInSampleSize(
                        bounds.outWidth,
                        bounds.outHeight,
                        maxDim * 2,
                )
                val opts = BitmapFactory.Options().apply {
                        inSampleSize = sample
                }
                val raw = BitmapFactory.decodeByteArray(
                        bytes,
                        0,
                        bytes.size,
                        opts,
                ) ?: return false
                return writeSquareJpeg(raw, dst, maxDim)
        }

        private fun decodeSampledBitmap(file: File, targetMax: Int): Bitmap? {
                val bounds = BitmapFactory.Options().apply {
                        inJustDecodeBounds = true
                }
                BitmapFactory.decodeFile(file.absolutePath, bounds)
                if (bounds.outWidth <= 0 || bounds.outHeight <= 0) {
                        return null
                }
                val opts = BitmapFactory.Options().apply {
                        inSampleSize = calcInSampleSize(
                                bounds.outWidth,
                                bounds.outHeight,
                                targetMax,
                        )
                        inPreferredConfig = Bitmap.Config.ARGB_8888
                }
                return BitmapFactory.decodeFile(file.absolutePath, opts)
        }

        private fun calcInSampleSize(w: Int, h: Int, maxSide: Int): Int {
                var sample = 1
                val longest = maxOf(w, h)
                while (longest / (sample * 2) >= maxSide) {
                        sample *= 2
                }
                return sample
        }

        private fun writeSquareJpeg(
                raw: Bitmap,
                dst: File,
                maxDim: Int,
        ): Boolean {
                var cropped: Bitmap? = null
                var scaled: Bitmap? = null
                return try {
                        val side = minOf(raw.width, raw.height)
                        if (side <= 0) {
                                return false
                        }
                        val x = (raw.width - side) / 2
                        val y = (raw.height - side) / 2
                        cropped = Bitmap.createBitmap(raw, x, y, side, side)
                        val outDim = minOf(side, maxDim)
                        val finalBmp = if (outDim < side) {
                                scaled = Bitmap.createScaledBitmap(
                                        cropped,
                                        outDim,
                                        outDim,
                                        true,
                                )
                                scaled
                        } else {
                                cropped
                        }
                        dst.outputStream().use { out ->
                                finalBmp.compress(
                                        Bitmap.CompressFormat.JPEG,
                                        88,
                                        out,
                                )
                        }
                        dst.isFile && dst.length() > 0L
                } catch (_: Throwable) {
                        false
                } finally {
                        if (scaled != null && scaled !== cropped) {
                                scaled.recycle()
                        }
                        if (cropped != null && cropped !== raw) {
                                cropped.recycle()
                        }
                        raw.recycle()
                }
        }

        /**
         * 轻量可分离多通盒式模糊（O(W*H) 滑动窗口，兼容全版本 Android 零 RenderScript）。
         */
        private fun fastBoxBlur(
                src: Bitmap,
                radius: Int,
                passes: Int,
        ): Bitmap {
                val w = src.width
                val h = src.height
                if (w < 4 || h < 4 || radius < 1) {
                        return src
                }
                val r = radius.coerceAtMost(minOf(w, h) / 3)
                var cur = IntArray(w * h)
                var tmp = IntArray(w * h)
                src.getPixels(cur, 0, w, 0, 0, w, h)
                repeat(passes) {
                        boxBlurHorizontal(cur, tmp, w, h, r)
                        boxBlurVertical(tmp, cur, w, h, r)
                }
                val out = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
                out.setPixels(cur, 0, w, 0, 0, w, h)
                return out
        }

        private fun boxBlurHorizontal(
                src: IntArray,
                dst: IntArray,
                w: Int,
                h: Int,
                r: Int,
        ) {
                val div = r * 2 + 1
                for (y in 0 until h) {
                        val row = y * w
                        var sr = 0
                        var sg = 0
                        var sb = 0
                        for (i in -r..r) {
                                val px = src[row + i.coerceIn(0, w - 1)]
                                sr += (px shr 16) and 0xFF
                                sg += (px shr 8) and 0xFF
                                sb += px and 0xFF
                        }
                        for (x in 0 until w) {
                                dst[row + x] = (0xFF shl 24) or
                                        ((sr / div) shl 16) or
                                        ((sg / div) shl 8) or
                                        (sb / div)
                                val outPx = src[row + (x - r).coerceIn(0, w - 1)]
                                val inPx = src[row + (x + r + 1).coerceIn(0, w - 1)]
                                sr += ((inPx shr 16) and 0xFF) -
                                        ((outPx shr 16) and 0xFF)
                                sg += ((inPx shr 8) and 0xFF) -
                                        ((outPx shr 8) and 0xFF)
                                sb += (inPx and 0xFF) - (outPx and 0xFF)
                        }
                }
        }

        private fun boxBlurVertical(
                src: IntArray,
                dst: IntArray,
                w: Int,
                h: Int,
                r: Int,
        ) {
                val div = r * 2 + 1
                for (x in 0 until w) {
                        var sr = 0
                        var sg = 0
                        var sb = 0
                        for (i in -r..r) {
                                val px = src[i.coerceIn(0, h - 1) * w + x]
                                sr += (px shr 16) and 0xFF
                                sg += (px shr 8) and 0xFF
                                sb += px and 0xFF
                        }
                        for (y in 0 until h) {
                                dst[y * w + x] = (0xFF shl 24) or
                                        ((sr / div) shl 16) or
                                        ((sg / div) shl 8) or
                                        (sb / div)
                                val outPx = src[(y - r).coerceIn(0, h - 1) * w + x]
                                val inPx = src[(y + r + 1).coerceIn(0, h - 1) * w + x]
                                sr += ((inPx shr 16) and 0xFF) -
                                        ((outPx shr 16) and 0xFF)
                                sg += ((inPx shr 8) and 0xFF) -
                                        ((outPx shr 8) and 0xFF)
                                sb += (inPx and 0xFF) - (outPx and 0xFF)
                        }
                }
        }

        fun reloadCache() {
                synchronized(lock) {
                        loaded = false
                        entries.clear()
                }
        }

        fun exportCoversTsv(): String {
                synchronized(lock) {
                        ensureLoadedLocked()
                        val sb = StringBuilder("# lumigtk-covers v1\n")
                        for ((track, e) in entries) {
                                if (e.autoFile.isNotEmpty() || e.customFile.isNotEmpty()) {
                                        sb.append(track).append('\t')
                                                .append(e.autoFile).append('\t')
                                                .append(e.customFile).append('\n')
                                }
                        }
                        return sb.toString()
                }
        }

        fun mergeCoversTsv(tsv: String): Int {
                if (tsv.isBlank()) return 0
                val dir = coversDir()
                var added = 0
                synchronized(lock) {
                        ensureLoadedLocked()
                        tsv.removePrefix("\uFEFF").lineSequence().forEach { raw ->
                                val line = raw.trimEnd('\r', '\n')
                                if (line.isBlank() || line.startsWith("#")) return@forEach
                                val cols = line.split('\t')
                                if (cols.size < 3) return@forEach
                                val track = cols[0].trim()
                                val autoF = cols[1].trim()
                                val cusF = cols[2].trim()
                                if (!SafeFileOps.isSafeBaseName(track)) return@forEach
                                val entry = entries.getOrPut(track) { CoverEntry() }
                                var changed = false
                                if (entry.autoFile.isEmpty() &&
                                        SafeFileOps.isSafeBaseName(autoF) &&
                                        SafeFileOps.safeChildFile(dir, autoF)?.isFile == true
                                ) {
                                        entry.autoFile = autoF
                                        changed = true
                                }
                                if (entry.customFile.isEmpty() &&
                                        SafeFileOps.isSafeBaseName(cusF) &&
                                        SafeFileOps.safeChildFile(dir, cusF)?.isFile == true
                                ) {
                                        entry.customFile = cusF
                                        changed = true
                                }
                                if (changed) added++
                        }
                        if (added > 0) saveIndexLocked()
                }
                return added
        }

        companion object {
                private const val COVER_MAX_DIM = 640
        }
}
