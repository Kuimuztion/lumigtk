/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.media.AudioFormat
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaMuxer
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.log10
import kotlin.math.pow
import kotlin.math.sqrt

/**
 * Android 原生音频响度均衡（ReplayGain）、10Hz 能量律动包络与无损片头/片尾裁剪引擎。
 * - 使用 MediaExtractor + MediaCodec 轻量抽样解码计算整曲 RMS 响度与 10Hz 能量包络；
 * - 使用 MediaExtractor + MediaMuxer 实现毫秒级无损裁剪（零重新编码损失）并原子替换原文件。
 */
class AudioFxEngine(private val context: Context) {
        private val lock = Any()
        private var gainCache: MutableMap<String, Float>? = null
        @Volatile
        private var activeTrackName: String = ""
        @Volatile
        private var activeEnvelope: ByteArray? = null

        private fun envelopesDir(): File {
                return File(context.filesDir, "envelopes").apply { mkdirs() }
        }

        private fun replayGainFile(): File {
                return File(context.filesDir, "replaygain.tsv")
        }

        private fun envelopeFileFor(trackFileName: String): File {
                val h = fnv1aLower(trackFileName)
                val name = String.format("%016x.env", h)
                return File(envelopesDir(), name)
        }

        private fun ensureGainCacheLocked(): MutableMap<String, Float> {
                val existing = gainCache
                if (existing != null) return existing
                val loaded = loadGainMapLocked()
                gainCache = loaded
                return loaded
        }

        fun reloadCache() {
                synchronized(lock) {
                        gainCache = null
                }
        }

        fun getGainDb(trackFileName: String): Float? {
                if (trackFileName.isEmpty()) return null
                synchronized(lock) {
                        return ensureGainCacheLocked()[trackFileName]
                }
        }

        /**
         * 将当前活跃 10Hz 包络重采样为固定条数波形柱 [0f, 1f]，供波形进度条零开销渲染。
         */
        fun sampleWaveform(barCount: Int): List<Float> {
                val env = activeEnvelope ?: return emptyList()
                if (env.isEmpty() || barCount <= 0) return emptyList()
                val raw = FloatArray(barCount)
                val n = env.size
                var minV = 1.0f
                var maxV = 0.0f
                for (i in 0 until barCount) {
                        val s0 = ((i.toLong() * n) / barCount).toInt().coerceIn(0, n - 1)
                        val s1 = (((i + 1L) * n) / barCount).toInt().coerceIn(s0 + 1, n)
                        var sumSq = 0.0
                        var cnt = 0
                        for (k in s0 until s1) {
                                val v = (env[k].toInt() and 0xFF) / 255.0
                                sumSq += v * v
                                cnt++
                        }
                        val rms = if (cnt > 0) sqrt(sumSq / cnt).toFloat() else 0f
                        raw[i] = rms
                        if (rms < minV) minV = rms
                        if (rms > maxV) maxV = rms
                }
                val span = maxV - minV
                val out = ArrayList<Float>(barCount)
                for (i in 0 until barCount) {
                        val v = if (span > 0.03f) {
                                val nv = ((raw[i] - minV) / span).coerceIn(0f, 1f)
                                0.08f + 0.92f * nv.toDouble().pow(1.35).toFloat()
                        } else {
                                raw[i]
                        }
                        out.add(v)
                }
                return out
        }

        fun readEnvelopeSnapshot(trackFileName: String): ByteArray? {
                if (trackFileName.isEmpty()) return null
                val f = envelopeFileFor(trackFileName)
                if (!f.isFile || f.length() < 12L || f.length() > 12L + MAX_ENV_SAMPLES) {
                        return null
                }
                val raw = runCatching { f.readBytes() }.getOrNull() ?: return null
                if (raw.size < 12 ||
                        raw[0] != 'L'.code.toByte() ||
                        raw[1] != 'E'.code.toByte() ||
                        raw[2] != 'N'.code.toByte() ||
                        raw[3] != 'V'.code.toByte()
                ) {
                        return null
                }
                val bb = ByteBuffer.wrap(raw, 4, 8).order(ByteOrder.LITTLE_ENDIAN)
                val hz = bb.int
                val cnt = bb.int
                if (hz != ENV_HZ || cnt <= 0 || raw.size < 12 + cnt) {
                        return null
                }
                return raw.copyOfRange(12, 12 + cnt)
        }

