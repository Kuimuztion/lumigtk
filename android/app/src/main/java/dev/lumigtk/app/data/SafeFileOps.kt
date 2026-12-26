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
         * 校验单段文件名是否安全（禁止空串、`.`、`..`、路径分隔符与控制字符）。
         */
        fun isSafeBaseName(singleName: String): Boolean {
                if (singleName.isEmpty() || singleName == "." ||
                        singleName == ".." || singleName.length > 240
                ) {
                        return false
                }
                return singleName.none {
                        it == '/' || it == '\\' || it.code < 0x20 || it.code == 0x7F
                }
        }

        /**
         * 构造严格位于基准目录下的单段子文件名，拒绝路径分隔符与 `..`。
         */
        fun safeChildFile(baseDir: File, singleName: String): File? {
                if (!isSafeBaseName(singleName)) {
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
                                        if (n < 0) {
                                                break
                                        }
                                        if (n == 0) {
                                                continue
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
                                if (n < 0) {
                                        break
                                }
                                if (n == 0) {
                                        continue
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
                                        if (n < 0) {
                                                break
                                        }
                                        if (n == 0) {
                                                continue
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
                val clean = host.trim().trimEnd('.').lowercase()
                if (clean.isBlank() || clean == "localhost" ||
                        clean.endsWith(".local") ||
                        clean.endsWith(".internal") ||
                        clean.endsWith(".localhost") ||
                        clean.endsWith(".arpa")
                ) {
                        return false
                }
                val addrs = runCatching { InetAddress.getAllByName(clean) }
                        .getOrNull() ?: return false
                if (addrs.isEmpty()) {
                        return false
                }
                return addrs.none { addr ->
                        val b = addr.address
                        val isIpv4Mapped = b.size == 16 &&
                                (0 until 10).all { b[it] == 0.toByte() } &&
                                b[10] == 0xFF.toByte() && b[11] == 0xFF.toByte()
                        val v4 = when {
                                b.size == 4 -> b
                                isIpv4Mapped -> b.copyOfRange(12, 16)
                                else -> null
                        }
                        val isIpv4Blocked = v4 != null && run {
                                val b0 = v4[0].toInt() and 0xFF
                                val b1 = v4[1].toInt() and 0xFF
                                // 保留 RFC 2544 198.18.0.0/15 以兼容 Clash/sing-box/Mihomo TUN Fake-IP 代理
                                b0 == 0 || b0 == 10 || b0 == 127 ||
                                        (b0 == 100 && (b1 and 0xC0) == 64) ||
                                        (b0 == 169 && b1 == 254) ||
                                        (b0 == 172 && (b1 and 0xF0) == 16) ||
                                        (b0 == 192 && b1 == 168) ||
                                        b0 >= 224
                        }
                        val isIpv6Ula = b.size == 16 && !isIpv4Mapped &&
                                (b[0].toInt() and 0xFE) == 0xFC
                        addr.isAnyLocalAddress ||
                                addr.isLoopbackAddress ||
                                addr.isLinkLocalAddress ||
                                addr.isSiteLocalAddress ||
                                addr.isMulticastAddress ||
                                isIpv4Blocked ||
                                isIpv6Ula
                }
        }
}
