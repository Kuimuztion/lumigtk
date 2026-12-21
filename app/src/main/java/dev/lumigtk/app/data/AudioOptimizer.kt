/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaMuxer
import dev.lumigtk.app.model.TrackItem
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.UUID

/**
 * 音频体积版本化优化引擎（纯 Android 原生硬件 MediaExtractor / MediaCodec / MediaMuxer，
 * 零 FFmpeg 依赖）：
 * - 将高体积无损/高码率音频（FLAC/WAV/高码率流）优化为高兼容 128 kbps AAC-LC (.m4a)；
 * - 通过持久化状态表 audio_opt_state.tsv 记录 (文件名, 模块版本, 大小, 修改时间)；
 * - 普通软件更新不重复处理已优化曲目，仅当 AUDIO_OPT_VERSION 升级或出现未优化新曲目时触发。
 */
class AudioOptimizer(private val context: Context) {
        private val stateLock = Any()

        data class OptRecord(
                val fileName: String,
                val version: Int,
                val sizeBytes: Long,
                val mtimeMs: Long,
        )

        data class OptSummary(
                val optimizedCount: Int = 0,
                val skippedBusyCount: Int = 0,
                val failedCount: Int = 0,
                val bytesSaved: Long = 0L,
        )

        private fun stateFile(): File {
                return File(context.filesDir, STATE_FILE_NAME)
        }

        private fun loadRecordsLocked(): LinkedHashMap<String, OptRecord> {
                val map = LinkedHashMap<String, OptRecord>()
                val f = stateFile()
                if (!f.isFile) {
                        return map
                }
                runCatching {
                        f.forEachLine(Charsets.UTF_8) { raw ->
                                val line = raw.trimEnd('\r', '\n')
                                if (line.isEmpty() || line.startsWith("#")) {
                                        return@forEachLine
                                }
                                val parts = line.split('\t')
                                if (parts.size < 4) {
                                        return@forEachLine
                                }
                                val ver = parts[1].toIntOrNull()
                                        ?: return@forEachLine
                                val sz = parts[2].toLongOrNull()
                                        ?: return@forEachLine
                                val mt = parts[3].toLongOrNull()
                                        ?: return@forEachLine
                                if (parts[0].isNotEmpty() && ver > 0) {
                                        map[parts[0]] = OptRecord(
                                                fileName = parts[0],
                                                version = ver,
                                                sizeBytes = sz,
                                                mtimeMs = mt,
                                        )
                                }
                        }
                }
                return map
        }

        private fun saveRecordsLocked(map: Map<String, OptRecord>) {
                val f = stateFile()
                val tmp = File(f.parentFile, "${f.name}.tmp")
                runCatching {
                        tmp.bufferedWriter(Charsets.UTF_8).use { w ->
                                w.write(STATE_HEADER)
                                w.newLine()
                                for (r in map.values) {
                                        w.write(
                                                "${r.fileName}\t${r.version}\t" +
                                                        "${r.sizeBytes}\t${r.mtimeMs}",
                                        )
                                        w.newLine()
                                }
                        }
                        if (!tmp.renameTo(f)) {
                                tmp.copyTo(f, overwrite = true)
                                tmp.delete()
                        }
                }.onFailure {
                        tmp.delete()
                }
        }

        /**
         * 判断指定曲库文件是否已由当前版本（或更新版本）优化模块处理且文件未变动。
         */
        fun isUpToDate(file: File): Boolean {
                if (!file.isFile) {
                        return true
                }
                synchronized(stateLock) {
                        val rec = loadRecordsLocked()[file.name] ?: return false
                        return rec.version >= AUDIO_OPT_VERSION &&
                                rec.sizeBytes == file.length() &&
                                rec.mtimeMs == file.lastModified()
                }
        }