        fun commitActiveEnvelope(trackFileName: String, env: ByteArray?) {
                synchronized(lock) {
                        activeTrackName = if (env != null) trackFileName else ""
                        activeEnvelope = env
                }
        }

        fun loadEnvelope(trackFileName: String): Boolean {
                val env = readEnvelopeSnapshot(trackFileName) ?: return false
                commitActiveEnvelope(trackFileName, env)
                return true
        }

        fun clearActiveEnvelope() {
                synchronized(lock) {
                        activeTrackName = ""
                        activeEnvelope = null
                }
        }

        fun sampleEnergy(posMs: Long): Float {
                val env = activeEnvelope ?: return 0f
                if (env.isEmpty()) return 0f
                val safeMs = posMs.coerceAtLeast(0L)
                val fidx = (safeMs / 1000.0) * ENV_HZ
                val i0 = fidx.toInt().coerceIn(0, env.lastIndex)
                if (i0 >= env.lastIndex) {
                        return (env[env.lastIndex].toInt() and 0xFF) / 255f
                }
                val frac = (fidx - i0).toFloat()
                val v0 = (env[i0].toInt() and 0xFF) / 255f
                val v1 = (env[i0 + 1].toInt() and 0xFF) / 255f
                return (v0 + (v1 - v0) * frac).coerceIn(0f, 1f)
        }

        /**
         * 同步分析单曲响度与 10Hz 能量包络（建议在 Dispatchers.IO 调用）。
         * 返回计算得到的响度补偿 dB；失败返回 null。
         */
        fun analyzeTrack(audioPath: String, trackFileName: String): Float? {
                if (audioPath.isEmpty() || trackFileName.isEmpty()) return null
                val envFile = envelopeFileFor(trackFileName)
                val existing = getGainDb(trackFileName)
                if (existing != null && envFile.isFile) {
                        return existing
                }
                val result = runCatching {
                        decodeAndMeasure(File(audioPath), envFile)
                }.getOrNull() ?: return null
                synchronized(lock) {
                        val map = ensureGainCacheLocked()
                        map[trackFileName] = result
                        saveGainMapLocked(map)
                }
                return result
        }

