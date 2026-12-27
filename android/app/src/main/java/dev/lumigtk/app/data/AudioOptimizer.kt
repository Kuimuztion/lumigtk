/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.data

import android.content.Context
import android.media.AudioFormat
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaMuxer
import android.os.SystemClock
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.UUID

/**
 * 音频体积版本化优化引擎（纯 Android 原生 MediaExtractor / MediaCodec / MediaMuxer，
 * 零 FFmpeg 依赖）：
 * - 非阻塞零空等 4 阶段流水线，单首 4 分钟 FLAC 转 128 kbps AAC-LC (.m4a) 仅需数秒；
 * - 持久化状态表 audio_opt_state.tsv 记录 (文件名, 模块版本, 大小, 修改时间)；
 * - 普通软件更新不重复处理已优化曲目，仅当 AUDIO_OPT_VERSION 升级或出现新曲目时触发。
 */
class AudioOptimizer(private val context: Context) {
        private val stateLock = Any()

        @Volatile
        private var targetBitrateKbps: Int = 128

        fun setTargetBitrateKbps(kbps: Int) {
                targetBitrateKbps = when (kbps) {
                        192 -> 192
                        256 -> 256
                        else -> 128
                }
        }

        data class OptRecord(
                val fileName: String,
                val version: Int,
                val sizeBytes: Long,
                val mtimeMs: Long,
        )

        data class OptProgress(
                val doneCount: Int,
                val totalCount: Int,
                val currentTitle: String,
                val currentFraction: Float,
                val bytesSaved: Long,
                val inFlightSavedBytes: Long = 0L,
                val oldName: String = "",
                val newName: String = "",
                val libraryChanged: Boolean = false,
                val statusText: String = "",
        )

        data class OptSummary(
                val optimizedCount: Int = 0,
                val skippedBusyCount: Int = 0,
                val failedCount: Int = 0,
                val bytesSaved: Long = 0L,
        )

        private data class TrackOptResult(
                val outcome: TrackOutcome,
                val savedBytes: Long = 0L,
        )

        private enum class TrackOutcome {
                OPTIMIZED,
                KEPT_ORIGINAL,
                SKIPPED_BUSY,
                FAILED,
        }

        private fun stateFile(): File {
                return File(context.filesDir, STATE_FILE_NAME)
        }

        private fun parseRecordLine(raw: String): OptRecord? {
                val line = raw.trimEnd('\r', '\n')
                if (line.isEmpty() || line.startsWith("#")) {
                        return null
                }
                val parts = line.split('\t')
                if (parts.size < 4 || parts[0].isEmpty()) {
                        return null
                }
                val ver = parts[1].toIntOrNull() ?: return null
                val sz = parts[2].toLongOrNull() ?: return null
                val mt = parts[3].toLongOrNull() ?: return null
                if (ver <= 0) {
                        return null
                }
                return OptRecord(parts[0], ver, sz, mt)
        }

        private fun loadRecordsLocked(): LinkedHashMap<String, OptRecord> {
                val map = LinkedHashMap<String, OptRecord>()
                val f = stateFile()
                if (!f.isFile) {
                        return map
                }
                runCatching {
                        f.forEachLine(Charsets.UTF_8) { line ->
                                val rec = parseRecordLine(line) ?: return@forEachLine
                                map[rec.fileName] = rec
                        }
                }
                return map
        }

        private fun saveRecordsLocked(map: Map<String, OptRecord>) {
                val f = stateFile()
                val tmp = File(f.parentFile, "${f.name}.tmp")
                val ok = runCatching {
                        tmp.bufferedWriter(Charsets.UTF_8).use { w ->
                                w.write(STATE_HEADER)
                                w.newLine()
                                for (r in map.values) {
                                        w.write(formatRecordLine(r))
                                        w.newLine()
                                }
                        }
                        commitTempFile(tmp, f)
                }.isSuccess
                if (!ok) {
                        tmp.delete()
                }
        }

        private fun formatRecordLine(r: OptRecord): String {
                return "${r.fileName}\t${r.version}\t${r.sizeBytes}\t${r.mtimeMs}"
        }

        private fun commitTempFile(tmp: File, dst: File) {
                if (tmp.renameTo(dst)) {
                        return
                }
                tmp.copyTo(dst, overwrite = true)
                tmp.delete()
        }

        /**
         * 判断指定曲库文件是否已由当前（或更新）版本优化模块处理且文件未变动。
         */
        fun isUpToDate(file: File): Boolean {
                if (!file.isFile) {
                        return true
                }
                synchronized(stateLock) {
                        val rec = loadRecordsLocked()[file.name] ?: return false
                        return isRecordCurrent(rec, file)
                }
        }