        /**
         * 将指定曲库文件登记为当前优化模块版本。
         */
        fun markOptimized(file: File) {
                if (!file.isFile) {
                        return
                }
                synchronized(stateLock) {
                        val map = loadRecordsLocked()
                        map[file.name] = OptRecord(
                                fileName = file.name,
                                version = AUDIO_OPT_VERSION,
                                sizeBytes = file.length(),
                                mtimeMs = file.lastModified(),
                        )
                        saveRecordsLocked(map)
                }
        }

        /**
         * 曲目重命名时同步更新状态表文件名，防止重命名后重复优化。
         */
        fun renameRecord(oldName: String, newName: String) {
                if (oldName.isEmpty() || newName.isEmpty() ||
                        oldName == newName
                ) {
                        return
                }
                synchronized(stateLock) {
                        val map = loadRecordsLocked()
                        val old = map.remove(oldName) ?: return
                        map[newName] = old.copy(fileName = newName)
                        saveRecordsLocked(map)
                }
        }

        /**
         * 删除曲目时清理对应优化记录。
         */
        fun removeRecord(fileName: String) {
                if (fileName.isEmpty()) {
                        return
                }
                synchronized(stateLock) {
                        val map = loadRecordsLocked()
                        if (map.remove(fileName) != null) {
                                saveRecordsLocked(map)
                        }
                }
        }

        /**
         * 将任意媒体源（音视频容器或无损音频）提取/转码为紧凑 128 kbps AAC-LC (.m4a)。
         * 若源文件本身已是低码率 AAC 音轨（如 B 站/抖音原生 M4A），走零损快速封装。
         */
        fun optimizeSourceToM4a(srcFile: File, dstM4a: File): Boolean {
                if (!srcFile.isFile || srcFile.length() == 0L) {
                        return false
                }
                dstM4a.delete()
                val extractor = MediaExtractor()
                try {
                        extractor.setDataSource(srcFile.absolutePath)
                        val trackIdx = findAudioTrack(extractor)
                        if (trackIdx < 0) {
                                return false
                        }
                        val inFmt = extractor.getTrackFormat(trackIdx)
                        val mime = inFmt.getString(MediaFormat.KEY_MIME)
                                .orEmpty()
                        val durUs = if (inFmt.containsKey(
                                        MediaFormat.KEY_DURATION,
                                )
                        ) {
                                inFmt.getLong(MediaFormat.KEY_DURATION)
                        } else {
                                0L
                        }
                        val avgBps = if (durUs > 500_000L) {
                                (srcFile.length() * 8_000_000L) / durUs
                        } else {
                                Long.MAX_VALUE
                        }
                        val isAac = mime.equals(
                                MediaFormat.MIMETYPE_AUDIO_AAC,
                                ignoreCase = true,
                        )
                        val isContainerM4a = srcFile.extension.equals(
                                "m4a",
                                ignoreCase = true,
                        ) || srcFile.extension.equals(
                                "mp4",
                                ignoreCase = true,
                        )
                        // 源本身就是 <= 160 kbps AAC 时直接无损提取封装，极速且音质零衰减
                        if (isAac && isContainerM4a &&
                                avgBps <= FAST_REMUX_MAX_BPS
                        ) {
                                val remuxOk = remuxAudioTrack(
                                        extractor,
                                        trackIdx,
                                        inFmt,
                                        dstM4a,
                                )
                                if (remuxOk && dstM4a.isFile &&
                                        dstM4a.length() >= MIN_VALID_BYTES
                                ) {
                                        return true
                                }
                                dstM4a.delete()
                        }
                } catch (_: Exception) {
                        dstM4a.delete()
                        return false
                } finally {
                        runCatching { extractor.release() }
                }

                // 通用硬件转码路径：解码任意音频轨 -> 128 kbps AAC-LC -> MP4/M4A
                val ok = transcodeToAacM4a(srcFile, dstM4a)
                if (!ok || !dstM4a.isFile ||
                        dstM4a.length() < MIN_VALID_BYTES
                ) {
                        dstM4a.delete()
                        return false
                }
                return true
        }

