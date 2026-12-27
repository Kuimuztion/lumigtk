/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.os.Build
import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.File
import java.io.InputStream
import java.io.OutputStream
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.ServerSocket
import java.net.Socket
import java.net.URLDecoder
import java.net.URLEncoder
import java.security.SecureRandom
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

data class LanSyncPeer(
        val name: String,
        val endpoint: String,
        val port: Int,
)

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
        private val playlistStore: PlaylistStore? = null,
) {
        private data class IpState(
                var active: Int = 0,
                var fails: Int = 0,
                var lockUntilMs: Long = 0L,
                var lastSeenMs: Long = 0L,
        )

        private val lock = Any()
        @Volatile
        private var running = false
        private val activeClients = AtomicInteger(0)
        private val ipStates = HashMap<String, IpState>()
        private var serverSocket: ServerSocket? = null
        private var discSocket: DatagramSocket? = null
        private var curEndpoint = ""
        private var curPin = ""
        private var curPort = 0
        private var curIp = ""

        private fun getIpStateLocked(ip: String, now: Long): IpState {
                ipStates[ip]?.let { return it }
                if (ipStates.size >= 32) {
                        val evict = ipStates.entries
                                .filter { it.value.active == 0 }
                                .minByOrNull { it.value.lastSeenMs }?.key
                        if (evict != null) ipStates.remove(evict)
                }
                return IpState(lastSeenMs = now).also { ipStates[ip] = it }
        }

        fun status(): LanSyncServerState = synchronized(lock) {
                LanSyncServerState(running, curEndpoint, curPin)
        }

        fun startServer(): LanSyncServerState {
                synchronized(lock) {
                        if (running) return LanSyncServerState(true, curEndpoint, curPin)
                        val ip = detectLanIpv4()
                        val ss = bindRandomPort(ip) ?: return LanSyncServerState(false, "", "")
                        val pin = String.format("%06d", SecureRandom().nextInt(1_000_000))
                        ipStates.clear()
                        serverSocket = ss
                        curIp = ip
                        curPort = ss.localPort
                        curEndpoint = "$ip:${ss.localPort}"
                        curPin = pin
                        running = true
                        thread(name = "lumi-lan-sync", isDaemon = true) {
                                acceptLoop(ss, pin)
                        }
                        startDiscoveryResponder(ss.localPort)
                        return LanSyncServerState(true, curEndpoint, curPin)
                }
        }

        fun stopServer() {
                synchronized(lock) {
                        running = false
                        runCatching { serverSocket?.close() }
                        serverSocket = null
                        runCatching { discSocket?.close() }
                        discSocket = null
                        curEndpoint = ""
                        curPin = ""
                        curPort = 0
                        curIp = ""
                }
        }

        private fun startDiscoveryResponder(port: Int) {
                val ds = runCatching {
                        DatagramSocket(null).apply {
                                reuseAddress = true
                                bind(InetSocketAddress(SYNC_DISC_PORT))
                        }
                }.getOrNull() ?: return
                discSocket = ds
                val devName = (Build.MODEL ?: "Android").replace(Regex("[\\r\\n]"), " ").take(40)
                thread(name = "lumi-lan-disc", isDaemon = true) {
                        val buf = ByteArray(128)
                        while (running) {
                                val pkt = DatagramPacket(buf, buf.size)
                                val ok = runCatching { ds.receive(pkt); true }.getOrDefault(false)
                                if (!ok) break
                                val peerIp = pkt.address?.hostAddress.orEmpty()
                                if (!isPrivateLanIpv4(peerIp)) continue
                                val msg = String(pkt.data, 0, pkt.length, Charsets.US_ASCII)
                                if (msg.startsWith(SYNC_DISC_REQ)) {
                                        val rep = "LUMISYNC_HERE_V1 $port $devName"
                                                .toByteArray(Charsets.UTF_8)
                                        val outPkt = DatagramPacket(
                                                rep, rep.size, pkt.address, pkt.port,
                                        )
                                        runCatching { ds.send(outPkt) }
                                }
                        }
                }
        }

        /**
         * 发送局域网 UDP 广播探测并收集附近在线 LumiSync 设备列表。
         */
        fun discoverPeers(waitMs: Int = 600): List<LanSyncPeer> {
                val out = ArrayList<LanSyncPeer>()
                val seen = HashSet<String>()
                val myEp = synchronized(lock) { curEndpoint }
                runCatching {
                        DatagramSocket().use { s ->
                                s.broadcast = true
                                s.soTimeout = 180
                                val req = SYNC_DISC_REQ.toByteArray(Charsets.US_ASCII)
                                val bcast = InetAddress.getByName("255.255.255.255")
                                s.send(DatagramPacket(req, req.size, bcast, SYNC_DISC_PORT))
                                val deadline = System.currentTimeMillis() + waitMs.coerceIn(200, 1500)
                                val buf = ByteArray(256)
                                while (System.currentTimeMillis() < deadline && out.size < 8) {
                                        val pkt = DatagramPacket(buf, buf.size)
                                        val got = runCatching { s.receive(pkt); true }.getOrDefault(false)
                                        if (!got) continue
                                        val txt = String(pkt.data, 0, pkt.length, Charsets.UTF_8).trim()
                                        if (!txt.startsWith("LUMISYNC_HERE_V1 ")) continue
                                        val rest = txt.removePrefix("LUMISYNC_HERE_V1 ").trim()
                                        val sp = rest.indexOf(' ')
                                        val portStr = if (sp > 0) rest.substring(0, sp) else rest
                                        val name = if (sp > 0) rest.substring(sp + 1).trim() else "LumiGTK"
                                        val port = portStr.toIntOrNull() ?: continue
                                        if (port !in 1..65535) continue
                                        val ip = pkt.address?.hostAddress.orEmpty()
                                        if (!isPrivateLanIpv4(ip)) continue
                                        val ep = "$ip:$port"
                                        if (ep == myEp || !seen.add(ep)) continue
                                        out.add(LanSyncPeer(name.ifBlank { "LumiGTK" }, ep, port))
                                }
                        }
                }
                return out
        }

        private fun bindRandomPort(bindIp: String): ServerSocket? {
                val rnd = SecureRandom()
                val bindAddr = runCatching { InetAddress.getByName(bindIp) }
                        .getOrElse { InetAddress.getLoopbackAddress() }
                repeat(20) {
                        val port = 38500 + rnd.nextInt(500)
                        val ss = runCatching {
                                ServerSocket().apply {
                                        reuseAddress = true
                                        bind(InetSocketAddress(bindAddr, port))
                                }
                        }.getOrNull()
                        if (ss != null) return ss
                }
                return null
        }

        private fun acceptLoop(ss: ServerSocket, pin: String) {
                while (running) {
                        val cli = runCatching { ss.accept() }.getOrNull() ?: break
                        val peerIp = cli.inetAddress?.hostAddress.orEmpty()
                        if (!isPrivateLanIpv4(peerIp)) {
                                runCatching { cli.close() }
                                continue
                        }
                        if (activeClients.incrementAndGet() > MAX_CONCURRENT_CLIENTS) {
                                activeClients.decrementAndGet()
                                runCatching {
                                        cli.use {
                                                sendText(
                                                        it.getOutputStream(),
                                                        503,
                                                        "Busy",
                                                        "text/plain",
                                                        "busy",
                                                )
                                        }
                                }
                                continue
                        }
                        val allowed = synchronized(lock) {
                                val st = getIpStateLocked(peerIp, System.currentTimeMillis())
                                if (st.active >= MAX_PER_IP_CLIENTS) {
                                        false
                                } else {
                                        st.active++
                                        st.lastSeenMs = System.currentTimeMillis()
                                        true
                                }
                        }
                        if (!allowed) {
                                activeClients.decrementAndGet()
                                runCatching {
                                        cli.use {
                                                sendText(
                                                        it.getOutputStream(),
                                                        429,
                                                        "Too Many Requests",
                                                        "text/plain",
                                                        "too many connections",
                                                )
                                        }
                                }
                                continue
                        }
                        thread(name = "lumi-lan-cli", isDaemon = true) {
                                try {
                                        cli.soTimeout = 2_000
                                        cli.use { handleClient(it, peerIp, pin) }
                                } catch (_: Throwable) {
                                } finally {
                                        synchronized(lock) {
                                                ipStates[peerIp]?.let { st ->
                                                        if (st.active > 0) st.active--
                                                }
                                        }
                                        activeClients.decrementAndGet()
                                }
                        }
                }
        }

        private fun handleClient(cli: Socket, peerIp: String, expectedPin: String) {
                val ins = BufferedInputStream(cli.getInputStream())
                val out = cli.getOutputStream()
                val reqLines = readHttpHeaders(ins, cli)
                if (reqLines.isEmpty()) return
                val parts = reqLines[0].split(' ')
                if (parts.size < 2 || parts[0] != "GET") {
                        sendText(out, 405, "Method Not Allowed", "text/plain", "GET only")
                        return
                }
                val now = System.currentTimeMillis()
                val isLocked = synchronized(lock) {
                        val st = getIpStateLocked(peerIp, now)
                        st.lockUntilMs > now
                }
                if (isLocked) {
                        sendText(out, 429, "Too Many Requests", "text/plain", "pin locked")
                        return
                }
                val gotPin = reqLines.firstOrNull {
                        it.startsWith("X-Lumi-Pin:", ignoreCase = true)
                }?.substringAfter(':')?.trim().orEmpty()
                if (!constantTimeEq(gotPin, expectedPin)) {
                        var nowLocked = false
                        synchronized(lock) {
                                val ts = System.currentTimeMillis()
                                val st = getIpStateLocked(peerIp, ts)
                                st.fails++
                                st.lastSeenMs = ts
                                if (st.fails >= 5) {
                                        val shift = (st.fails - 5).coerceIn(0, 4)
                                        val dur = (30_000L shl shift).coerceAtMost(300_000L)
                                        st.lockUntilMs = ts + dur
                                        nowLocked = true
                                }
                        }
                        sendText(
                                out,
                                if (nowLocked) 429 else 403,
                                if (nowLocked) "Too Many Requests" else "Forbidden",
                                "text/plain",
                                if (nowLocked) "pin locked" else "invalid pin",
                        )
                        return
                }
                synchronized(lock) {
                        ipStates[peerIp]?.let { st ->
                                st.fails = 0
                                st.lockUntilMs = 0L
                        }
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
                                if (cat == "meta" && name == "covers.tsv") {
                                        sendText(
                                                out, 200, "OK",
                                                "text/plain; charset=utf-8",
                                                coverStore.exportCoversTsv(),
                                        )
                                        return
                                }
                                if (cat == "meta" && (name == "playlists.tsv" || name == "favorites.tsv") &&
                                        playlistStore != null
                                ) {
                                        val txt = if (name == "favorites.tsv") {
                                                buildFavoritesTsv()
                                        } else {
                                                buildPlaylistsTsv()
                                        }
                                        sendText(out, 200, "OK", "text/plain; charset=utf-8", txt)
                                        return
                                }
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
                obj.put("meta", JSONArray(listOf("tags.tsv", "playlists.tsv", "favorites.tsv", "covers.tsv")))
                return obj.toString()
        }

        private fun buildFavoritesTsv(): String {
                val favs = playlistStore?.loadFavorites().orEmpty()
                val sb = StringBuilder("# lumigtk-favorites v1\n")
                favs.forEach { sb.append(it).append('\n') }
                return sb.toString()
        }

        private fun buildPlaylistsTsv(): String {
                val pls = playlistStore?.loadPlaylists().orEmpty()
                val sb = StringBuilder("# lumigtk-playlists v1\n")
                for (pl in pls) {
                        sb.append("P\t").append(pl.id).append('\t')
                                .append(pl.name.replace('\t', ' ').replace('\n', ' '))
                                .append('\t').append('\n')
                        for (tr in pl.trackNames) {
                                sb.append("T\t").append(pl.id).append('\t')
                                        .append(tr).append('\n')
                        }
                }
                return sb.toString()
        }

        private fun mergeRemoteFavoritesTsv(tsv: String): Int {
                val ps = playlistStore ?: return 0
                val cur = ps.loadFavorites().toMutableList()
                var added = 0
                tsv.removePrefix("\uFEFF").lineSequence().forEach { raw ->
                        val fn = raw.trim()
                        if (fn.isNotEmpty() && !fn.startsWith("#") &&
                                SafeFileOps.isSafeBaseName(fn) &&
                                cur.none { it.equals(fn, ignoreCase = true) }
                        ) {
                                cur.add(fn)
                                added++
                        }
                }
                if (added > 0) ps.saveFavorites(cur)
                return added
        }

        private fun mergeRemotePlaylistsTsv(tsv: String): Int {
                val ps = playlistStore ?: return 0
                val cur = ps.loadPlaylists().toMutableList()
                val idToName = HashMap<String, String>()
                var curName = ""
                var added = 0
                var dirty = false
                tsv.removePrefix("\uFEFF").lineSequence().forEach { raw ->
                        val line = raw.trimEnd('\r', '\n')
                        if (line.isBlank() || line.startsWith("#")) return@forEach
                        if (line.startsWith("P\t")) {
                                val cols = line.substring(2).split('\t')
                                if (cols.size >= 2 && cols[0].isNotBlank() && cols[1].isNotBlank()) {
                                        val rid = cols[0].trim()
                                        val rname = cols[1].trim().take(64)
                                        curName = rname
                                        idToName[rid] = rname
                                        if (cur.none { it.name.equals(rname, ignoreCase = true) }) {
                                                val newId = java.util.UUID.randomUUID()
                                                        .toString().replace("-", "").take(12)
                                                cur.add(
                                                        dev.lumigtk.app.model.PlaylistItem(
                                                                id = newId,
                                                                name = rname,
                                                        ),
                                                )
                                                dirty = true
                                        }
                                }
                        } else if (line.startsWith("T\t")) {
                                val cols = line.substring(2).split('\t')
                                val (tname, trk) = when {
                                        cols.size >= 2 -> (idToName[cols[0].trim()].orEmpty()) to cols[1].trim()
                                        cols.size == 1 -> curName to cols[0].trim()
                                        else -> "" to ""
                                }
                                if (tname.isNotEmpty() && SafeFileOps.isSafeBaseName(trk)) {
                                        val idx = cur.indexOfFirst {
                                                it.name.equals(tname, ignoreCase = true)
                                        }
                                        if (idx >= 0 && cur[idx].trackNames.none {
                                                        it.equals(trk, ignoreCase = true)
                                                }
                                        ) {
                                                cur[idx] = cur[idx].copy(
                                                        trackNames = cur[idx].trackNames + trk,
                                                )
                                                added++
                                                dirty = true
                                        }
                                }
                        }
                }
                if (dirty) ps.savePlaylists(cur)
                return added
        }

        private fun listDirArray(dir: File, audioOnly: Boolean): JSONArray {
                val arr = JSONArray()
                dir.listFiles()?.forEach { f ->
                        if (arr.length() >= MAX_MANIFEST_ITEMS) return@forEach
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
                        "covers" -> if (SafeFileOps.isAllowedImageExt(name)) {
                                SafeFileOps.safeChildFile(coverStore.coversDir(), name)
                        } else {
                                null
                        }
                        "lyrics" -> if (SafeFileOps.isAllowedLrcExt(name)) {
                                SafeFileOps.safeChildFile(lyricsManager.lyricsDir(), name)
                        } else {
                                null
                        }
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
                val favTsv = httpGetText(host, port, pin, "/api/file?cat=meta&name=favorites.tsv")
                val nf = if (!favTsv.isNullOrBlank()) mergeRemoteFavoritesTsv(favTsv) else 0
                val plTsv = httpGetText(host, port, pin, "/api/file?cat=meta&name=playlists.tsv")
                val np = if (!plTsv.isNullOrBlank()) mergeRemotePlaylistsTsv(plTsv) else 0
                val covTsv = httpGetText(host, port, pin, "/api/file?cat=meta&name=covers.tsv")
                if (!covTsv.isNullOrBlank()) coverStore.mergeCoversTsv(covTsv)
                return LanSyncPullResult(
                        ok = true,
                        audioAdded = na,
                        coversAdded = nc,
                        lyricsAdded = nl,
                        message = "局域网同步完成：+$na 曲目、+$nc 封面、+$nl 歌词、+$nf 收藏、+$np 歌单条目",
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
                        if (httpGetToFile(
                                        host, port, pin,
                                        "/api/file?cat=$cat&name=$enc",
                                        dst,
                                        verifyImage = (cat == "covers"),
                                )
                        ) {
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
                                val hdrs = readHttpHeaders(ins, s)
                                if (hdrs.isEmpty() || !hdrs[0].contains(" 200 ")) return null
                                SafeFileOps.readTextBounded(ins, 4L * 1024L * 1024L)
                        }
                }.getOrNull()
        }

        private fun parseContentLength(hdrs: List<String>): Long? {
                val line = hdrs.firstOrNull {
                        it.startsWith("Content-Length:", ignoreCase = true)
                } ?: return null
                return line.substringAfter(':').trim().toLongOrNull()
        }

        private fun httpGetToFile(
                host: String,
                port: Int,
                pin: String,
                path: String,
                dst: File,
                verifyImage: Boolean = false,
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
                                val hdrs = readHttpHeaders(ins, s)
                                if (hdrs.isEmpty() || !hdrs[0].contains(" 200 ")) return false
                                val expectLen = parseContentLength(hdrs) ?: return false
                                if (expectLen < 0L || expectLen > MAX_SYNC_FILE_BYTES) return false
                                dst.parentFile?.mkdirs()
                                val ok = SafeFileOps.copyStreamBounded(
                                        ins, tmp, MAX_SYNC_FILE_BYTES,
                                )
                                if (!ok || tmp.length() != expectLen) {
                                        tmp.delete()
                                        return false
                                }
                                if (verifyImage && !SafeFileOps.isSafeImageFile(tmp)) {
                                        tmp.delete()
                                        return false
                                }
                        }
                        if (!tmp.renameTo(dst)) {
                                tmp.copyTo(dst, overwrite = true)
                                tmp.delete()
                        }
                        true
                }.onFailure { tmp.delete() }.getOrDefault(false)
        }

        private fun readHttpHeaders(ins: InputStream, sock: Socket): List<String> {
                val sb = StringBuilder()
                val deadline = System.currentTimeMillis() + HDR_DEADLINE_MS
                var count = 0
                while (count < 4096) {
                        val rem = deadline - System.currentTimeMillis()
                        if (rem <= 0L) return emptyList()
                        runCatching { sock.soTimeout = rem.coerceIn(200L, 2_000L).toInt() }
                        val b = ins.read()
                        if (b < 0) break
                        sb.append(b.toChar())
                        count++
                        if (sb.length >= 4 && sb.endsWith("\r\n\r\n")) {
                                return sb.toString().split("\r\n").filter { it.isNotEmpty() }
                        }
                }
                return emptyList()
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
                private const val SYNC_DISC_PORT = 38499
                private const val SYNC_DISC_REQ = "LUMISYNC_DISC_V1"
                private const val MAX_CONCURRENT_CLIENTS = 8
                private const val MAX_PER_IP_CLIENTS = 4
                private const val HDR_DEADLINE_MS = 5_000L
                private const val MAX_MANIFEST_ITEMS = 10_000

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