        private fun decodeAndMeasure(src: File, envOut: File): Float? {
                if (!src.isFile) return null
                val extractor = MediaExtractor()
                var decoder: MediaCodec? = null
                try {
                        extractor.setDataSource(src.absolutePath)
                        var trackIdx = -1
                        var inFmt: MediaFormat? = null
                        for (i in 0 until extractor.trackCount) {
                                val fmt = extractor.getTrackFormat(i)
                                val mime = fmt.getString(MediaFormat.KEY_MIME).orEmpty()
                                if (mime.startsWith("audio/")) {
                                        trackIdx = i
                                        inFmt = fmt
                                        break
                                }
                        }
                        if (trackIdx < 0 || inFmt == null) return null
                        extractor.selectTrack(trackIdx)
                        val mime = inFmt.getString(MediaFormat.KEY_MIME) ?: return null
                        val sampleRate = inFmt.getInteger(MediaFormat.KEY_SAMPLE_RATE)
                                .coerceAtLeast(8000)
                        val channels = inFmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                                .coerceAtLeast(1)
                        val dec = MediaCodec.createDecoderByType(mime)
                        decoder = dec
                        dec.configure(inFmt, null, null, 0)
                        dec.start()

                        val framesPerBin = (sampleRate / ENV_HZ).coerceAtLeast(1)
                        val rmsList = ArrayList<Float>(1024)
                        var binSq = 0.0
                        var binCnt = 0
                        var totalSq = 0.0
                        var totalN = 0L
                        var peakRms = 0.001f
                        var pcmEnc = AudioFormat.ENCODING_PCM_16BIT

                        val info = MediaCodec.BufferInfo()
                        var inEos = false
                        var outEos = false
                        while (!outEos && rmsList.size < MAX_ENV_SAMPLES) {
                                if (!inEos) {
                                        val idx = dec.dequeueInputBuffer(5000L)
                                        if (idx >= 0) {
                                                val buf = dec.getInputBuffer(idx)
                                                if (buf != null) {
                                                        val n = extractor.readSampleData(buf, 0)
                                                        if (n < 0) {
                                                                dec.queueInputBuffer(
                                                                        idx, 0, 0, 0L,
                                                                        MediaCodec.BUFFER_FLAG_END_OF_STREAM,
                                                                )
                                                                inEos = true
                                                        } else {
                                                                dec.queueInputBuffer(
                                                                        idx, 0, n, extractor.sampleTime, 0,
                                                                )
                                                                extractor.advance()
                                                        }
                                                }
                                        }
                                }
                                val outIdx = dec.dequeueOutputBuffer(info, 5000L)
                                when {
                                        outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                                                val ofmt = dec.outputFormat
                                                if (ofmt.containsKey(MediaFormat.KEY_PCM_ENCODING)) {
                                                        pcmEnc = ofmt.getInteger(
                                                                MediaFormat.KEY_PCM_ENCODING,
                                                        )
                                                }
                                        }
                                        outIdx >= 0 -> {
                                                if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) {
                                                        outEos = true
                                                }
                                                val obuf = dec.getOutputBuffer(outIdx)
                                                if (obuf != null && info.size > 0) {
                                                        obuf.position(info.offset)
                                                        obuf.limit(info.offset + info.size)
                                                        val slice = obuf.slice()
                                                                .order(ByteOrder.LITTLE_ENDIAN)
                                                        val frameStep = 4
                                                        val chCount = channels.coerceAtLeast(1)
                                                        when (pcmEnc) {
                                                                AudioFormat.ENCODING_PCM_16BIT -> {
                                                                        val sbuf = slice.asShortBuffer()
                                                                        val frames = sbuf.remaining() / chCount
                                                                        var f = 0
                                                                        while (f < frames) {
                                                                                val base = f * chCount
                                                                                var chSq = 0.0
                                                                                for (c in 0 until chCount) {
                                                                                        val v = sbuf.get(base + c) / 32768.0
                                                                                        chSq += v * v
                                                                                }
                                                                                val avgSq = chSq / chCount
                                                                                binSq += avgSq
                                                                                totalSq += avgSq
                                                                                binCnt += frameStep
                                                                                totalN += 1L
                                                                                if (binCnt >= framesPerBin) {
                                                                                        val rms = sqrt(binSq / (binCnt / frameStep.toDouble()).coerceAtLeast(1.0)).toFloat()
                                                                                        if (rms > peakRms) peakRms = rms
                                                                                        if (rmsList.size < MAX_ENV_SAMPLES) rmsList.add(rms)
                                                                                        binSq = 0.0
                                                                                        binCnt = 0
                                                                                }
                                                                                f += frameStep
                                                                        }
                                                                }
                                                                AudioFormat.ENCODING_PCM_FLOAT -> {
                                                                        val fbuf = slice.asFloatBuffer()
                                                                        val frames = fbuf.remaining() / chCount
                                                                        var f = 0
                                                                        while (f < frames) {
                                                                                val base = f * chCount
                                                                                var chSq = 0.0
                                                                                for (c in 0 until chCount) {
                                                                                        val v = fbuf.get(base + c).toDouble().coerceIn(-1.0, 1.0)
                                                                                        chSq += v * v
                                                                                }
                                                                                val avgSq = chSq / chCount
                                                                                binSq += avgSq
                                                                                totalSq += avgSq
                                                                                binCnt += frameStep
                                                                                totalN += 1L
                                                                                if (binCnt >= framesPerBin) {
                                                                                        val rms = sqrt(binSq / (binCnt / frameStep.toDouble()).coerceAtLeast(1.0)).toFloat()
                                                                                        if (rms > peakRms) peakRms = rms
                                                                                        if (rmsList.size < MAX_ENV_SAMPLES) rmsList.add(rms)
                                                                                        binSq = 0.0
                                                                                        binCnt = 0
                                                                                }
                                                                                f += frameStep
                                                                        }
                                                                }
                                                                AudioFormat.ENCODING_PCM_24BIT_PACKED -> {
                                                                        val stride = 3 * chCount
                                                                        val frames = slice.remaining() / stride
                                                                        var f = 0
                                                                        while (f < frames) {
                                                                                val base = f * stride
                                                                                var chSq = 0.0
                                                                                for (c in 0 until chCount) {
                                                                                        val pos = base + c * 3
                                                                                        val b0 = slice.get(pos).toInt() and 0xFF
                                                                                        val b1 = slice.get(pos + 1).toInt() and 0xFF
                                                                                        val b2 = slice.get(pos + 2).toInt()
                                                                                        val s24 = (b2 shl 16) or (b1 shl 8) or b0
                                                                                        val v = s24 / 8388608.0
                                                                                        chSq += v * v
                                                                                }
                                                                                val avgSq = chSq / chCount
                                                                                binSq += avgSq
                                                                                totalSq += avgSq
                                                                                binCnt += frameStep
                                                                                totalN += 1L
                                                                                if (binCnt >= framesPerBin) {
                                                                                        val rms = sqrt(binSq / (binCnt / frameStep.toDouble()).coerceAtLeast(1.0)).toFloat()
                                                                                        if (rms > peakRms) peakRms = rms
                                                                                        if (rmsList.size < MAX_ENV_SAMPLES) rmsList.add(rms)
                                                                                        binSq = 0.0
                                                                                        binCnt = 0
                                                                                }
                                                                                f += frameStep
                                                                        }
                                                                }
                                                                AudioFormat.ENCODING_PCM_32BIT -> {
                                                                        val ibuf = slice.asIntBuffer()
                                                                        val frames = ibuf.remaining() / chCount
                                                                        var f = 0
                                                                        while (f < frames) {
                                                                                val base = f * chCount
                                                                                var chSq = 0.0
                                                                                for (c in 0 until chCount) {
                                                                                        val v = ibuf.get(base + c) / 2147483648.0
                                                                                        chSq += v * v
                                                                                }
                                                                                val avgSq = chSq / chCount
                                                                                binSq += avgSq
                                                                                totalSq += avgSq
                                                                                binCnt += frameStep
                                                                                totalN += 1L
                                                                                if (binCnt >= framesPerBin) {
                                                                                        val rms = sqrt(binSq / (binCnt / frameStep.toDouble()).coerceAtLeast(1.0)).toFloat()
                                                                                        if (rms > peakRms) peakRms = rms
                                                                                        if (rmsList.size < MAX_ENV_SAMPLES) rmsList.add(rms)
                                                                                        binSq = 0.0
                                                                                        binCnt = 0
                                                                                }
                                                                                f += frameStep
                                                                        }
                                                                }
                                                        }
                                                }
                                                dec.releaseOutputBuffer(outIdx, false)
                                        }
                                }
                        }
                        if (totalN == 0L || rmsList.isEmpty()) return null
                        val globalRms = sqrt(totalSq / totalN.toDouble())
                        val dbfs = if (globalRms > 1e-6) {
                                (20.0 * log10(globalRms)).toFloat()
                        } else {
                                -40f
                        }
                        val gainDb = (TARGET_DBFS - dbfs).coerceIn(-12f, 8f)
                        val envBytes = ByteArray(12 + rmsList.size)
                        envBytes[0] = 'L'.code.toByte()
                        envBytes[1] = 'E'.code.toByte()
                        envBytes[2] = 'N'.code.toByte()
                        envBytes[3] = 'V'.code.toByte()
                        ByteBuffer.wrap(envBytes, 4, 8)
                                .order(ByteOrder.LITTLE_ENDIAN)
                                .putInt(ENV_HZ)
                                .putInt(rmsList.size)
                        for (i in rmsList.indices) {
                                val norm = (rmsList[i] / peakRms).coerceIn(0f, 1f)
                                val shaped = norm.toDouble().pow(0.72).toFloat()
                                envBytes[12 + i] = (shaped * 255f + 0.5f).toInt()
                                        .coerceIn(0, 255).toByte()
                        }
                        val tmp = File(envOut.parentFile, "${envOut.name}.tmp")
                        tmp.writeBytes(envBytes)
                        if (!tmp.renameTo(envOut)) {
                                tmp.copyTo(envOut, overwrite = true)
                                tmp.delete()
                        }
                        return gainDb
                } finally {
                        runCatching { decoder?.stop() }
                        runCatching { decoder?.release() }
                        runCatching { extractor.release() }
                }
        }

        /**
         * 使用 MediaExtractor + MediaMuxer 无损截取音频片头/片尾（仅适用于 MP4/M4A/AAC/OGG 等可直封容器）。
         */
        fun trimTrackLossless(
                audioPath: String,
                trackFileName: String,
                startSec: Double,
                endSec: Double,
        ): Result<String> {
                if (startSec < 0.0 || endSec <= startSec + 0.5) {
                        return Result.failure(IllegalArgumentException("起止时间无效"))
                }
                val src = File(audioPath)
                if (!src.isFile) {
                        return Result.failure(IllegalArgumentException("音频文件不存在"))
                }
                val ext = src.extension.lowercase()
                if (ext != "m4a" && ext != "mp4" && ext != "aac") {
                        return Result.failure(
                                IllegalStateException("Android 原生无损裁剪目前支持 M4A/MP4/AAC（请先开启音频优化为 M4A）"),
                        )
                }
                val stageDir = File(src.parentFile, ".lumi_trim_${java.util.UUID.randomUUID()}")
                if (!stageDir.mkdirs()) {
                        return Result.failure(IllegalStateException("无法创建临时裁剪目录"))
                }
                val tmp = File(stageDir, "out.$ext")
                val extractor = MediaExtractor()
                var muxer: MediaMuxer? = null
                try {
                        extractor.setDataSource(src.absolutePath)
                        var aIdx = -1
                        var aFmt: MediaFormat? = null
                        for (i in 0 until extractor.trackCount) {
                                val f = extractor.getTrackFormat(i)
                                if (f.getString(MediaFormat.KEY_MIME).orEmpty().startsWith("audio/")) {
                                        aIdx = i
                                        aFmt = f
                                        break
                                }
                        }
                        if (aIdx < 0 || aFmt == null) {
                                return Result.failure(IllegalStateException("未找到音轨"))
                        }
                        extractor.selectTrack(aIdx)
                        val startUs = (startSec * 1_000_000.0).toLong()
                        val endUs = (endSec * 1_000_000.0).toLong()
                        extractor.seekTo(startUs, MediaExtractor.SEEK_TO_CLOSEST_SYNC)

                        val mx = MediaMuxer(tmp.absolutePath, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
                        muxer = mx
                        val outTrack = mx.addTrack(aFmt)
                        mx.start()

                        val buf = ByteBuffer.allocate(256 * 1024)
                        val info = MediaCodec.BufferInfo()
                        var firstPts = -1L
                        var lastPts = -1L
                        var written = 0
                        while (true) {
                                val size = extractor.readSampleData(buf, 0)
                                if (size < 0) break
                                val pts = extractor.sampleTime
                                if (pts > endUs) break
                                if (pts >= startUs) {
                                        if (firstPts < 0L) firstPts = pts
                                        var rel = (pts - firstPts).coerceAtLeast(0L)
                                        if (lastPts >= 0L && rel <= lastPts) rel = lastPts + 1L
                                        lastPts = rel
                                        info.offset = 0
                                        info.size = size
                                        info.presentationTimeUs = rel
                                        val isSync = (extractor.sampleFlags and
                                                MediaExtractor.SAMPLE_FLAG_SYNC) != 0
                                        info.flags = if (isSync) MediaCodec.BUFFER_FLAG_KEY_FRAME else 0
                                        mx.writeSampleData(outTrack, buf, info)
                                        written++
                                }
                                extractor.advance()
                        }
                        mx.stop()
                        mx.release()
                        muxer = null
                        extractor.release()
                        if (written <= 0 || !tmp.isFile || tmp.length() < 1024L) {
                                return Result.failure(IllegalStateException("裁剪区间无有效音频数据"))
                        }
                        if (!tmp.renameTo(src)) {
                                tmp.copyTo(src, overwrite = true)
                                tmp.delete()
                        }
                        onTrackDeleted(trackFileName)
                        return Result.success(
                                String.format("已完成无损裁剪 (%.1fs - %.1fs)", startSec, endSec),
                        )
                } catch (t: Throwable) {
                        runCatching { muxer?.release() }
                        runCatching { extractor.release() }
                        return Result.failure(t)
                } finally {
                        tmp.delete()
                        stageDir.delete()
                }
        }

        fun onTrackRenamed(oldFileName: String, newFileName: String) {
                if (oldFileName.isEmpty() || newFileName.isEmpty()) return
                envelopeFileFor(oldFileName).delete()
                synchronized(lock) {
                        val map = ensureGainCacheLocked()
                        val v = map.remove(oldFileName)
                        if (v != null) {
                                map[newFileName] = v
                                saveGainMapLocked(map)
                        }
                }
        }

        fun onTrackDeleted(trackFileName: String) {
                if (trackFileName.isEmpty()) return
                envelopeFileFor(trackFileName).delete()
                synchronized(lock) {
                        if (activeTrackName == trackFileName) {
                                activeTrackName = ""
                                activeEnvelope = null
                        }
                        val map = ensureGainCacheLocked()
                        if (map.remove(trackFileName) != null) {
                                saveGainMapLocked(map)
                        }
                }
        }

        private fun loadGainMapLocked(): MutableMap<String, Float> {
                val out = LinkedHashMap<String, Float>()
                val f = replayGainFile()
                if (!f.isFile) return out
                runCatching {
                        f.readLines(Charsets.UTF_8).forEach { line ->
                                if (line.isBlank() || line.startsWith("#")) return@forEach
                                val tab = line.indexOf('\t')
                                if (tab > 0 && tab + 1 < line.length) {
                                        val k = line.substring(0, tab)
                                        val v = line.substring(tab + 1).trim().toFloatOrNull()
                                        if (v != null) out[k] = v.coerceIn(-12f, 8f)
                                }
                        }
                }
                return out
        }

        private fun saveGainMapLocked(map: Map<String, Float>) {
                val dst = replayGainFile()
                val tmp = File(context.filesDir, "replaygain.tsv.tmp")
                val sb = StringBuilder("# lumigtk-replaygain v1\n")
                map.forEach { (k, v) ->
                        sb.append(k).append('\t').append(String.format("%.2f", v)).append('\n')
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
                private const val TARGET_DBFS = -14.0f
                private const val ENV_HZ = 10
                private const val MAX_ENV_SAMPLES = 72000

                fun dbToLinear(gainDb: Float): Float {
                        val clamped = gainDb.coerceIn(-12f, 8f)
                        return 10.0.pow(clamped / 20.0).toFloat().coerceIn(0.15f, 2.0f)
                }

                private fun fnv1aLower(s: String): Long {
                        var h = -3750763034362895579L // 0xcbf29ce484222325
                        for (ch in s) {
                                val lc = if (ch in 'A'..'Z') (ch.code - 'A'.code + 'a'.code) else ch.code
                                h = h xor (lc and 0xFFFF).toLong()
                                h *= 1099511628211L
                        }
                        return h
                }
        }
}