        /**
         * 扫描曲库并增量优化所有未达到当前 AUDIO_OPT_VERSION 的曲目。
         */
        fun optimizeLibrary(
                audioDir: File,
                currentPlayingPath: () -> String,
                onProgress: (
                        oldName: String,
                        newName: String,
                        done: Int,
                        total: Int,
                        status: String,
                ) -> Unit,
        ): OptSummary {
                val files = audioDir.listFiles()
                        ?.filter {
                                it.isFile &&
                                        TrackLibrary.isSupportedAudio(it.name)
                        }
                        ?.sortedBy { it.name.lowercase() }
                        ?: return OptSummary()

                val pending = synchronized(stateLock) {
                        val map = loadRecordsLocked()
                        files.filter { f ->
                                val rec = map[f.name]
                                rec == null ||
                                        rec.version < AUDIO_OPT_VERSION ||
                                        rec.sizeBytes != f.length() ||
                                        rec.mtimeMs != f.lastModified()
                        }
                }
                if (pending.isEmpty()) {
                        return OptSummary()
                }

                var optimized = 0
                var skippedBusy = 0
                var failed = 0
                var savedTotal = 0L

                pending.forEachIndexed { index, src ->
                        if (src.absolutePath == currentPlayingPath()) {
                                skippedBusy++
                                return@forEachIndexed
                        }
                        onProgress(
                                "",
                                "",
                                index,
                                pending.size,
                                "正在优化曲库体积 (${index + 1}/${pending.size}): " +
                                        src.nameWithoutExtension,
                        )
                        val oldSize = src.length()
                        val tmpM4a = File(
                                context.cacheDir,
                                "lumi_opt_${UUID.randomUUID().toString().take(8)}.m4a",
                        )
                        try {
                                if (!optimizeSourceToM4a(src, tmpM4a)) {
                                        failed++
                                        return@forEachIndexed
                                }
                                if (src.absolutePath == currentPlayingPath()) {
                                        skippedBusy++
                                        return@forEachIndexed
                                }
                                val newSize = tmpM4a.length()
                                val heavy = isHeavyExt(src.extension)
                                // 防负优化：非高体积格式且压缩收益 < 5% 时保留原文件并记录完成
                                if (!heavy &&
                                        newSize >= (oldSize * 95L) / 100L
                                ) {
                                        markOptimized(src)
                                        onProgress(
                                                src.name,
                                                src.name,
                                                index + 1,
                                                pending.size,
                                                "",
                                        )
                                        return@forEachIndexed
                                }
                                val base = src.nameWithoutExtension
                                val ideal = File(audioDir, "$base.m4a")
                                val samePath = ideal.absolutePath ==
                                        src.absolutePath
                                val dst = if (!samePath && ideal.exists()) {
                                        TrackLibrary.uniqueAudioFile(
                                                audioDir,
                                                base,
                                                "m4a",
                                        )
                                } else {
                                        ideal
                                }
                                if (!moveReplace(tmpM4a, dst)) {
                                        failed++
                                        return@forEachIndexed
                                }
                                if (!samePath) {
                                        src.delete()
                                }
                                synchronized(stateLock) {
                                        val map = loadRecordsLocked()
                                        if (!samePath) {
                                                map.remove(src.name)
                                        }
                                        map[dst.name] = OptRecord(
                                                fileName = dst.name,
                                                version = AUDIO_OPT_VERSION,
                                                sizeBytes = dst.length(),
                                                mtimeMs = dst.lastModified(),
                                        )
                                        saveRecordsLocked(map)
                                }
                                if (oldSize > dst.length()) {
                                        savedTotal += (oldSize - dst.length())
                                        optimized++
                                }
                                onProgress(
                                        src.name,
                                        dst.name,
                                        index + 1,
                                        pending.size,
                                        "",
                                )
                        } finally {
                                tmpM4a.delete()
                        }
                }
                return OptSummary(
                        optimizedCount = optimized,
                        skippedBusyCount = skippedBusy,
                        failedCount = failed,
                        bytesSaved = savedTotal,
                )
        }

