/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.File
import java.io.InputStream
import java.io.OutputStream
import java.net.Inet4Address
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.ServerSocket
import java.net.Socket
import java.net.URLDecoder
import java.net.URLEncoder
import java.security.SecureRandom
import kotlin.concurrent.thread

data class LanSyncServerState(
        val running: Boolean = false,
        val endpoint: String = "",
        val pin: String = "",
)

data class LanSyncPullResult(
        val ok: Boolean,
        val audioAdded: Int = 0,
        val coversAdded: Int = 0,
        val lyricsAdded: Int = 0,
        val message: String,
)

/**
 * Android 端 LumiSync v1 局域网零云端增量同步引擎（与 Windows / Linux 100% 互通）。
 * 仅允许局域网私网 IPv4 通信，强制校验 6 位随机 PIN（X-Lumi-Pin）。
 */
class LanSyncManager(
        private val context: Context,
        private val library: TrackLibrary,
        private val coverStore: CoverStore,
        private val lyricsManager: LyricsManager,
        private val metaStore: TrackMetaStore,
) {
        private val lock = Any()
        @Volatile
        private var running = false
        private var serverSocket: ServerSocket? = null
        private var curEndpoint = ""
        private var curPin = ""
        private var pinFailStreak = 0
        private var pinLockUntilMs = 0L

        fun status(): LanSyncServerState = synchronized(lock) {
                LanSyncServerState(running, curEndpoint, curPin)
        }

        fun startServer(): LanSyncServerState {
                synchronized(lock) {
                        if (running) return LanSyncServerState(true, curEndpoint, curPin)
                        val ss = bindRandomPort() ?: return LanSyncServerState(false, "", "")
                        val ip = detectLanIpv4()
                        val pin = String.format("%06d", SecureRandom().nextInt(1_000_000))
                        serverSocket = ss
                        curEndpoint = "$ip:${ss.localPort}"
                        curPin = pin
                        pinFailStreak = 0
                        pinLockUntilMs = 0L
                        running = true
                        thread(name = "lumi-lan-sync", isDaemon = true) {
                                acceptLoop(ss, pin)
                        }
                        return LanSyncServerState(true, curEndpoint, curPin)
                }
        }

        fun stopServer() {
                synchronized(lock) {
                        running = false
                        runCatching { serverSocket?.close() }
                        serverSocket = null
                        curEndpoint = ""
                        curPin = ""
                }
        }

        private fun bindRandomPort(): ServerSocket? {
                val rnd = SecureRandom()
                repeat(20) {
                        val port = 38500 + rnd.nextInt(500)
                        val ss = runCatching {
                                ServerSocket().apply {
                                        reuseAddress = true
                                        bind(InetSocketAddress(port))
                                }
                        }.getOrNull()
                        if (ss != null) return ss
                }
                return null
        }

        private fun acceptLoop(ss: ServerSocket, pin: String) {
                while (running) {
                        val cli = runCatching { ss.accept() }.getOrNull() ?: break
                        runCatching {
                                cli.soTimeout = 10_000
                                cli.use { handleClient(it, pin) }
                        }
                }
        }

        private fun handleClient(cli: Socket, expectedPin: String) {
                val ins = BufferedInputStream(cli.getInputStream())
                val out = cli.getOutputStream()
                val reqLines = readHttpHeaders(ins)
                if (reqLines.isEmpty()) return
                val parts = reqLines[0].split(' ')
                if (parts.size < 2 || parts[0] != "GET") {
                        sendText(out, 405, "Method Not Allowed", "text/plain", "GET only")
                        return
                }
                val now = System.currentTimeMillis()
                val isLocked = synchronized(lock) { pinLockUntilMs > now }
                if (isLocked) {
                        sendText(out, 429, "Too Many Requests", "text/plain", "pin locked")
                        return
                }
                val gotPin = reqLines.firstOrNull {
                        it.startsWith("X-Lumi-Pin:", ignoreCase = true)
                }?.substringAfter(':')?.trim().orEmpty()
                if (!constantTimeEq(gotPin, expectedPin)) {
                        var stopped = false
                        synchronized(lock) {
                                pinFailStreak++
                                if (pinFailStreak >= 10) {
                                        running = false
                                        curPin = ""
                                        runCatching { serverSocket?.close() }
                                        serverSocket = null
                                        stopped = true
                                } else if (pinFailStreak >= 5) {
                                        pinLockUntilMs = System.currentTimeMillis() + 30_000L
                                }
                        }
                        sendText(
                                out, 403, "Forbidden", "text/plain",
                                if (stopped) "service stopped" else "invalid pin",
                        )
                        return
                }
                synchronized(lock) {
                        pinFailStreak = 0
                        pinLockUntilMs = 0L
                }
                val uri = parts[1]
                when {
                        uri == "/api/ping" -> sendText(
                                out, 200, "OK", "application/json",
                                """{"ok":true,"app":"lumigtk","v":1}""",
                        )
                        uri == "/api/manifest" -> sendText(
                                out, 200, "OK", "application/json", buildManifestJson(),
                        )
                        uri.startsWith("/api/file?") -> {
                                val params = parseQuery(uri.substringAfter('?'))
                                val cat = params["cat"].orEmpty()
                                val name = params["name"].orEmpty()
                                val f = resolveCatFile(cat, name)
                                if (f == null || !f.isFile) {
                                        sendText(out, 404, "Not Found", "text/plain", "nf")
                                        return
                                }
                                val hdr = "HTTP/1.1 200 OK\r\n" +
                                        "Content-Type: application/octet-stream\r\n" +
                                        "Content-Length: ${f.length()}\r\n" +
                                        "Connection: close\r\n\r\n"
                                out.write(hdr.toByteArray(Charsets.US_ASCII))
                                f.inputStream().use { fis -> fis.copyTo(out, 65536) }
                                out.flush()
                        }
                        else -> sendText(out, 404, "Not Found", "text/plain", "404")
                }
        }

        private fun buildManifestJson(): String {
                val obj = JSONObject()
                obj.put("app", "lumigtk")
                obj.put("v", 1)
                obj.put("audio", listDirArray(library.audioDir(), true))
                obj.put("covers", listDirArray(coverStore.coversDir(), false))
                obj.put("lyrics", listDirArray(lyricsManager.lyricsDir(), false))
                obj.put("meta", JSONArray(listOf("tags.tsv")))
                return obj.toString()
        }

        private fun listDirArray(dir: File, audioOnly: Boolean): JSONArray {
                val arr = JSONArray()
                dir.listFiles()?.forEach { f ->
                        if (!f.isFile || !SafeFileOps.isSafeBaseName(f.name)) return@forEach
                        if (f.name.contains(".tmp")) return@forEach
                        if (audioOnly && !TrackLibrary.isSupportedAudio(f.name)) return@forEach
                        arr.put(f.name)
                }
                return arr
        }

        private fun resolveCatFile(cat: String, name: String): File? {
                if (!SafeFileOps.isSafeBaseName(name)) return null
                return when (cat) {
                        "audio" -> if (TrackLibrary.isSupportedAudio(name)) {
                                SafeFileOps.safeChildFile(library.audioDir(), name)
                        } else {
                                null
                        }
                        "covers" -> SafeFileOps.safeChildFile(coverStore.coversDir(), name)
                        "lyrics" -> SafeFileOps.safeChildFile(lyricsManager.lyricsDir(), name)
                        "meta" -> if (name == "tags.tsv") {
                                SafeFileOps.safeChildFile(context.filesDir, name)
                        } else {
                                null
                        }
                        else -> null
                }
        }

        fun pullFromPeer(hostPortRaw: String, pinRaw: String): LanSyncPullResult {
                val pin = pinRaw.trim()
                if (pin.length != 6 || !pin.all { it.isDigit() }) {
                        return LanSyncPullResult(false, message = "配对码必须为 6 位数字")
                }
                val clean = hostPortRaw.trim()
                        .removePrefix("http://")
                        .removePrefix("lumisync://")
                val colon = clean.indexOf(':')
                if (colon <= 0) {
                        return LanSyncPullResult(false, message = "地址格式错误，请使用 IP:端口")
                }
                val host = clean.substring(0, colon)
                val port = clean.substring(colon + 1).toIntOrNull() ?: 0
                if (!isPrivateLanIpv4(host) || port !in 1..65535) {
                        return LanSyncPullResult(false, message = "仅允许连接局域网私网 IPv4 设备")
                }
                val manifestStr = httpGetText(host, port, pin, "/api/manifest")
                        ?: return LanSyncPullResult(
                                false,
                                message = "连接局域网设备失败（请核对 IP:端口 与 6 位配对码）",
                        )
                val root = runCatching { JSONObject(manifestStr) }.getOrNull()
                        ?: return LanSyncPullResult(false, message = "对方清单解析失败")

                val na = pullCategory(host, port, pin, root.optJSONArray("audio"), "audio")
                val nc = pullCategory(host, port, pin, root.optJSONArray("covers"), "covers")
                val nl = pullCategory(host, port, pin, root.optJSONArray("lyrics"), "lyrics")
                val tagsTsv = httpGetText(host, port, pin, "/api/file?cat=meta&name=tags.tsv")
                if (!tagsTsv.isNullOrBlank()) {
                        metaStore.mergeTagsTsv(tagsTsv)
                }
                return LanSyncPullResult(
                        ok = true,
                        audioAdded = na,
                        coversAdded = nc,
                        lyricsAdded = nl,
                        message = "局域网同步完成：新增 $na 首曲目、$nc 张封面、$nl 份歌词",
                )
        }

        private fun pullCategory(
                host: String,
                port: Int,
                pin: String,
                arr: JSONArray?,
                cat: String,
        ): Int {
                if (arr == null) return 0
                var added = 0
                for (i in 0 until arr.length()) {
                        val name = arr.optString(i)
                        if (name.isEmpty()) continue
                        val dst = resolveCatFile(cat, name) ?: continue
                        if (dst.exists()) continue
                        val enc = URLEncoder.encode(name, "UTF-8").replace("+", "%20")
                        if (httpGetToFile(host, port, pin, "/api/file?cat=$cat&name=$enc", dst)) {
                                added++
                        }
                }
                return added
        }

        private fun httpGetText(host: String, port: Int, pin: String, path: String): String? {
                return runCatching {
                        Socket().use { s ->
                                s.connect(InetSocketAddress(host, port), 8000)
                                s.soTimeout = 15_000
                                val req = "GET $path HTTP/1.1\r\nHost: $host:$port\r\n" +
                                        "X-Lumi-Pin: $pin\r\nConnection: close\r\n\r\n"
                                s.getOutputStream().write(req.toByteArray(Charsets.US_ASCII))
                                val ins = BufferedInputStream(s.getInputStream())
                                val hdrs = readHttpHeaders(ins)
                                if (hdrs.isEmpty() || !hdrs[0].contains(" 200 ")) return null
                                SafeFileOps.readTextBounded(ins, 4L * 1024L * 1024L)
                        }
                }.getOrNull()
        }

        private fun httpGetToFile(
                host: String,
                port: Int,
                pin: String,
                path: String,
                dst: File,
        ): Boolean {
                val tmp = File(dst.parentFile, "${dst.name}.sync_tmp")
                return runCatching {
                        Socket().use { s ->
                                s.connect(InetSocketAddress(host, port), 8000)
                                s.soTimeout = 30_000
                                val req = "GET $path HTTP/1.1\r\nHost: $host:$port\r\n" +
                                        "X-Lumi-Pin: $pin\r\nConnection: close\r\n\r\n"
                                s.getOutputStream().write(req.toByteArray(Charsets.US_ASCII))
                                val ins = BufferedInputStream(s.getInputStream())
                                val hdrs = readHttpHeaders(ins)
                                if (hdrs.isEmpty() || !hdrs[0].contains(" 200 ")) return false
                                dst.parentFile?.mkdirs()
                                val ok = SafeFileOps.copyStreamBounded(
                                        ins, tmp, MAX_SYNC_FILE_BYTES,
                                )
                                if (!ok) return false
                        }
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                        true
                }.onFailure { tmp.delete() }.getOrDefault(false)
        }

        private fun readHttpHeaders(ins: InputStream): List<String> {
                val sb = StringBuilder()
                var prev = 0
                var count = 0
                while (count < 4096) {
                        val b = ins.read()
                        if (b < 0) break
                        sb.append(b.toChar())
                        count++
                        if (sb.length >= 4 && sb.endsWith("\r\n\r\n")) break
                        prev = b
                }
                val _unused = prev
                return sb.toString().split("\r\n").filter { it.isNotEmpty() }
        }

        private fun parseQuery(q: String): Map<String, String> {
                val map = HashMap<String, String>()
                q.split('&').forEach { pair ->
                        val eq = pair.indexOf('=')
                        if (eq > 0) {
                                val k = pair.substring(0, eq)
                                val v = runCatching {
                                        URLDecoder.decode(pair.substring(eq + 1), "UTF-8")
                                }.getOrDefault("")
                                map[k] = v
                        }
                }
                return map
        }

        private fun sendText(
                out: OutputStream,
                code: Int,
                status: String,
                ctype: String,
                body: String,
        ) {
                val bb = body.toByteArray(Charsets.UTF_8)
                val hdr = "HTTP/1.1 $code $status\r\nContent-Type: $ctype\r\n" +
                        "Content-Length: ${bb.size}\r\nConnection: close\r\n\r\n"
                out.write(hdr.toByteArray(Charsets.US_ASCII))
                out.write(bb)
                out.flush()
        }

        private fun constantTimeEq(a: String, b: String): Boolean {
                if (a.length != b.length || a.isEmpty()) return false
                var diff = 0
                for (i in a.indices) diff = diff or (a[i].code xor b[i].code)
                return diff == 0
        }

        private fun detectLanIpv4(): String {
                runCatching {
                        val ifaces = NetworkInterface.getNetworkInterfaces()
                        while (ifaces.hasMoreElements()) {
                                val ni = ifaces.nextElement()
                                if (!ni.isUp || ni.isLoopback) continue
                                val addrs = ni.inetAddresses
                                while (addrs.hasMoreElements()) {
                                        val a = addrs.nextElement()
                                        if (a is Inet4Address && !a.isLoopbackAddress) {
                                                val ip = a.hostAddress.orEmpty()
                                                if (isPrivateLanIpv4(ip)) return ip
                                        }
                                }
                        }
                }
                return "127.0.0.1"
        }

        companion object {
                private const val MAX_SYNC_FILE_BYTES = 256L * 1024L * 1024L

                fun isPrivateLanIpv4(ip: String): Boolean {
                        val p = ip.split('.')
                        if (p.size != 4) return false
                        val a = p[0].toIntOrNull() ?: return false
                        val b = p[1].toIntOrNull() ?: return false
                        val c = p[2].toIntOrNull() ?: return false
                        val d = p[3].toIntOrNull() ?: return false
                        if (a !in 0..255 || b !in 0..255 || c !in 0..255 || d !in 0..255) {
                                return false
                        }
                        return a == 10 || a == 127 || (a == 192 && b == 168) ||
                                (a == 172 && b in 16..31)
                }
        }
}