        private fun isRecordCurrent(rec: OptRecord, file: File): Boolean {
                return rec.version >= AUDIO_OPT_VERSION &&
                        rec.sizeBytes == file.length() &&
                        rec.mtimeMs == file.lastModified()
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
                        map[file.name] = buildRecord(file)
                        saveRecordsLocked(map)
                }
        }

        private fun buildRecord(file: File): OptRecord {
                return OptRecord(
                        fileName = file.name,
                        version = AUDIO_OPT_VERSION,
                        sizeBytes = file.length(),
                        mtimeMs = file.lastModified(),
                )
        }

        /**
         * 曲目重命名时同步更新状态表文件名，防止重命名后重复优化。
         */
        fun renameRecord(oldName: String, newName: String) {
                if (oldName.isEmpty() || newName.isEmpty() || oldName == newName) {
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
         * 将任意媒体源提取/转码为紧凑 AAC-LC (.m4a)，支持可选起止时间裁剪（秒）。
         * 若源文件本身已是低码率 AAC 音轨，走零损极速封装；其余走硬件流水线转码。
         */
        fun optimizeSourceToM4a(
                srcFile: File,
                dstM4a: File,
                startSec: Double = -1.0,
                endSec: Double = -1.0,
                isCancelled: () -> Boolean = { false },
                onTrackProgress: ((Float, Long) -> Unit)? = null,
        ): Boolean {
                if (!srcFile.isFile || srcFile.length() == 0L || isCancelled()) {
                        return false
                }
                val startUs = if (startSec > 0.0) {
                        (startSec * 1_000_000.0).toLong()
                } else {
                        0L
                }
                val endUs = if (endSec > 0.0 && endSec > startSec.coerceAtLeast(0.0)) {
                        (endSec * 1_000_000.0).toLong()
                } else {
                        -1L
                }
                val bitrateBps = targetBitrateKbps * 1000
                dstM4a.delete()
                val remuxed = tryFastRemux(
                        srcFile = srcFile,
                        dstM4a = dstM4a,
                        startUs = startUs,
                        endUs = endUs,
                        isCancelled = isCancelled,
                        onTrackProgress = onTrackProgress,
                )
                if (remuxed) {
                        onTrackProgress?.invoke(1f, dstM4a.length())
                        return true
                }
                if (isCancelled()) {
                        dstM4a.delete()
                        return false
                }
                val ok = TranscodeSession(
                        srcFile = srcFile,
                        dstM4a = dstM4a,
                        bitrateBps = bitrateBps,
                        startUs = startUs,
                        endUs = endUs,
                        isCancelled = isCancelled,
                        onTrackProgress = onTrackProgress,
                ).run()
                if (!ok || isCancelled() || !isValidOutput(dstM4a)) {
                        dstM4a.delete()
                        return false
                }
                onTrackProgress?.invoke(1f, dstM4a.length())
                return true
        }

        private fun tryFastRemux(
                srcFile: File,
                dstM4a: File,
                startUs: Long,
                endUs: Long,
                isCancelled: () -> Boolean,
                onTrackProgress: ((Float, Long) -> Unit)?,
        ): Boolean {
                val extractor = MediaExtractor()
                try {
                        extractor.setDataSource(srcFile.absolutePath)
                        val trackIdx = findAudioTrack(extractor)
                        if (trackIdx < 0) {
                                return false
                        }
                        val inFmt = extractor.getTrackFormat(trackIdx)
                        if (!canFastRemux(srcFile, inFmt)) {
                                return false
                        }
                        val durUs = inFmt.getLongOrDefault(
                                MediaFormat.KEY_DURATION,
                                0L,
                        )
                        val ok = remuxAudioTrack(
                                extractor = extractor,
                                trackIdx = trackIdx,
                                inFmt = inFmt,
                                dstM4a = dstM4a,
                                durUs = durUs,
                                startUs = startUs,
                                endUs = endUs,
                                isCancelled = isCancelled,
                                onTrackProgress = onTrackProgress,
                        )
                        if (ok && !isCancelled() && isValidOutput(dstM4a)) {
                                return true
                        }
                        dstM4a.delete()
                        return false
                } catch (_: Exception) {
                        dstM4a.delete()
                        return false
                } finally {
                        runCatching { extractor.release() }
                }
        }

        private fun canFastRemux(srcFile: File, inFmt: MediaFormat): Boolean {
                val mime = inFmt.getString(MediaFormat.KEY_MIME).orEmpty()
                if (!mime.equals(MediaFormat.MIMETYPE_AUDIO_AAC, true)) {
                        return false
                }
                val ext = srcFile.extension.lowercase()
                if (ext != "m4a" && ext != "mp4" && ext != "m4s") {
                        return false
                }
                val durUs = inFmt.getLongOrDefault(MediaFormat.KEY_DURATION, 0L)
                if (durUs <= 500_000L) {
                        return false
                }
                val maxBps = (targetBitrateKbps.toLong() * 1000L) + 64_000L
                val avgBps = (srcFile.length() * 8_000_000L) / durUs
                return avgBps <= maxBps
        }

        /**
         * 扫描曲库并增量优化所有未达到当前 AUDIO_OPT_VERSION 的曲目。
         * 每完成一首都会动态探测曲库新入队文件，防止优化途中继续导入音频时漏掉后续曲目。
         */
        fun optimizeLibrary(
                audioDir: File,
                currentPlayingPath: () -> String,
                isCancelled: () -> Boolean = { false },
                onProgress: (OptProgress) -> Unit,
        ): OptSummary {
                val queue = ArrayDeque<File>()
                val seen = HashSet<String>()
                enqueueNewPending(audioDir, queue, seen)
                if (queue.isEmpty()) {
                        return OptSummary()
                }
                var doneCount = 0
                var totalCount = queue.size
                var optimized = 0
                var skippedBusy = 0
                var failed = 0
                var savedTotal = 0L

                while (queue.isNotEmpty() && !isCancelled()) {
                        val src = queue.removeFirst()
                        val res = optimizeSingleTrack(
                                src = src,
                                audioDir = audioDir,
                                index = doneCount,
                                total = totalCount,
                                savedBefore = savedTotal,
                                currentPlayingPath = currentPlayingPath,
                                isCancelled = isCancelled,
                                onProgress = onProgress,
                        )
                        doneCount++
                        when (res.outcome) {
                                TrackOutcome.OPTIMIZED -> {
                                        optimized++
                                        savedTotal += res.savedBytes
                                }
                                TrackOutcome.SKIPPED_BUSY -> skippedBusy++
                                TrackOutcome.FAILED -> failed++
                                TrackOutcome.KEPT_ORIGINAL -> Unit
                        }
                        if (queue.isEmpty() && !isCancelled()) {
                                val added = enqueueNewPending(audioDir, queue, seen)
                                totalCount += added
                        }
                }
                return OptSummary(optimized, skippedBusy, failed, savedTotal)
        }

        private fun enqueueNewPending(
                audioDir: File,
                queue: ArrayDeque<File>,
                seen: MutableSet<String>,
        ): Int {
                val candidates = collectPendingFiles(audioDir)
                var added = 0
                for (f in candidates) {
                        if (seen.add(f.name)) {
                                queue.addLast(f)
                                added++
                        }
                }
                return added
        }

        private fun collectPendingFiles(audioDir: File): List<File> {
                val files = audioDir.listFiles()
                        ?.filter {
                                it.isFile &&
                                        TrackLibrary.isSupportedAudio(it.name)
                        }
                        ?.sortedBy { it.name.lowercase() }
                        ?: return emptyList()
                synchronized(stateLock) {
                        val map = loadRecordsLocked()
                        return files.filter { f ->
                                val rec = map[f.name]
                                rec == null || !isRecordCurrent(rec, f)
                        }
                }
        }

        private fun optimizeSingleTrack(
                src: File,
                audioDir: File,
                index: Int,
                total: Int,
                savedBefore: Long,
                currentPlayingPath: () -> String,
                isCancelled: () -> Boolean,
                onProgress: (OptProgress) -> Unit,
        ): TrackOptResult {
                if (isCancelled() || src.absolutePath == currentPlayingPath()) {
                        return TrackOptResult(TrackOutcome.SKIPPED_BUSY)
                }
                val title = src.nameWithoutExtension
                val chCount = probeChannelCount(src)
                if (chCount > 2) {
                        markOptimized(src)
                        onProgress(
                                OptProgress(
                                        doneCount = index + 1,
                                        totalCount = total,
                                        currentTitle = title,
                                        currentFraction = 1f,
                                        bytesSaved = savedBefore,
                                        oldName = src.name,
                                        newName = src.name,
                                        libraryChanged = false,
                                ),
                        )
                        return TrackOptResult(TrackOutcome.KEPT_ORIGINAL)
                }
                val oldSize = src.length()
                val oldMtime = src.lastModified()
                val tmpM4a = newTempM4aFile()
                onProgress(
                        OptProgress(
                                doneCount = index,
                                totalCount = total,
                                currentTitle = title,
                                currentFraction = 0f,
                                bytesSaved = savedBefore,
                                statusText = "正在优化曲库体积 (${index + 1}/$total): $title",
                        ),
                )
                try {
                        val ok = optimizeSourceToM4a(
                                srcFile = src,
                                dstM4a = tmpM4a,
                                isCancelled = isCancelled,
                        ) { frac, written ->
                                val live = estimateInFlightSavedBytes(
                                        oldSize,
                                        frac,
                                        written,
                                )
                                onProgress(
                                        OptProgress(
                                                doneCount = index,
                                                totalCount = total,
                                                currentTitle = title,
                                                currentFraction = frac,
                                                bytesSaved = savedBefore + live,
                                                inFlightSavedBytes = live,
                                        ),
                                )
                        }
                        if (!ok) {
                                return TrackOptResult(
                                        if (isCancelled()) TrackOutcome.SKIPPED_BUSY
                                        else TrackOutcome.FAILED,
                                )
                        }
                        if (isCancelled() || src.absolutePath == currentPlayingPath()) {
                                return TrackOptResult(TrackOutcome.SKIPPED_BUSY)
                        }
                        if (!src.isFile || src.length() != oldSize ||
                                src.lastModified() != oldMtime
                        ) {
                                return TrackOptResult(TrackOutcome.KEPT_ORIGINAL)
                        }
                        return finalizeOptimizedTrack(
                                src = src,
                                tmpM4a = tmpM4a,
                                audioDir = audioDir,
                                oldSize = oldSize,
                                index = index,
                                total = total,
                                savedBefore = savedBefore,
                                onProgress = onProgress,
                        )
                } finally {
                        tmpM4a.delete()
                }
        }

        private fun finalizeOptimizedTrack(
                src: File,
                tmpM4a: File,
                audioDir: File,
                oldSize: Long,
                index: Int,
                total: Int,
                savedBefore: Long,
                onProgress: (OptProgress) -> Unit,
        ): TrackOptResult {
                val title = src.nameWithoutExtension
                val newSize = tmpM4a.length()
                // 防负优化：非高体积格式且压缩收益 < 5% 时保留原文件并记录完成
                if (!isHeavyExt(src.extension) &&
                        newSize >= (oldSize * 95L) / 100L
                ) {
                        markOptimized(src)
                        onProgress(
                                OptProgress(
                                        doneCount = index + 1,
                                        totalCount = total,
                                        currentTitle = title,
                                        currentFraction = 1f,
                                        bytesSaved = savedBefore,
                                        oldName = src.name,
                                        newName = src.name,
                                        libraryChanged = false,
                                ),
                        )
                        return TrackOptResult(TrackOutcome.KEPT_ORIGINAL)
                }

                val dst = resolveOutputFile(audioDir, src)
                val samePath = dst.absolutePath == src.absolutePath
                if (!moveReplace(tmpM4a, dst)) {
                        return TrackOptResult(TrackOutcome.FAILED)
                }
                if (!samePath) {
                        src.delete()
                }
                recordReplacedFile(src.name, dst, samePath)
                val saved = (oldSize - dst.length()).coerceAtLeast(0L)
                onProgress(
                        OptProgress(
                                doneCount = index + 1,
                                totalCount = total,
                                currentTitle = title,
                                currentFraction = 1f,
                                bytesSaved = savedBefore + saved,
                                oldName = src.name,
                                newName = dst.name,
                                libraryChanged = true,
                        ),
                )
                val outcome = if (saved > 0L) {
                        TrackOutcome.OPTIMIZED
                } else {
                        TrackOutcome.KEPT_ORIGINAL
                }
                return TrackOptResult(outcome, saved)
        }

        private fun resolveOutputFile(audioDir: File, src: File): File {
                val base = src.nameWithoutExtension
                val ideal = File(audioDir, "$base.m4a")
                if (ideal.absolutePath == src.absolutePath || !ideal.exists()) {
                        return ideal
                }
                return TrackLibrary.uniqueAudioFile(audioDir, base, "m4a")
        }

        private fun recordReplacedFile(
                oldName: String,
                dst: File,
                samePath: Boolean,
        ) {
                synchronized(stateLock) {
                        val map = loadRecordsLocked()
                        if (!samePath) {
                                map.remove(oldName)
                        }
                        map[dst.name] = buildRecord(dst)
                        saveRecordsLocked(map)
                }
        }

        private fun probeChannelCount(src: File): Int {
                val extractor = MediaExtractor()
                return try {
                        extractor.setDataSource(src.absolutePath)
                        for (i in 0 until extractor.trackCount) {
                                val fmt = extractor.getTrackFormat(i)
                                if (fmt.getString(MediaFormat.KEY_MIME).orEmpty().startsWith("audio/")) {
                                        if (fmt.containsKey(MediaFormat.KEY_CHANNEL_COUNT)) {
                                                return fmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                                        }
                                        break
                                }
                        }
                        0
                } catch (_: Exception) {
                        0
                } finally {
                        runCatching { extractor.release() }
                }
        }

        private fun newTempM4aFile(): File {
                val id = UUID.randomUUID().toString().take(8)
                return File(context.cacheDir, "lumi_opt_$id.m4a")
        }

        private fun isValidOutput(file: File): Boolean {
                return file.isFile && file.length() >= MIN_VALID_BYTES
        }

        companion object {
                /**
                 * 音频体积优化模块版本号：
                 * 仅当压缩策略/编码参数升级并递增该版本号时，才会重新优化旧版记录。
                 */
                const val AUDIO_OPT_VERSION = 1

                private const val STATE_FILE_NAME = "audio_opt_state.tsv"
                private const val STATE_HEADER = "# lumigtk-audio-opt-state v1"
                internal const val TARGET_BITRATE_BPS = 128_000
                private const val FAST_REMUX_MAX_BPS = 165_000L
                internal const val MIN_VALID_BYTES = 1024L

                /**
                 * 根据单曲已编码进度与已写出压缩字节数，实时估算本曲进行中已节省字节数。
                 */
                internal fun estimateInFlightSavedBytes(
                        oldSizeBytes: Long,
                        fraction: Float,
                        writtenBytes: Long,
                ): Long {
                        if (oldSizeBytes <= 0L) {
                                return 0L
                        }
                        val frac = fraction.coerceIn(0f, 1f).toDouble()
                        val processed = (oldSizeBytes * frac).toLong()
                                .coerceIn(0L, oldSizeBytes)
                        return (processed - writtenBytes.coerceAtLeast(0L))
                                .coerceAtLeast(0L)
                }
        }
}

private class PcmChunk(
        val data: ByteArray,
        var offset: Int = 0,
) {
        val remaining: Int get() = data.size - offset
}

/**
 * 全速零空等 MediaCodec 转码会话：
 * 将 4 个阶段拆为扁平方法，全部采用 timeoutUs=0 贪婪批处理，仅全链路无进展时休眠 1ms。
 */
private class TranscodeSession(
        private val srcFile: File,
        private val dstM4a: File,
        private val bitrateBps: Int,
        private val startUs: Long,
        private val endUs: Long,
        private val isCancelled: () -> Boolean,
        private val onTrackProgress: ((Float, Long) -> Unit)?,
) {
        private val extractor = MediaExtractor()
        private var decoder: MediaCodec? = null
        private var encoder: MediaCodec? = null
        private var muxer: MediaMuxer? = null

        private var durUs = 0L
        private var sampleRate = 44100
        private var srcChannels = 2
        private var outChannels = 2
        private var pcmEncoding = AudioFormat.ENCODING_PCM_16BIT
        private var muxTrack = -1
        private var muxStarted = false
        private var encReady = false
        private var extractorDone = false
        private var decoderDone = false
        private var encoderEosSent = false
        private var encoderDone = false
        private var pcmSamplesWritten = 0L
        private var lastMuxPtsUs = -1L
        private var muxedBytes = 0L
        private var lastReportMs = 0L

        private val decInfo = MediaCodec.BufferInfo()
        private val encInfo = MediaCodec.BufferInfo()
        private val pcmQueue = ArrayDeque<PcmChunk>(24)

        fun run(): Boolean {
                return try {
                        if (!preparePipeline()) {
                                return false
                        }
                        var idleTicks = 0
                        while (!encoderDone) {
                                if (Thread.currentThread().isInterrupted ||
                                        isCancelled()
                                ) {
                                        return false
                                }
                                val progressed = stepPipeline()
                                if (progressed) {
                                        idleTicks = 0
                                } else if (!encoderDone) {
                                        if (++idleTicks > 5000) {
                                                // 连续 5 秒无任何编解码进展：中止防损坏音频卡死队列
                                                return false
                                        }
                                        Thread.sleep(1L)
                                }
                        }
                        if (muxStarted) {
                                muxer?.stop()
                        }
                        muxStarted
                } catch (_: Exception) {
                        false
                } finally {
                        releaseAll()
                }
        }

        private fun preparePipeline(): Boolean {
                extractor.setDataSource(srcFile.absolutePath)
                val trackIdx = findAudioTrack(extractor)
                if (trackIdx < 0) {
                        return false
                }
                extractor.selectTrack(trackIdx)
                val inFmt = extractor.getTrackFormat(trackIdx)
                val mime = inFmt.getString(MediaFormat.KEY_MIME) ?: return false
                durUs = inFmt.getLongOrDefault(MediaFormat.KEY_DURATION, 0L)
                if (startUs > 0L) {
                        extractor.seekTo(
                                startUs,
                                MediaExtractor.SEEK_TO_CLOSEST_SYNC,
                        )
                }
                val effectiveEnd = if (endUs > startUs) endUs else durUs
                if (effectiveEnd > startUs) {
                        durUs = effectiveEnd - startUs
                }
                sampleRate = inFmt.getIntegerOrDefault(
                        MediaFormat.KEY_SAMPLE_RATE,
                        44100,
                )
                // 高于 48 kHz 的 Hi-Res 无损若无重采样不可强行改采样率标签，保留原文件防慢放变调
                if (!isSupportedAacSampleRate(sampleRate)) {
                        return false
                }
                srcChannels = inFmt.getIntegerOrDefault(
                        MediaFormat.KEY_CHANNEL_COUNT,
                        2,
                )
                pcmEncoding = inFmt.getIntegerOrDefault(
                        MediaFormat.KEY_PCM_ENCODING,
                        AudioFormat.ENCODING_PCM_16BIT,
                )
                if (srcChannels > 2) {
                        throw IllegalArgumentException(
                                "Unsupported multichannel audio ($srcChannels ch): preserving original",
                        )
                }
                outChannels = srcChannels.coerceIn(1, 2)

                // 先赋值给成员变量再 configure/start，确保抛异常时 finally 可稳定释放原生编解码器
                val dec = MediaCodec.createDecoderByType(mime)
                decoder = dec
                dec.configure(inFmt, null, null, 0)
                dec.start()
                muxer = MediaMuxer(
                        dstM4a.absolutePath,
                        MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4,
                )
                return true
        }

        private fun stepPipeline(): Boolean {
                var progressed = feedDecoder()
                if (drainDecoder()) {
                        progressed = true
                }
                if (feedEncoder()) {
                        progressed = true
                }
                if (drainEncoder()) {
                        progressed = true
                }
                return progressed
        }

        private fun ensureEncoder() {
                if (encReady) {
                        return
                }
                if (!isSupportedAacSampleRate(sampleRate)) {
                        throw IllegalArgumentException(
                                "Unsupported AAC sample rate: $sampleRate",
                        )
                }
                if (!isSupportedPcmEncoding(pcmEncoding)) {
                        throw IllegalArgumentException(
                                "Unsupported PCM encoding: $pcmEncoding",
                        )
                }
                if (srcChannels > 2) {
                        throw IllegalArgumentException(
                                "Unsupported multichannel audio ($srcChannels ch): preserving original",
                        )
                }
                outChannels = srcChannels.coerceIn(1, 2)
                val encFmt = MediaFormat.createAudioFormat(
                        MediaFormat.MIMETYPE_AUDIO_AAC,
                        sampleRate,
                        outChannels,
                )
                encFmt.setInteger(
                        MediaFormat.KEY_AAC_PROFILE,
                        MediaCodecInfo.CodecProfileLevel.AACObjectLC,
                )
                encFmt.setInteger(
                        MediaFormat.KEY_BIT_RATE,
                        bitrateBps,
                )
                encFmt.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 32768)

                val enc = MediaCodec.createEncoderByType(
                        MediaFormat.MIMETYPE_AUDIO_AAC,
                )
                encoder = enc
                enc.configure(
                        encFmt,
                        null,
                        null,
                        MediaCodec.CONFIGURE_FLAG_ENCODE,
                )
                enc.start()
                encReady = true
        }

        private fun feedDecoder(): Boolean {
                val dec = decoder ?: return false
                var progressed = false
                while (!extractorDone) {
                        val inIdx = dec.dequeueInputBuffer(0L)
                        if (inIdx < 0) {
                                break
                        }
                        val ibuf = dec.getInputBuffer(inIdx) ?: break
                        val n = extractor.readSampleData(ibuf, 0)
                        val samplePts = extractor.sampleTime
                        if (n < 0 || (endUs > 0L && samplePts >= endUs)) {
                                dec.queueInputBuffer(
                                        inIdx,
                                        0,
                                        0,
                                        0L,
                                        MediaCodec.BUFFER_FLAG_END_OF_STREAM,
                                )
                                extractorDone = true
                        } else {
                                val pts = samplePts.coerceAtLeast(0L)
                                dec.queueInputBuffer(inIdx, 0, n, pts, 0)
                                extractor.advance()
                        }
                        progressed = true
                }
                return progressed
        }

        private fun drainDecoder(): Boolean {
                val dec = decoder ?: return false
                var progressed = false
                while (!decoderDone && pcmQueue.size < 16) {
                        val outIdx = dec.dequeueOutputBuffer(decInfo, 0L)
                        if (outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                                applyDecoderFormat(dec.outputFormat)
                                progressed = true
                                continue
                        }
                        if (outIdx < 0) {
                                break
                        }
                        consumeDecodedBuffer(dec, outIdx)
                        progressed = true
                }
                return progressed
        }

        private fun applyDecoderFormat(ofmt: MediaFormat) {
                sampleRate = ofmt.getIntegerOrDefault(
                        MediaFormat.KEY_SAMPLE_RATE,
                        sampleRate,
                )
                srcChannels = ofmt.getIntegerOrDefault(
                        MediaFormat.KEY_CHANNEL_COUNT,
                        srcChannels,
                )
                pcmEncoding = ofmt.getIntegerOrDefault(
                        MediaFormat.KEY_PCM_ENCODING,
                        pcmEncoding,
                )
        }

        private fun consumeDecodedBuffer(dec: MediaCodec, outIdx: Int) {
                val obuf = dec.getOutputBuffer(outIdx)
                if (obuf != null && decInfo.size > 0) {
                        ensureEncoder()
                        obuf.position(decInfo.offset)
                        obuf.limit(decInfo.offset + decInfo.size)
                        val raw = ByteArray(decInfo.size)
                        obuf.get(raw)
                        val pcm16 = convertPcmTo16Bit(raw, pcmEncoding)
                                ?: throw IllegalStateException(
                                        "Unsupported PCM encoding: $pcmEncoding",
                                )
                        val norm = downmixIfNeeded(pcm16, srcChannels, outChannels)
                        pcmQueue.addLast(PcmChunk(norm))
                }
                val eos = (decInfo.flags and
                        MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0
                dec.releaseOutputBuffer(outIdx, false)
                if (eos) {
                        decoderDone = true
                }
        }

        private fun feedEncoder(): Boolean {
                val enc = encoder
                if (enc == null) {
                        if (decoderDone) {
                                encoderDone = true
                        }
                        return false
                }
                if (encoderEosSent) {
                        return false
                }
                var progressed = pumpPcmIntoEncoder(enc)
                if (decoderDone && pcmQueue.isEmpty()) {
                        if (queueEncoderEos(enc)) {
                                progressed = true
                        }
                }
                return progressed
        }

        private fun pumpPcmIntoEncoder(enc: MediaCodec): Boolean {
                var progressed = false
                val frameBytes = (outChannels * 2).coerceAtLeast(2)
                val safeRate = sampleRate.coerceAtLeast(8000)
                while (pcmQueue.isNotEmpty()) {
                        val eIn = enc.dequeueInputBuffer(0L)
                        if (eIn < 0) {
                                break
                        }
                        val ebuf = enc.getInputBuffer(eIn) ?: break
                        val head = pcmQueue.first()
                        val toWrite = minOf(head.remaining, ebuf.capacity())
                        ebuf.clear()
                        ebuf.put(head.data, head.offset, toWrite)
                        head.offset += toWrite
                        if (head.remaining <= 0) {
                                pcmQueue.removeFirst()
                        }
                        val ptsUs = (pcmSamplesWritten * 1_000_000L) / safeRate
                        pcmSamplesWritten += toWrite / frameBytes
                        enc.queueInputBuffer(eIn, 0, toWrite, ptsUs, 0)
                        progressed = true
                }
                return progressed
        }

        private fun queueEncoderEos(enc: MediaCodec): Boolean {
                val eIn = enc.dequeueInputBuffer(0L)
                if (eIn < 0) {
                        return false
                }
                val safeRate = sampleRate.coerceAtLeast(8000)
                val ptsUs = (pcmSamplesWritten * 1_000_000L) / safeRate
                enc.queueInputBuffer(
                        eIn,
                        0,
                        0,
                        ptsUs,
                        MediaCodec.BUFFER_FLAG_END_OF_STREAM,
                )
                encoderEosSent = true
                return true
        }

        private fun drainEncoder(): Boolean {
                val enc = encoder ?: return false
                val mux = muxer ?: return false
                var progressed = false
                while (true) {
                        val eOut = enc.dequeueOutputBuffer(encInfo, 0L)
                        if (eOut == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                                startMuxerIfNeeded(mux, enc.outputFormat)
                                progressed = true
                                continue
                        }
                        if (eOut < 0) {
                                break
                        }
                        val eos = writeEncodedFrame(enc, mux, eOut)
                        progressed = true
                        if (eos) {
                                encoderDone = true
                                break
                        }
                }
                return progressed
        }

        private fun startMuxerIfNeeded(mux: MediaMuxer, fmt: MediaFormat) {
                if (muxStarted) {
                        return
                }
                muxTrack = mux.addTrack(fmt)
                mux.start()
                muxStarted = true
        }

        private fun writeEncodedFrame(
                enc: MediaCodec,
                mux: MediaMuxer,
                eOut: Int,
        ): Boolean {
                val obuf = enc.getOutputBuffer(eOut)
                val isCfg = (encInfo.flags and
                        MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0
                if (!isCfg && encInfo.size > 0 && muxStarted && obuf != null) {
                        obuf.position(encInfo.offset)
                        obuf.limit(encInfo.offset + encInfo.size)
                        if (encInfo.presentationTimeUs <= lastMuxPtsUs) {
                                encInfo.presentationTimeUs = lastMuxPtsUs + 1L
                        }
                        lastMuxPtsUs = encInfo.presentationTimeUs
                        mux.writeSampleData(muxTrack, obuf, encInfo)
                        muxedBytes += encInfo.size
                        reportLiveProgress()
                }
                val eos = (encInfo.flags and
                        MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0
                enc.releaseOutputBuffer(eOut, false)
                return eos
        }

        private fun reportLiveProgress() {
                val cb = onTrackProgress ?: return
                if (durUs <= 0L) {
                        return
                }
                val now = SystemClock.uptimeMillis()
                if (now - lastReportMs < 100L) {
                        return
                }
                lastReportMs = now
                val frac = (lastMuxPtsUs.toFloat() / durUs.toFloat())
                        .coerceIn(0f, 0.99f)
                cb(frac, muxedBytes)
        }

        private fun releaseAll() {
                runCatching { decoder?.stop() }
                runCatching { decoder?.release() }
                runCatching { encoder?.stop() }
                runCatching { encoder?.release() }
                runCatching { muxer?.release() }
                runCatching { extractor.release() }
        }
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
        durUs: Long,
        startUs: Long,
        endUs: Long,
        isCancelled: () -> Boolean,
        onTrackProgress: ((Float, Long) -> Unit)?,
): Boolean {
        var muxer: MediaMuxer? = null
        return try {
                extractor.selectTrack(trackIdx)
                if (startUs > 0L) {
                        extractor.seekTo(
                                startUs,
                                MediaExtractor.SEEK_TO_CLOSEST_SYNC,
                        )
                }
                muxer = MediaMuxer(
                        dstM4a.absolutePath,
                        MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4,
                )
                val muxTrack = muxer.addTrack(inFmt)
                muxer.start()
                val maxInput = inFmt.getIntegerOrDefault(
                        MediaFormat.KEY_MAX_INPUT_SIZE,
                        256 * 1024,
                ).coerceIn(256 * 1024, 4 * 1024 * 1024)
                val buf = ByteBuffer.allocate(maxInput)
                val info = MediaCodec.BufferInfo()
                var lastReportMs = 0L
                var muxedBytes = 0L
                var basePts = -1L
                var lastRelPts = -1L
                val spanUs = if (endUs > startUs) endUs - startUs else durUs

                while (true) {
                        if (Thread.currentThread().isInterrupted ||
                                isCancelled()
                        ) {
                                return false
                        }
                        val size = extractor.readSampleData(buf, 0)
                        if (size < 0) {
                                break
                        }
                        val rawPts = extractor.sampleTime.coerceAtLeast(0L)
                        if (endUs > 0L && rawPts >= endUs) {
                                break
                        }
                        if (basePts < 0L) {
                                basePts = rawPts
                        }
                        var relPts = (rawPts - basePts).coerceAtLeast(0L)
                        if (lastRelPts >= 0L && relPts <= lastRelPts) {
                                relPts = lastRelPts + 1L
                        }
                        lastRelPts = relPts
                        val codecFlags = if ((extractor.sampleFlags and
                                        MediaExtractor.SAMPLE_FLAG_SYNC) != 0
                        ) {
                                MediaCodec.BUFFER_FLAG_KEY_FRAME
                        } else {
                                0
                        }
                        info.set(0, size, relPts, codecFlags)
                        muxer.writeSampleData(muxTrack, buf, info)
                        muxedBytes += size
                        lastReportMs = maybeReportRemux(
                                relPts,
                                spanUs,
                                muxedBytes,
                                lastReportMs,
                                onTrackProgress,
                        )
                        extractor.advance()
                }
                muxer.stop()
                muxedBytes > 0L
        } catch (_: Exception) {
                false
        } finally {
                runCatching { muxer?.release() }
        }
}

private fun maybeReportRemux(
        ptsUs: Long,
        durUs: Long,
        muxedBytes: Long,
        lastReportMs: Long,
        onTrackProgress: ((Float, Long) -> Unit)?,
): Long {
        if (onTrackProgress == null || durUs <= 0L) {
                return lastReportMs
        }
        val now = SystemClock.uptimeMillis()
        if (now - lastReportMs < 100L) {
                return lastReportMs
        }
        val frac = (ptsUs.toFloat() / durUs.toFloat()).coerceIn(0f, 0.99f)
        onTrackProgress(frac, muxedBytes)
        return now
}

private fun downmixIfNeeded(
        pcm: ByteArray,
        srcCh: Int,
        dstCh: Int,
): ByteArray {
        if (srcCh <= dstCh || srcCh <= 2) {
                return pcm
        }
        val frames = pcm.size / (srcCh * 2)
        val out = ByteArray(frames * dstCh * 2)
        val inBuf = ByteBuffer.wrap(pcm).order(ByteOrder.LITTLE_ENDIAN)
        val outBuf = ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN)
        for (f in 0 until frames) {
                val base = f * srcCh * 2
                val l = inBuf.getShort(base).toInt().coerceIn(-32768, 32767)
                outBuf.putShort(l.toShort())
                if (dstCh == 2) {
                        val r = inBuf.getShort(base + 2).toInt()
                                .coerceIn(-32768, 32767)
                        outBuf.putShort(r.toShort())
                }
        }
        return out
}

internal fun isSupportedAacSampleRate(rate: Int): Boolean {
        return when (rate) {
                8000, 11025, 12000, 16000, 22050, 24000,
                32000, 44100, 48000 -> true
                else -> false
        }
}

internal fun isSupportedPcmEncoding(encoding: Int): Boolean {
        return encoding == AudioFormat.ENCODING_PCM_16BIT ||
                encoding == AudioFormat.ENCODING_PCM_FLOAT ||
                encoding == AudioFormat.ENCODING_PCM_24BIT_PACKED ||
                encoding == AudioFormat.ENCODING_PCM_32BIT
}

/**
 * 将非 16-bit PCM（24-bit packed / 32-bit int / 32-bit float）无失真量化为
 * AAC MediaCodec 要求的 16-bit 小端有符号 PCM；不支持的格式返回 null 以保留原文件。
 */
internal fun convertPcmTo16Bit(raw: ByteArray, encoding: Int): ByteArray? {
        return when (encoding) {
                AudioFormat.ENCODING_PCM_16BIT -> raw
                AudioFormat.ENCODING_PCM_24BIT_PACKED -> {
                        val samples = raw.size / 3
                        val out = ByteArray(samples * 2)
                        var si = 0
                        var di = 0
                        while (si + 2 < raw.size) {
                                // 小端 24-bit 取高 16 位 [byte1, byte2]
                                out[di] = raw[si + 1]
                                out[di + 1] = raw[si + 2]
                                si += 3
                                di += 2
                        }
                        out
                }
                AudioFormat.ENCODING_PCM_32BIT -> {
                        val samples = raw.size / 4
                        val out = ByteArray(samples * 2)
                        var si = 0
                        var di = 0
                        while (si + 3 < raw.size) {
                                // 小端 32-bit 取高 16 位 [byte2, byte3]
                                out[di] = raw[si + 2]
                                out[di + 1] = raw[si + 3]
                                si += 4
                                di += 2
                        }
                        out
                }
                AudioFormat.ENCODING_PCM_FLOAT -> {
                        val samples = raw.size / 4
                        val out = ByteArray(samples * 2)
                        val inBuf = ByteBuffer.wrap(raw)
                                .order(ByteOrder.LITTLE_ENDIAN)
                        val outBuf = ByteBuffer.wrap(out)
                                .order(ByteOrder.LITTLE_ENDIAN)
                        for (i in 0 until samples) {
                                val f = inBuf.getFloat(i * 4)
                                val clamped = if (f.isNaN()) {
                                        0f
                                } else {
                                        f.coerceIn(-1f, 1f)
                                }
                                val s16 = (clamped * 32767f).toInt()
                                        .coerceIn(-32768, 32767)
                                outBuf.putShort(i * 2, s16.toShort())
                        }
                        out
                }
                else -> null
        }
}

private fun MediaFormat.getIntegerOrDefault(key: String, default: Int): Int {
        return if (containsKey(key)) getInteger(key) else default
}

private fun MediaFormat.getLongOrDefault(key: String, default: Long): Long {
        return if (containsKey(key)) getLong(key) else default
}

private fun isHeavyExt(ext: String): Boolean {
        val low = ext.lowercase()
        return low == "flac" || low == "wav" || low == "ogg" || low == "opus"
}

private fun moveReplace(src: File, dst: File): Boolean {
        // 先写至目标同分区临时文件并校验有效，再原子替换，绝不在复制成功前删除原曲目
        val parent = dst.parentFile ?: return false
        val staged = File(
                parent,
                ".${dst.name}.${UUID.randomUUID().toString().take(8)}.tmp",
        )
        val stagedOk = if (src.renameTo(staged)) {
                true
        } else {
                runCatching {
                        src.inputStream().use { ins ->
                                staged.outputStream().use { out ->
                                        ins.copyTo(out)
                                }
                        }
                        staged.isFile &&
                                staged.length() >= AudioOptimizer.MIN_VALID_BYTES
                }.getOrDefault(false)
        }
        if (!stagedOk) {
                staged.delete()
                return false
        }
        if (staged.renameTo(dst)) {
                src.delete()
                return true
        }
        if (dst.exists() && dst.delete() && staged.renameTo(dst)) {
                src.delete()
                return true
        }
        staged.delete()
        return false
}