        private fun findAudioTrack(extractor: MediaExtractor): Int {
                for (i in 0 until extractor.trackCount) {
                        val fmt = extractor.getTrackFormat(i)
                        val mime = fmt.getString(MediaFormat.KEY_MIME).orEmpty()
                        if (mime.startsWith("audio/")) {
                                return i
                        }
                }
                return -1
        }

        private fun remuxAudioTrack(
                extractor: MediaExtractor,
                trackIdx: Int,
                inFmt: MediaFormat,
                dstM4a: File,
        ): Boolean {
                var muxer: MediaMuxer? = null
                return try {
                        extractor.selectTrack(trackIdx)
                        muxer = MediaMuxer(
                                dstM4a.absolutePath,
                                MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4,
                        )
                        val muxTrack = muxer.addTrack(inFmt)
                        muxer.start()
                        val maxInput = if (inFmt.containsKey(
                                        MediaFormat.KEY_MAX_INPUT_SIZE,
                                )
                        ) {
                                inFmt.getInteger(MediaFormat.KEY_MAX_INPUT_SIZE)
                                        .coerceAtLeast(256 * 1024)
                        } else {
                                256 * 1024
                        }
                        val buf = ByteBuffer.allocate(maxInput)
                        val info = MediaCodec.BufferInfo()
                        while (true) {
                                val size = extractor.readSampleData(buf, 0)
                                if (size < 0) {
                                        break
                                }
                                info.offset = 0
                                info.size = size
                                info.presentationTimeUs = extractor.sampleTime
                                        .coerceAtLeast(0L)
                                info.flags = extractor.sampleFlags
                                muxer.writeSampleData(muxTrack, buf, info)
                                extractor.advance()
                        }
                        muxer.stop()
                        true
                } catch (_: Exception) {
                        false
                } finally {
                        runCatching { muxer?.release() }
                }
        }

