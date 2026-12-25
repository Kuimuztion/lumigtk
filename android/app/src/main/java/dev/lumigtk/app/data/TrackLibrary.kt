/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import dev.lumigtk.app.model.TrackItem
import java.io.File
import java.nio.file.Files

/**
 * 本地音频曲库管理（扫描、安全命名、重命名、删除、导入本地音频）。
 */
class TrackLibrary(private val context: Context) {
        /**
         * 音频存储目录（优先使用外部应用私有目录，无需存储权限且便于管理）。
         */
        fun audioDir(): File {
                val base = context.getExternalFilesDir(null) ?: context.filesDir
                return File(base, "audio").apply { mkdirs() }
        }

        /**
         * 扫描曲库并优先按用户自定义顺序排列（新增曲目按名称排在末尾）。
         */
        fun scanTracks(savedOrder: List<String> = emptyList()): List<TrackItem> {
                val dir = audioDir()
                val files = dir.listFiles() ?: return emptyList()
                val raw = files.asSequence()
                        .filter { it.isFile && isSupportedAudio(it.name) }
                        .sortedBy { it.name.lowercase() }
                        .map { f ->
                                TrackItem(
                                        path = f.absolutePath,
                                        title = f.nameWithoutExtension,
                                        sizeBytes = f.length(),
                                )
                        }
                        .toList()
                return applySavedOrder(raw, savedOrder)
        }

        /**
         * 重命名单首曲目，保留原扩展名并防止同名覆盖。
         */
        fun renameTrack(
                track: TrackItem,
                rawTitle: String,
        ): Result<TrackItem> {
                val oldFile = File(track.path)
                val baseDir = audioDir()
                if (!oldFile.isFile || !SafeFileOps.isWithinDir(baseDir, oldFile)) {
                        return Result.failure(
                                IllegalStateException("文件不存在或路径非法"),
                        )
                }
                val ext = oldFile.extension.ifEmpty { "flac" }
                val stripped = stripExtension(rawTitle.trim(), ext)
                val clean = sanitizeFilename(stripped)
                if (clean.isEmpty()) {
                        return Result.failure(
                                IllegalArgumentException("名称不能为空"),
                        )
                }
                val newFile = SafeFileOps.safeChildFile(baseDir, "$clean.$ext")
                        ?: return Result.failure(
                                IllegalArgumentException("无效文件名"),
                        )
                if (newFile.absolutePath == oldFile.absolutePath) {
                        return Result.success(track)
                }
                if (newFile.exists()) {
                        val sameFile = runCatching {
                                Files.isSameFile(
                                        oldFile.toPath(),
                                        newFile.toPath(),
                                )
                        }.getOrDefault(false)
                        if (!sameFile) {
                                return Result.failure(
                                        IllegalStateException("已存在同名歌曲"),
                                )
                        }
                }
                if (!oldFile.renameTo(newFile)) {
                        return Result.failure(
                                IllegalStateException("重命名失败"),
                        )
                }
                return Result.success(
                        TrackItem(
                                path = newFile.absolutePath,
                                title = newFile.nameWithoutExtension,
                                sizeBytes = newFile.length(),
                        ),
                )
        }

        /**
         * 删除曲目文件。
         */
        fun deleteTrack(track: TrackItem): Boolean {
                val f = File(track.path)
                if (!SafeFileOps.isWithinDir(audioDir(), f)) {
                        return false
                }
                return !f.exists() || f.delete()
        }

