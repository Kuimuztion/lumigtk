/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import java.io.ByteArrayOutputStream
import java.io.File
import java.io.InputStream
import java.net.InetAddress
import java.security.MessageDigest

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

        /**
         * 计算文件内容 SHA-256 前 16 字节十六进制摘要（32 字符），用于封面内容寻址去重。
         */
        fun sha256ShortHex(file: File, maxBytes: Long = 64L * 1024L * 1024L): String? {
                if (!file.isFile || file.length() <= 0L || file.length() > maxBytes) {
                        return null
                }
                return runCatching {
                        val md = MessageDigest.getInstance("SHA-256")
                        val buf = ByteArray(8192)
                        file.inputStream().use { ins ->
                                while (true) {
                                        val n = ins.read(buf)
                                        if (n <= 0) {
                                                break
                                        }
                                        md.update(buf, 0, n)
                                }
                        }
                        val dig = md.digest()
                        val sb = StringBuilder(32)
                        for (i in 0 until 16) {
                                sb.append("%02x".format(dig[i]))
                        }
                        sb.toString()
                }.getOrNull()
        }

        /**
         * 校验主机名解析结果仅指向公网地址，防御 SSRF / 内网探测。
         */
        fun isPublicHost(host: String): Boolean {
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
}