        private fun transcodeToAacM4a(srcFile: File, dstM4a: File): Boolean {
                val extractor = MediaExtractor()
                var decoder: MediaCodec? = null
                var encoder: MediaCodec? = null
                var muxer: MediaMuxer? = null
                var muxTrack = -1
                var muxStarted = false

                return try {
                        extractor.setDataSource(srcFile.absolutePath)
                        val trackIdx = findAudioTrack(extractor)
                        if (trackIdx < 0) {
                                return false
                        }
                        extractor.selectTrack(trackIdx)
                        val inFmt = extractor.getTrackFormat(trackIdx)
                        val mime = inFmt.getString(MediaFormat.KEY_MIME)
                                ?: return false
                        val dec = MediaCodec.createDecoderByType(mime)
                        dec.configure(inFmt, null, null, 0)
                        dec.start()
                        decoder = dec

                        muxer = MediaMuxer(
                                dstM4a.absolutePath,
                                MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4,
                        )

                        var sampleRate = inFmt.getIntegerOrDefault(
                                MediaFormat.KEY_SAMPLE_RATE,
                                44100,
                        )
                        var srcChannels = inFmt.getIntegerOrDefault(
                                MediaFormat.KEY_CHANNEL_COUNT,
                                2,
                        )
                        var outChannels = srcChannels.coerceIn(1, 2)
                        var encReady = false
                        var extractorDone = false
                        var decoderDone = false
                        var encoderDone = false
                        var pcmSamplesWritten = 0L
                        var lastMuxPtsUs = -1L

                        val decInfo = MediaCodec.BufferInfo()
                        val encInfo = MediaCodec.BufferInfo()
                        val pcmQueue = ArrayDeque<ByteArray>()

                        fun ensureEncoder() {
                                if (encReady) {
                                        return
                                }
                                val targetRate = normalizeAacSampleRate(
                                        sampleRate,
                                )
                                sampleRate = targetRate
                                outChannels = srcChannels.coerceIn(1, 2)
                                val encFmt = MediaFormat.createAudioFormat(
                                        MediaFormat.MIMETYPE_AUDIO_AAC,
                                        sampleRate,
                                        outChannels,
                                ).apply {
                                        setInteger(
                                                MediaFormat.KEY_AAC_PROFILE,
                                                MediaCodecInfo.CodecProfileLevel
                                                        .AACObjectLC,
                                        )
                                        setInteger(
                                                MediaFormat.KEY_BIT_RATE,
                                                TARGET_BITRATE_BPS,
                                        )
                                        setInteger(
                                                MediaFormat.KEY_MAX_INPUT_SIZE,
                                                16384,
                                        )
                                }
                                val enc = MediaCodec.createEncoderByType(
                                        MediaFormat.MIMETYPE_AUDIO_AAC,
                                )
                                enc.configure(
                                        encFmt,
                                        null,
                                        null,
                                        MediaCodec.CONFIGURE_FLAG_ENCODE,
                                )
                                enc.start()
                                encoder = enc
                                encReady = true
                        }

                        var encoderEosSent = false
                        while (!encoderDone) {
                                // 1. 向解码器喂入压缩包
                                if (!extractorDone) {
                                        val inIdx = dec.dequeueInputBuffer(
                                                CODEC_TIMEOUT_US,
                                        )
                                        if (inIdx >= 0) {
                                                val ibuf = dec.getInputBuffer(
                                                        inIdx,
                                                )
                                                if (ibuf != null) {
                                                        val n = extractor
                                                                .readSampleData(
                                                                        ibuf,
                                                                        0,
                                                                )
                                                        if (n < 0) {
                                                                dec.queueInputBuffer(
                                                                        inIdx,
                                                                        0,
                                                                        0,
                                                                        0L,
                                                                        MediaCodec
                                                                                .BUFFER_FLAG_END_OF_STREAM,
                                                                )
                                                                extractorDone =
                                                                        true
                                                        } else {
                                                                val pts = extractor
                                                                        .sampleTime
                                                                        .coerceAtLeast(
                                                                                0L,
                                                                        )
                                                                dec.queueInputBuffer(
                                                                        inIdx,
                                                                        0,
                                                                        n,
                                                                        pts,
                                                                        0,
                                                                )
                                                                extractor.advance()
                                                        }
                                                }
                                        }
                                }

                                // 2. 从解码器取出 PCM 数据
                                if (!decoderDone && pcmQueue.size < 8) {
                                        val outIdx = dec.dequeueOutputBuffer(
                                                decInfo,
                                                CODEC_TIMEOUT_US,
                                        )
                                        when {
                                                outIdx == MediaCodec
                                                        .INFO_OUTPUT_FORMAT_CHANGED -> {
                                                        val ofmt =
                                                                dec.outputFormat
                                                        sampleRate = ofmt
                                                                .getIntegerOrDefault(
                                                                        MediaFormat
                                                                                .KEY_SAMPLE_RATE,
                                                                        sampleRate,
                                                                )
                                                        srcChannels = ofmt
                                                                .getIntegerOrDefault(
                                                                        MediaFormat
                                                                                .KEY_CHANNEL_COUNT,
                                                                        srcChannels,
                                                                )
                                                }
                                                outIdx >= 0 -> {
                                                        val obuf =
                                                                dec.getOutputBuffer(
                                                                        outIdx,
                                                                )
                                                        if (obuf != null &&
                                                                decInfo.size > 0
                                                        ) {
                                                                ensureEncoder()
                                                                obuf.position(
                                                                        decInfo.offset,
                                                                )
                                                                obuf.limit(
                                                                        decInfo.offset +
                                                                                decInfo.size,
                                                                )
                                                                val raw = ByteArray(
                                                                        decInfo.size,
                                                                )
                                                                obuf.get(raw)
                                                                val norm =
                                                                        downmixIfNeeded(
                                                                                raw,
                                                                                srcChannels,
                                                                                outChannels,
                                                                        )
                                                                pcmQueue.addLast(
                                                                        norm,
                                                                )
                                                        }
                                                        val eos = (decInfo.flags and
                                                                MediaCodec
                                                                        .BUFFER_FLAG_END_OF_STREAM) != 0
                                                        dec.releaseOutputBuffer(
                                                                outIdx,
                                                                false,
                                                        )
                                                        if (eos) {
                                                                decoderDone =
                                                                        true
                                                        }
                                                }
                                        }
                                }

                                // 3. 向 AAC 编码器喂入 PCM
                                val enc = encoder
                                if (enc != null && !encoderEosSent) {
                                        while (pcmQueue.isNotEmpty()) {
                                                val eIn = enc.dequeueInputBuffer(
                                                        0L,
                                                )
                                                if (eIn < 0) {
                                                        break
                                                }
                                                val ebuf = enc.getInputBuffer(
                                                        eIn,
                                                ) ?: break
                                                val head = pcmQueue.removeFirst()
                                                val cap = ebuf.capacity()
                                                val chunk = if (head.size > cap) {
                                                        val tail = head.copyOfRange(
                                                                cap,
                                                                head.size,
                                                        )
                                                        pcmQueue.addFirst(tail)
                                                        head.copyOfRange(0, cap)
                                                } else {
                                                        head
                                                }
                                                ebuf.clear()
                                                ebuf.put(chunk)
                                                val ptsUs = (pcmSamplesWritten *
                                                        1_000_000L) /
                                                        sampleRate.coerceAtLeast(
                                                                8000,
                                                        )
                                                val frameBytes =
                                                        (outChannels * 2)
                                                                .coerceAtLeast(2)
                                                pcmSamplesWritten +=
                                                        chunk.size / frameBytes
                                                enc.queueInputBuffer(
                                                        eIn,
                                                        0,
                                                        chunk.size,
                                                        ptsUs,
                                                        0,
                                                )
                                        }
                                        if (decoderDone && pcmQueue.isEmpty()) {
                                                val eIn = enc.dequeueInputBuffer(
                                                        CODEC_TIMEOUT_US,
                                                )
                                                if (eIn >= 0) {
                                                        val ptsUs =
                                                                (pcmSamplesWritten *
                                                                        1_000_000L) /
                                                                        sampleRate
                                                                                .coerceAtLeast(
                                                                                        8000,
                                                                                )
                                                        enc.queueInputBuffer(
                                                                eIn,
                                                                0,
                                                                0,
                                                                ptsUs,
                                                                MediaCodec
                                                                        .BUFFER_FLAG_END_OF_STREAM,
                                                        )
                                                        encoderEosSent = true
                                                }
                                        }
                                } else if (enc == null && decoderDone) {
                                        return false
                                }

                                // 4. 从 AAC 编码器取出帧并写入 MP4/M4A 封装
                                if (enc != null) {
                                        while (true) {
                                                val eOut =
                                                        enc.dequeueOutputBuffer(
                                                                encInfo,
                                                                0L,
                                                        )
                                                when {
                                                        eOut == MediaCodec
                                                                .INFO_OUTPUT_FORMAT_CHANGED -> {
                                                                if (!muxStarted) {
                                                                        muxTrack =
                                                                                muxer.addTrack(
                                                                                        enc.outputFormat,
                                                                                )
                                                                        muxer.start()
                                                                        muxStarted =
                                                                                true
                                                                }
                                                        }
                                                        eOut >= 0 -> {
                                                                val obuf =
                                                                        enc.getOutputBuffer(
                                                                                eOut,
                                                                        )
                                                                val isCfg = (encInfo.flags and
                                                                        MediaCodec
                                                                                .BUFFER_FLAG_CODEC_CONFIG) != 0
                                                                if (!isCfg &&
                                                                        encInfo.size > 0 &&
                                                                        muxStarted &&
                                                                        obuf != null
                                                                ) {
                                                                        obuf.position(
                                                                                encInfo.offset,
                                                                        )
                                                                        obuf.limit(
                                                                                encInfo.offset +
                                                                                        encInfo.size,
                                                                        )
                                                                        if (encInfo.presentationTimeUs <=
                                                                                lastMuxPtsUs
                                                                        ) {
                                                                                encInfo.presentationTimeUs =
                                                                                        lastMuxPtsUs + 1L
                                                                        }
                                                                        lastMuxPtsUs =
                                                                                encInfo.presentationTimeUs
                                                                        muxer.writeSampleData(
                                                                                muxTrack,
                                                                                obuf,
                                                                                encInfo,
                                                                        )
                                                                }
                                                                val eos = (encInfo.flags and
                                                                        MediaCodec
                                                                                .BUFFER_FLAG_END_OF_STREAM) != 0
                                                                enc.releaseOutputBuffer(
                                                                        eOut,
                                                                        false,
                                                                )
                                                                if (eos) {
                                                                        encoderDone =
                                                                                true
                                                                        break
                                                                }
                                                        }
                                                        else -> break
                                                }
                                        }
                                }
                        }
                        if (muxStarted) {
                                muxer.stop()
                        }
                        muxStarted
                } catch (_: Exception) {
                        false
                } finally {
                        runCatching { decoder?.stop() }
                        runCatching { decoder?.release() }
                        runCatching { encoder?.stop() }
                        runCatching { encoder?.release() }
                        runCatching { muxer?.release() }
                        runCatching { extractor.release() }
                }
        }