        /**
         * 导入外部本地音频文件到曲库目录。
         */
        fun importLocalAudio(uri: Uri): Result<TrackItem> {
                val displayName = queryDisplayName(uri) ?: "未命名音频.flac"
                val dot = displayName.lastIndexOf('.')
                val rawExt = if (dot > 0) {
                        displayName.substring(dot + 1).lowercase()
                } else {
                        "flac"
                }
                val ext = if (rawExt in SUPPORTED_EXTS) rawExt else "flac"
                val rawBase = if (dot > 0) {
                        displayName.substring(0, dot)
                } else {
                        displayName
                }
                val clean = sanitizeFilename(rawBase).ifEmpty { "未命名音频" }
                val dst = uniqueAudioFile(audioDir(), clean, ext)
                val ok = runCatching {
                        val cr = context.contentResolver
                        cr.openInputStream(uri)?.use { ins ->
                                SafeFileOps.copyStreamBounded(
                                        ins,
                                        dst,
                                        SafeFileOps.MAX_AUDIO_BYTES,
                                )
                        } ?: return Result.failure(
                                IllegalStateException("无法读取所选音频"),
                        )
                }.getOrDefault(false)
                if (!ok || !dst.isFile || dst.length() == 0L) {
                        dst.delete()
                        return Result.failure(
                                IllegalStateException("导入本地音频失败"),
                        )
                }
                return Result.success(
                        TrackItem(
                                path = dst.absolutePath,
                                title = dst.nameWithoutExtension,
                                sizeBytes = dst.length(),
                        ),
                )
        }

        private fun queryDisplayName(uri: Uri): String? {
                val cursor = context.contentResolver.query(
                        uri,
                        arrayOf(OpenableColumns.DISPLAY_NAME),
                        null,
                        null,
                        null,
                ) ?: return null
                return cursor.use { c ->
                        if (c.moveToFirst()) c.getString(0) else null
                }
        }

        companion object {
                private val SUPPORTED_EXTS = setOf(
                        "flac", "mp3", "m4a", "ogg", "opus", "wav", "aac",
                )

                fun isSupportedAudio(name: String): Boolean {
                        val dot = name.lastIndexOf('.')
                        if (dot <= 0) {
                                return false
                        }
                        return name.substring(dot + 1).lowercase() in
                                SUPPORTED_EXTS
                }

                private fun stripExtension(text: String, ext: String): String {
                        val suffix = ".$ext"
                        if (text.length > suffix.length &&
                                text.endsWith(suffix, ignoreCase = true)
                        ) {
                                return text.dropLast(suffix.length)
                        }
                        return text
                }

                /**
                 * 清洗文件名非法字符（与 Windows 版保持一致）。
                 */
                fun sanitizeFilename(raw: String): String {
                        val sb = StringBuilder(raw.length)
                        for (ch in raw) {
                                val bad = ch.code < 0x20 ||
                                        ch in "\\/:*?\"<>|"
                                sb.append(if (bad) '_' else ch)
                        }
                        var out = sb.toString().trim().trim('.')
                        while (out.contains("  ")) {
                                out = out.replace("  ", " ")
                        }
                        return out.take(120).trim().trim('.')
                }

                /**
                 * 按用户自定义文件名顺序重排曲目，未记录的新曲目按原序追加。
                 */
                fun applySavedOrder(
                        tracks: List<TrackItem>,
                        savedOrder: List<String>,
                ): List<TrackItem> {
                        if (savedOrder.isEmpty() || tracks.size <= 1) {
                                return tracks
                        }
                        val rank = HashMap<String, Int>(savedOrder.size)
                        savedOrder.forEachIndexed { idx, name ->
                                rank.putIfAbsent(name, idx)
                        }
                        return tracks.sortedWith(
                                compareBy<TrackItem> {
                                        rank[File(it.path).name]
                                                ?: Int.MAX_VALUE
                                }.thenBy { File(it.path).name.lowercase() },
                        )
                }

                /**
                 * 生成不与已有文件重名的音频目标路径。
                 */
                fun uniqueAudioFile(
                        dir: File,
                        baseName: String,
                        ext: String,
                ): File {
                        var candidate = File(dir, "$baseName.$ext")
                        var idx = 2
                        while (candidate.exists() && idx < 10_000) {
                                candidate = File(dir, "$baseName ($idx).$ext")
                                idx++
                        }
                        return candidate
                }
        }
}
