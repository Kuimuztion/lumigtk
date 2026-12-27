/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.graphics.Bitmap
import android.graphics.BitmapFactory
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
         * 计算文件内容完整 256 位 SHA-256（64 字符大写十六进制），供自动更新安装包严格核验。
         */
        fun sha256FullHex(file: File, maxBytes: Long = 256L * 1024L * 1024L): String? {
                if (!file.isFile || file.length() <= 0L || file.length() > maxBytes) {
                        return null
                }
                return runCatching {
                        val md = MessageDigest.getInstance("SHA-256")
                        val buf = ByteArray(16384)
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
                        val sb = StringBuilder(64)
                        for (b in dig) {
                                sb.append("%02X".format(b))
                        }
                        sb.toString()
                }.getOrNull()
        }

        /**
         * 计算文件内容 SHA-256 前 16 字节十六进制摘要（32 字符），用于封面内容寻址去重。
         */
        fun sha256ShortHex(file: File, maxBytes: Long = 64L * 1024L * 1024L): String? {
                return sha256FullHex(file, maxBytes)?.take(32)?.lowercase()
        }

        fun isAllowedImageExt(name: String): Boolean {
                val lower = name.lowercase()
                return lower.endsWith(".jpg") || lower.endsWith(".jpeg") ||
                        lower.endsWith(".png") || lower.endsWith(".webp") ||
                        lower.endsWith(".bmp")
        }

        fun isAllowedLrcExt(name: String): Boolean {
                return name.lowercase().endsWith(".lrc")
        }

        /**
         * 校验文件头部魔数为受支持的图像格式（JPEG/PNG/WebP/GIF/BMP/AVIF），
         * 拒绝伪装扩展名的 HTML/脚本/#EXTM3U 播放列表。
         */
        fun isSafeImageFile(file: File): Boolean {
                if (!file.isFile || file.length() < 12L) return false
                val hdr = ByteArray(16)
                val n = runCatching {
                        file.inputStream().use { it.read(hdr) }
                }.getOrDefault(0)
                if (n < 12) return false
                val b0 = hdr[0].toInt() and 0xFF
                val b1 = hdr[1].toInt() and 0xFF
                val b2 = hdr[2].toInt() and 0xFF
                val b3 = hdr[3].toInt() and 0xFF
                // JPEG
                if (b0 == 0xFF && b1 == 0xD8 && b2 == 0xFF) return true
                // PNG
                if (b0 == 0x89 && b1 == 0x50 && b2 == 0x4E && b3 == 0x47) return true
                // GIF
                if (b0 == 0x47 && b1 == 0x49 && b2 == 0x46 && b3 == 0x38) return true
                // BMP
                if (b0 == 0x42 && b1 == 0x4D) return true
                // WebP (RIFF....WEBP)
                if (b0 == 0x52 && b1 == 0x49 && b2 == 0x46 && b3 == 0x46 &&
                        hdr[8] == 'W'.code.toByte() && hdr[9] == 'E'.code.toByte() &&
                        hdr[10] == 'B'.code.toByte() && hdr[11] == 'P'.code.toByte()
                ) return true
                // AVIF / HEIF (....ftyp)
                if (hdr[4] == 'f'.code.toByte() && hdr[5] == 't'.code.toByte() &&
                        hdr[6] == 'y'.code.toByte() && hdr[7] == 'p'.code.toByte()
                ) return true
                return false
        }

        /**
         * 按归一化裁剪区域 [cropX, cropY, cropW, cropH] 安全解码、裁切并保存为高质量 JPEG。
         */
        fun saveCroppedImageFile(
                srcFile: File,
                dstFile: File,
                cropX: Float,
                cropY: Float,
                cropW: Float,
                cropH: Float,
                maxDim: Int,
        ): Boolean {
                if (!srcFile.isFile || srcFile.length() <= 0L || maxDim < 16) {
                        return false
                }
                return runCatching {
                        val bounds = BitmapFactory.Options().apply {
                                inJustDecodeBounds = true
                        }
                        BitmapFactory.decodeFile(srcFile.absolutePath, bounds)
                        val ow = bounds.outWidth
                        val oh = bounds.outHeight
                        if (ow <= 0 || oh <= 0 || ow > 16384 || oh > 16384) {
                                return@runCatching false
                        }
                        var sample = 1
                        val longest = maxOf(ow, oh)
                        while (longest / (sample * 2) >= maxDim * 2) {
                                sample *= 2
                        }
                        val raw = BitmapFactory.decodeFile(
                                srcFile.absolutePath,
                                BitmapFactory.Options().apply {
                                        inSampleSize = sample
                                },
                        ) ?: return@runCatching false
                        try {
                                val w = raw.width
                                val h = raw.height
                                val nx = cropX.coerceIn(0f, 0.99f)
                                val ny = cropY.coerceIn(0f, 0.99f)
                                val nw = (if (cropW <= 0f) 1f else cropW)
                                        .coerceIn(0.01f, 1f - nx)
                                val nh = (if (cropH <= 0f) 1f else cropH)
                                        .coerceIn(0.01f, 1f - ny)
                                val rx = (nx * w).toInt().coerceIn(0, w - 1)
                                val ry = (ny * h).toInt().coerceIn(0, h - 1)
                                val rw = (nw * w).toInt().coerceIn(1, w - rx)
                                val rh = (nh * h).toInt().coerceIn(1, h - ry)
                                val cropped = Bitmap.createBitmap(raw, rx, ry, rw, rh)
                                try {
                                        val cLong = maxOf(cropped.width, cropped.height)
                                        val finalBmp = if (cLong > maxDim) {
                                                val sc = maxDim.toFloat() / cLong.toFloat()
                                                Bitmap.createScaledBitmap(
                                                        cropped,
                                                        (cropped.width * sc).toInt().coerceAtLeast(1),
                                                        (cropped.height * sc).toInt().coerceAtLeast(1),
                                                        true,
                                                )
                                        } else {
                                                cropped
                                        }
                                        try {
                                                dstFile.parentFile?.mkdirs()
                                                dstFile.outputStream().use { out ->
                                                        finalBmp.compress(
                                                                Bitmap.CompressFormat.JPEG,
                                                                88,
                                                                out,
                                                        )
                                                }
                                                dstFile.isFile && dstFile.length() > 0L
                                        } finally {
                                                if (finalBmp !== cropped) {
                                                        finalBmp.recycle()
                                                }
                                        }
                                } finally {
                                        if (cropped !== raw) {
                                                cropped.recycle()
                                        }
                                }
                        } finally {
                                raw.recycle()
                        }
                }.getOrDefault(false)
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
