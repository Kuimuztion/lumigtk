/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import java.io.ByteArrayOutputStream
import java.io.File
import java.io.InputStream

/**
 * 统一文件安全边界与有界流复制工具：
 * - 严格防止路径穿越（`..` / 分隔符 / 符号链接逃逸）；
 * - 严格限制外部 URI 与网络流体积，杜绝超大文件导致的 OOM 或磁盘耗尽。
 */
internal object SafeFileOps {
        const val MAX_IMAGE_BYTES = 50L * 1024L * 1024L
        const val MAX_TEXT_BYTES = 2L * 1024L * 1024L
        const val MAX_AUDIO_BYTES = 500L * 1024L * 1024L

        /**
         * 校验目标文件规范路径是否严格位于基准目录内部。
         */
        fun isWithinDir(baseDir: File, target: File): Boolean {
                val basePath = runCatching { baseDir.canonicalPath }
                        .getOrNull() ?: return false
                val targetPath = runCatching { target.canonicalPath }
                        .getOrNull() ?: return false
                val prefix = if (basePath.endsWith(File.separator)) {
                        basePath
                } else {
                        basePath + File.separator
                }
                return targetPath.startsWith(prefix)
        }

        /**
         * 构造严格位于基准目录下的单段子文件名，拒绝路径分隔符与 `..`。
         */
        fun safeChildFile(baseDir: File, singleName: String): File? {
                if (singleName.isEmpty() || singleName == "." ||
                        singleName == ".."
                ) {
                        return null
                }
                if (singleName.any { it == '/' || it == '\\' || it == '\u0000' }) {
                        return null
                }
                val child = File(baseDir, singleName)
                return if (isWithinDir(baseDir, child)) child else null
        }

        /**
         * 有界流复制到目标文件；超出 maxBytes 立即中止并删除残片。
         */
        fun copyStreamBounded(
                ins: InputStream,
                dst: File,
                maxBytes: Long,
        ): Boolean {
                var total = 0L
                val buf = ByteArray(16 * 1024)
                val ok = runCatching {
                        dst.outputStream().use { out ->
                                while (true) {
                                        val n = ins.read(buf)
                                        if (n <= 0) {
                                                break
                                        }
                                        total += n
                                        if (total > maxBytes) {
                                                return@runCatching false
                                        }
                                        out.write(buf, 0, n)
                                }
                        }
                        total > 0L
                }.getOrDefault(false)
                if (!ok) {
                        dst.delete()
                }
                return ok
        }

        /**
         * 有界 UTF-8 文本读取；超出 maxBytes 返回 null 防止 OOM。
         */
        fun readTextBounded(ins: InputStream, maxBytes: Long): String? {
                val out = ByteArrayOutputStream()
                val buf = ByteArray(8 * 1024)
                var total = 0L
                return runCatching {
                        while (true) {
                                val n = ins.read(buf)
                                if (n <= 0) {
                                        break
                                }
                                total += n
                                if (total > maxBytes) {
                                        return@runCatching null
                                }
                                out.write(buf, 0, n)
                        }
                        out.toString(Charsets.UTF_8.name())
                }.getOrNull()
        }
}