        private fun downmixIfNeeded(
                pcm: ByteArray,
                srcCh: Int,
                dstCh: Int,
        ): ByteArray {
                if (srcCh <= dstCh || srcCh <= 2) {
                        return pcm
                }
                // 多声道（如 5.1）安全下混为立体声 16-bit PCM
                val frames = pcm.size / (srcCh * 2)
                val out = ByteArray(frames * dstCh * 2)
                val inBuf = ByteBuffer.wrap(pcm).order(ByteOrder.LITTLE_ENDIAN)
                val outBuf = ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN)
                for (f in 0 until frames) {
                        val base = f * srcCh * 2
                        val l = inBuf.getShort(base).toInt()
                        val r = inBuf.getShort(base + 2).toInt()
                        outBuf.putShort(l.coerceIn(-32768, 32767).toShort())
                        if (dstCh == 2) {
                                outBuf.putShort(
                                        r.coerceIn(-32768, 32767).toShort(),
                                )
                        }
                }
                return out
        }

        private fun normalizeAacSampleRate(rate: Int): Int {
                return when (rate) {
                        8000, 11025, 12000, 16000, 22050, 24000,
                        32000, 44100, 48000 -> rate
                        else -> 44100
                }
        }

        private fun MediaFormat.getIntegerOrDefault(
                key: String,
                default: Int,
        ): Int {
                return if (containsKey(key)) getInteger(key) else default
        }

        private fun isHeavyExt(ext: String): Boolean {
                val low = ext.lowercase()
                return low == "flac" || low == "wav" || low == "ogg" ||
                        low == "opus"
        }

        private fun moveReplace(src: File, dst: File): Boolean {
                if (dst.exists() && !dst.delete()) {
                        return false
                }
                if (src.renameTo(dst)) {
                        return true
                }
                return runCatching {
                        src.inputStream().use { ins ->
                                dst.outputStream().use { out ->
                                        ins.copyTo(out)
                                }
                        }
                        src.delete()
                        dst.isFile && dst.length() >= MIN_VALID_BYTES
                }.getOrDefault(false)
        }

        companion object {
                /**
                 * 音频体积优化模块版本号：
                 * 仅当压缩策略/编码参数升级并递增该版本号时，才会重新优化旧版记录。
                 */
                const val AUDIO_OPT_VERSION = 1

                private const val STATE_FILE_NAME = "audio_opt_state.tsv"
                private const val STATE_HEADER = "# lumigtk-audio-opt-state v1"
                private const val TARGET_BITRATE_BPS = 128_000
                private const val FAST_REMUX_MAX_BPS = 165_000L
                private const val MIN_VALID_BYTES = 1024L
                private const val CODEC_TIMEOUT_US = 10_000L
        }
}
