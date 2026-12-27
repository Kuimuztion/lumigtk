/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app

import android.media.AudioFormat
import androidx.compose.ui.geometry.Offset
import dev.lumigtk.app.data.AudioFxEngine
import dev.lumigtk.app.data.AudioOptimizer
import dev.lumigtk.app.data.BackupAndUpdateManager
import dev.lumigtk.app.data.LanSyncManager
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.data.SafeFileOps
import dev.lumigtk.app.data.TrackLibrary
import dev.lumigtk.app.data.TrackMetaStore
import dev.lumigtk.app.data.convertPcmTo16Bit
import dev.lumigtk.app.data.isSupportedAacSampleRate
import dev.lumigtk.app.importer.VideoImporter
import dev.lumigtk.app.model.EqPresets
import dev.lumigtk.app.model.LumiSettings
import dev.lumigtk.app.model.PlayMode
import dev.lumigtk.app.model.RgbColor
import dev.lumigtk.app.model.SmartPlaylistFilter
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.player.QueueNavigator
import dev.lumigtk.app.theme.MonetEngine
import dev.lumigtk.app.ui.clampPolarWrap
import dev.lumigtk.app.ui.formatCacheSize
import dev.lumigtk.app.ui.hsvToRgb
import dev.lumigtk.app.ui.parseHexColor
import dev.lumigtk.app.ui.rawAngleFraction
import dev.lumigtk.app.ui.rgbToHex
import dev.lumigtk.app.ui.rgbToHsv
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.File
import kotlin.random.Random

/**
 * LumiGTK 核心逻辑单元测试：
 * Monet OKLCH WCAG AA、纯随机遍历、单曲续播、自定义排序、色盘转换与链接清洗。
 */
class LumiCoreTest {
        @Test
        fun monetPalettePassesWcagAaAcrossSeedsAndModes() {
                val seeds = MonetEngine.presets + listOf(
                        RgbColor(251, 114, 153),
                        RgbColor(255, 224, 64),
                )
                for (seed in seeds) {
                        for (dark in listOf(false, true)) {
                                val pal = MonetEngine.computePalette(
                                        LumiSettings(
                                                darkMode = dark,
                                                seedColor = seed,
                                        ),
                                )
                                assertTrue(
                                        MonetEngine.contrastRatio(
                                                pal.onPrimary,
                                                pal.primary,
                                        ) >= 4.5,
                                )
                                assertTrue(
                                        MonetEngine.contrastRatio(
                                                pal.onPrimaryContainer,
                                                pal.primaryContainer,
                                        ) >= 4.5,
                                )
                                assertTrue(
                                        MonetEngine.contrastRatio(
                                                pal.onSecondaryContainer,
                                                pal.secondaryContainer,
                                        ) >= 4.5,
                                )
                                assertTrue(
                                        MonetEngine.contrastRatio(
                                                pal.onSurface,
                                                pal.surface,
                                        ) >= 4.5,
                                )
                                assertTrue(
                                        MonetEngine.contrastRatio(
                                                pal.onSurfaceVariant,
                                                pal.surface,
                                        ) >= 4.5,
                                )
                        }
                }
        }

        @Test
        fun shufflePerformsPureRandomTraversalWithoutFixedCycle() {
                val tracks = (1..5).map { i ->
                        TrackItem("/audio/t$i.flac", "t$i", 100L)
                }
                val nav = QueueNavigator(Random(42))
                nav.updateTracks(tracks)
                nav.onTrackSelected(tracks[3].path)
                nav.setPlayMode(PlayMode.SHUFFLE)

                // 第一轮剩余 4 首 + 后续 5 轮完整遍历（共 29 次切歌）
                val played = mutableListOf(tracks[3].path)
                repeat(29) {
                        val nxt = nav.nextTrack(naturalEnd = false)
                        assertNotNull(nxt)
                        assertNotEquals(played.last(), nxt!!.path)
                        played.add(nxt.path)
                }
                // 每连续 5 首均完整遍历全部 5 首曲目（无重复、无遗漏）
                val rounds = played.chunked(5)
                assertEquals(6, rounds.size)
                rounds.forEach { round ->
                        assertEquals(5, round.toSet().size)
                }
                // 确认不是固定循环序列（至少存在多种不同的随机排列）
                assertTrue(rounds.toSet().size > 2)
        }

        @Test
        fun singleTrackAutoRepeatsInSequentialAndShuffle() {
                val solo = listOf(TrackItem("/audio/solo.flac", "solo", 100L))
                val nav = QueueNavigator(Random(7))
                nav.updateTracks(solo)
                nav.onTrackSelected(solo[0].path)

                for (mode in listOf(PlayMode.SEQUENTIAL, PlayMode.SHUFFLE)) {
                        nav.setPlayMode(mode)
                        assertEquals(
                                solo[0].path,
                                nav.nextTrack(naturalEnd = true)?.path,
                        )
                        assertEquals(
                                solo[0].path,
                                nav.nextTrack(naturalEnd = false)?.path,
                        )
                        assertEquals(solo[0].path, nav.prevTrack()?.path)
                }
        }

        @Test
        fun applySavedOrderPreservesCustomOrderAndAppendsNew() {
                val raw = listOf(
                        TrackItem("/a/a.flac", "a", 1L),
                        TrackItem("/a/b.flac", "b", 1L),
                        TrackItem("/a/c.flac", "c", 1L),
                        TrackItem("/a/d.flac", "d", 1L),
                )
                val ordered = TrackLibrary.applySavedOrder(
                        raw,
                        listOf("c.flac", "a.flac"),
                )
                assertEquals(
                        listOf("c", "a", "b", "d"),
                        ordered.map { it.title },
                )
        }

        @Test
        fun customColorHexAndHsvRoundTrip() {
                val orig = RgbColor(56, 178, 224)
                val hsv = rgbToHsv(orig)
                val back = hsvToRgb(hsv[0], hsv[1], hsv[2])
                assertTrue(kotlin.math.abs(orig.r - back.r) <= 1)
                assertTrue(kotlin.math.abs(orig.g - back.g) <= 1)
                assertTrue(kotlin.math.abs(orig.b - back.b) <= 1)
                assertEquals("#38B2E0", rgbToHex(orig))
                assertEquals(orig, parseHexColor("#38b2e0"))
                assertNull(parseHexColor("not-a-hex"))
        }

        @Test
        fun importerExtractsSupportedVideoUrls() {
                val bili = "【鸣潮3.1神曲】https://www.bilibili.com/video/" +
                        "BV1ssFZzHE45?p=2&vd_source=abc 分享"
                assertEquals(
                        "https://www.bilibili.com/video/BV1ssFZzHE45?p=2&vd_source=abc",
                        VideoImporter.extractSupportedUrl(bili),
                )
                val dy = "复制打开抖音 https://v.douyin.com/iY8abcd/ 看看"
                assertEquals(
                        "https://v.douyin.com/iY8abcd/",
                        VideoImporter.extractSupportedUrl(dy),
                )
                val ks = "快手视频 https://v.kuaishou.com/xyz123"
                assertEquals(
                        "https://v.kuaishou.com/xyz123",
                        VideoImporter.extractSupportedUrl(ks),
                )
                assertNull(
                        VideoImporter.extractSupportedUrl(
                                "https://example.com/watch?v=1",
                        ),
                )
        }

        @Test
        fun trackTitleAndFilenameSanitizeCorrectly() {
                assertEquals(
                        "灼尽如海苍穹_爱弥斯",
                        VideoImporter.extractTrackTitle(
                                "灼尽如海苍穹:爱弥斯 [BV1ssFZzHE45].flac",
                        ),
                )
                assertEquals("", TrackLibrary.sanitizeFilename("..."))
                val tmp = File(
                        System.getProperty("java.io.tmpdir"),
                        "lumi-unit-${System.nanoTime()}",
                ).apply { mkdirs() }
                try {
                        val f1 = TrackLibrary.uniqueAudioFile(
                                tmp, "Song", "flac",
                        )
                        f1.writeText("a")
                        val f2 = TrackLibrary.uniqueAudioFile(
                                tmp, "Song", "flac",
                        )
                        assertEquals("Song (2).flac", f2.name)
                } finally {
                        tmp.deleteRecursively()
                }
        }

        @Test
        fun downloadRequestPlacesEndOfOptionsAfterInjectedFlags() {
                val url = "https://www.bilibili.com/video/BV1ND6jBREV9"
                val req = VideoImporter.buildDownloadRequest(
                        url = url,
                        outputTemplate = "/tmp/%(title)s.%(ext)s",
                        cookiesFile = null,
                )
                // 模拟 YoutubeDL.executeImpl() 在执行前自动追加的内部参数
                req.addOption("--no-cache-dir")
                req.addOption("--js-runtimes", "quickjs:/data/app/libqjs.so")
                req.addOption("--ffmpeg-location", "/data/app/libffmpeg.so")

                val cmd = req.buildCommand()
                val dashIdx = cmd.indexOf("--")
                val ffIdx = cmd.indexOf("--ffmpeg-location")
                val urlIdx = cmd.indexOf(url)

                assertTrue(ffIdx >= 0)
                assertTrue(dashIdx > ffIdx + 1)
                assertEquals(cmd.size - 2, dashIdx)
                assertEquals(cmd.size - 1, urlIdx)
        }

        @Test
        fun estimateInFlightSavedBytesTracksLiveCompressionProgress() {
                val orig = 50L * 1024L * 1024L
                assertEquals(
                        0L,
                        AudioOptimizer.estimateInFlightSavedBytes(
                                oldSizeBytes = orig,
                                fraction = 0f,
                                writtenBytes = 0L,
                        ),
                )
                val midSaved = AudioOptimizer.estimateInFlightSavedBytes(
                        oldSizeBytes = orig,
                        fraction = 0.5f,
                        writtenBytes = 2L * 1024L * 1024L,
                )
                assertEquals(23L * 1024L * 1024L, midSaved)
                // 低码率文件写出大于等于已处理源字节时钳制为 0，不出现负数
                assertEquals(
                        0L,
                        AudioOptimizer.estimateInFlightSavedBytes(
                                oldSizeBytes = 4L * 1024L * 1024L,
                                fraction = 0.5f,
                                writtenBytes = 3L * 1024L * 1024L,
                        ),
                )
        }

        @Test
        fun formatCacheSizeDisplaysHumanReadableUnits() {
                assertEquals("0 B", formatCacheSize(0L))
                assertEquals("0 B", formatCacheSize(-12L))
                assertEquals("512 B", formatCacheSize(512L))
                assertEquals("2.5 KB", formatCacheSize(2560L))
                assertEquals("12.5 MB", formatCacheSize(13_107_200L))
        }

        @Test
        fun urlValidationRejectsSpoofedAuthorityAndSchemes() {
                assertFalse(
                        VideoImporter.isSupportedUrl(
                                "file://bilibili.com/etc/passwd",
                        ),
                )
                assertFalse(
                        VideoImporter.isSupportedUrl(
                                "javascript://bilibili.com/%0aalert(1)",
                        ),
                )
                assertFalse(
                        VideoImporter.isSupportedUrl(
                                "https://bilibili.com@evil.com/steal",
                        ),
                )
                assertFalse(
                        VideoImporter.isSupportedUrl(
                                "https://evil.com@bilibili.com/video/BV1",
                        ),
                )
                assertFalse(
                        VideoImporter.isSupportedUrl(
                                "https://evil.com\\@bilibili.com/x",
                        ),
                )
                assertEquals(
                        "https://b23.tv/abc123",
                        VideoImporter.extractSupportedUrl(
                                "看这个 http://b23.tv/abc123",
                        ),
                )
        }

        @Test
        fun safeFileOpsBlocksPathTraversalAndEnforcesBounds() {
                val base = File(
                        System.getProperty("java.io.tmpdir"),
                        "lumi-safe-${System.nanoTime()}",
                ).apply { mkdirs() }
                try {
                        assertNull(SafeFileOps.safeChildFile(base, "../cookies.txt"))
                        assertNull(SafeFileOps.safeChildFile(base, "sub/a.jpg"))
                        assertNull(SafeFileOps.safeChildFile(base, ".."))
                        assertNull(SafeFileOps.safeChildFile(base, "a\\b.jpg"))
                        val okChild = SafeFileOps.safeChildFile(base, "cus_1.jpg")
                        assertNotNull(okChild)
                        assertTrue(SafeFileOps.isWithinDir(base, okChild!!))

                        val dst = File(base, "bounded.bin")
                        assertTrue(
                                SafeFileOps.copyStreamBounded(
                                        ByteArrayInputStream(ByteArray(128)),
                                        dst,
                                        256L,
                                ),
                        )
                        assertTrue(dst.isFile)
                        assertFalse(
                                SafeFileOps.copyStreamBounded(
                                        ByteArrayInputStream(ByteArray(512)),
                                        dst,
                                        256L,
                                ),
                        )
                        assertFalse(dst.exists())
                        assertNull(
                                SafeFileOps.readTextBounded(
                                        ByteArrayInputStream(ByteArray(512)),
                                        128L,
                                ),
                        )
                } finally {
                        base.deleteRecursively()
                }
        }

        @Test
        fun polarRingAngleAndWrapClampWorkAccurately() {
                assertEquals(
                        0f,
                        rawAngleFraction(Offset(100f, 10f), 200f, 200f),
                        0.01f,
                )
                assertEquals(
                        0.25f,
                        rawAngleFraction(Offset(190f, 100f), 200f, 200f),
                        0.01f,
                )
                assertEquals(
                        0.5f,
                        rawAngleFraction(Offset(100f, 190f), 200f, 200f),
                        0.01f,
                )
                assertEquals(
                        0.75f,
                        rawAngleFraction(Offset(10f, 100f), 200f, 200f),
                        0.01f,
                )
                assertEquals(1f, clampPolarWrap(0.95f, 0.02f), 0.001f)
                assertEquals(0f, clampPolarWrap(0.05f, 0.98f), 0.001f)
                assertEquals(0.42f, clampPolarWrap(0.35f, 0.42f), 0.001f)
        }

        @Test
        fun bilibiliFastPathParsesBvidPagesAndDashAudioStreams() {
                val ref1 = VideoImporter.parseBilibiliVideoRef(
                        "https://www.bilibili.com/video/BV1GJ411x7h7?p=3&vd_source=xyz",
                )
                assertNotNull(ref1)
                assertEquals("BV1GJ411x7h7", ref1!!.bvid)
                assertEquals(3, ref1.page)
                assertNull(
                        VideoImporter.parseBilibiliVideoRef(
                                "https://www.douyin.com/video/123456",
                        ),
                )

                val sampleView = """
                        {"code":0,"data":{"title":"测试\u6b4c\u66f2 \"A\"","pic":"http:\/\/i1.hdslb.com\/a.jpg","cid":1001,
                        "pages":[{"cid":1001,"page":1},{"cid":2002,"page":2},{"cid":3003,"page":3}]}}
                """.trimIndent()
                assertEquals(
                        "测试歌曲 \"A\"",
                        VideoImporter.extractJsonString(sampleView, "title"),
                )
                assertEquals(
                        "http://i1.hdslb.com/a.jpg",
                        VideoImporter.extractJsonString(sampleView, "pic"),
                )
                assertEquals(1001L, VideoImporter.extractBiliCid(sampleView, 1))
                assertEquals(3003L, VideoImporter.extractBiliCid(sampleView, 3))

                val samplePlay = """
                        {"code":0,"data":{"dash":{"audio":[
                          {"id":30216,"bandwidth":44000,"baseUrl":"https://cdn.bilivideo.cn/low.m4s","backupUrl":["https://b1.bilivideo.cn/low.m4s"]},
                          {"id":30232,"bandwidth":103000,"baseUrl":"https://cdn.bilivideo.cn/mid.m4s","backupUrl":["https://b1.bilivideo.cn/mid.m4s"]},
                          {"id":30280,"bandwidth":204000,"baseUrl":"https://cdn.bilivideo.cn/hi.m4s","backupUrl":[]}
                        ]}}}
                """.trimIndent()
                val streams = VideoImporter.parseBiliDashAudioStreams(samplePlay)
                assertEquals(3, streams.size)
                assertEquals(
                        30232,
                        VideoImporter.pickBestBiliStream(streams, 128)?.id,
                )
                assertEquals(
                        30280,
                        VideoImporter.pickBestBiliStream(streams, 192)?.id,
                )
                assertEquals(
                        2,
                        VideoImporter.pickBestBiliStream(streams, 128)?.urls?.size,
                )
        }

        @Test
        fun monetTextTokensStayTintedAndHighContrast() {
                // 绿色主题：深色底应生成明亮浅绿字符，浅色底应生成深沉暗绿字符
                val green = RgbColor(56, 106, 32)
                val darkPal = MonetEngine.computePalette(
                        LumiSettings(darkMode = true, seedColor = green),
                )
                val lightPal = MonetEngine.computePalette(
                        LumiSettings(darkMode = false, seedColor = green),
                )
                assertTrue(
                        MonetEngine.contrastRatio(
                                darkPal.onSurfaceVariant,
                                darkPal.surfaceContainer,
                        ) >= 7.0,
                )
                assertTrue(
                        MonetEngine.contrastRatio(
                                lightPal.onSurfaceVariant,
                                lightPal.surfaceContainer,
                        ) >= 7.0,
                )
                // 绿色种子下，字符色绿色通道应高于红/蓝通道（保持同色系着色感）
                assertTrue(darkPal.onSurfaceVariant.green > darkPal.onSurfaceVariant.red)
                assertTrue(darkPal.onSurfaceVariant.green > darkPal.onSurfaceVariant.blue)
                assertTrue(lightPal.onSurfaceVariant.green > lightPal.onSurfaceVariant.red)
                assertTrue(lightPal.onSurfaceVariant.green > lightPal.onSurfaceVariant.blue)
        }

        @Test
        fun multiPlatformUrlAndIdExtractionWorksAndRejectsSsrf() {
                val dyShare = "1.23 复制打开抖音，看看【示例作者】示例标题 " +
                        "https://v.douyin.com/AbCdEf12345/ EhB:/"
                assertEquals(
                        "https://v.douyin.com/AbCdEf12345/",
                        VideoImporter.extractSupportedUrl(dyShare),
                )
                assertEquals(
                        "7000000000000000001",
                        VideoImporter.parseDouyinVideoId(
                                "https://www.douyin.com/video/7000000000000000001?foo=1",
                        ),
                )
                assertEquals(
                        "3xSamplePhoto01",
                        VideoImporter.parseKuaishouPhotoId(
                                "https://www.kuaishou.com/short-video/3xSamplePhoto01",
                        ),
                )
                assertEquals(
                        "3xSamplePhoto01",
                        VideoImporter.parseKuaishouPhotoId(
                                "https://m.gifshow.com/fw/photo/3xSamplePhoto01",
                        ),
                )
                assertEquals(
                        "https://youtu.be/dQw4w9WgXcQ?si=sampleToken",
                        VideoImporter.extractSupportedUrl(
                                "check https://youtu.be/dQw4w9WgXcQ?si=sampleToken",
                        ),
                )
                assertEquals(
                        "https://www.tiktok.com/@exampleuser/video/7000000000000000002",
                        VideoImporter.extractSupportedUrl(
                                "https://www.tiktok.com/@exampleuser/video/7000000000000000002",
                        ),
                )
                assertNull(
                        VideoImporter.extractSupportedUrl(
                                "https://bilibili.com:x@127.0.0.1/video/BV1234567890",
                        ),
                )
                assertEquals(
                        "https://aisubtitle.hdslb.com/bfs/subtitle/abc.json",
                        VideoImporter.extractFirstBiliSubUrl(
                                """{"data":{"subtitle":{"subtitles":[{"lan":"zh-CN","subtitle_url":"//aisubtitle.hdslb.com/bfs/subtitle/abc.json"}]}}}""",
                        ),
                )
        }

        @Test
        fun hiResPcmConversionAndSampleRateGuardPreventAudioCorruption() {
                assertTrue(isSupportedAacSampleRate(44100))
                assertTrue(isSupportedAacSampleRate(48000))
                assertFalse(isSupportedAacSampleRate(88200))
                assertFalse(isSupportedAacSampleRate(96000))
                assertFalse(isSupportedAacSampleRate(192000))

                val pcm24 = byteArrayOf(0x12, 0x34, 0x56, 0x00, 0x00, 0x80.toByte())
                val out24 = convertPcmTo16Bit(pcm24, AudioFormat.ENCODING_PCM_24BIT_PACKED)
                assertNotNull(out24)
                assertEquals(4, out24!!.size)
                assertEquals(0x34.toByte(), out24[0])
                assertEquals(0x56.toByte(), out24[1])
                assertEquals(0x00.toByte(), out24[2])
                assertEquals(0x80.toByte(), out24[3])

                val pcm32 = byteArrayOf(0x01, 0x02, 0x7F, 0x7F)
                val out32 = convertPcmTo16Bit(pcm32, AudioFormat.ENCODING_PCM_32BIT)
                assertNotNull(out32)
                assertEquals(2, out32!!.size)
                assertEquals(0x7F.toByte(), out32[0])
                assertEquals(0x7F.toByte(), out32[1])

                val fBuf = java.nio.ByteBuffer.allocate(8)
                        .order(java.nio.ByteOrder.LITTLE_ENDIAN)
                        .putFloat(1.0f)
                        .putFloat(Float.NaN)
                        .array()
                val outF = convertPcmTo16Bit(fBuf, AudioFormat.ENCODING_PCM_FLOAT)
                assertNotNull(outF)
                val sBuf = java.nio.ByteBuffer.wrap(outF!!)
                        .order(java.nio.ByteOrder.LITTLE_ENDIAN)
                assertEquals(32767.toShort(), sBuf.getShort(0))
                assertEquals(0.toShort(), sBuf.getShort(2))

                assertNull(convertPcmTo16Bit(byteArrayOf(0, 0), 9999))
        }

        @Test
        fun youtubeNestedCaptionTracksBracketMatchingWorks() {
                val html = """{"captions":{"captionTracks":[{"baseUrl":"https://www.youtube.com/api/timedtext?v=abc","name":{"runs":[{"text":"English"}]},"languageCode":"en"}]}}"""
                val idx = html.indexOf("\"captionTracks\"")
                val start = html.indexOf('[', idx)
                val end = VideoImporter.findMatchingBracket(html, start, '[', ']')
                assertTrue(end > start)
                val slice = html.substring(start, end + 1)
                assertTrue(slice.contains("\"languageCode\":\"en\""))
                assertTrue(slice.endsWith("]"))
        }

        @Test
        fun publicHostGuardBlocksTrailingDotLoopbackAndPrivateIps() {
                assertFalse(SafeFileOps.isPublicHost("localhost"))
                assertFalse(SafeFileOps.isPublicHost("localhost."))
                assertFalse(SafeFileOps.isPublicHost("printer.local."))
                assertFalse(SafeFileOps.isPublicHost("api.internal"))
                assertFalse(SafeFileOps.isPublicHost("127.0.0.1"))
                assertFalse(SafeFileOps.isPublicHost("10.0.0.1"))
                assertFalse(SafeFileOps.isPublicHost("100.64.0.1"))
                assertFalse(SafeFileOps.isPublicHost("169.254.169.254"))
                assertFalse(SafeFileOps.isPublicHost("::1"))
                assertFalse(SafeFileOps.isPublicHost("::ffff:127.0.0.1"))
        }

        @Test
        fun upNextQueuePrioritizesPlayNextAndEnqueue() {
                val nav = QueueNavigator(Random(42))
                val items = listOf(
                        TrackItem("/a.m4a", "A", 10L),
                        TrackItem("/b.m4a", "B", 10L),
                        TrackItem("/c.m4a", "C", 10L),
                )
                nav.updateTracks(items)
                nav.setPlayMode(PlayMode.LOOP)
                nav.onTrackSelected("/a.m4a")
                assertTrue(nav.enqueue("/c.m4a"))
                assertTrue(nav.playNext("/b.m4a"))
                assertEquals(listOf("/b.m4a", "/c.m4a"), nav.upNextSnapshot())
                assertEquals("/b.m4a", nav.nextTrack(naturalEnd = false)?.path)
                assertEquals(listOf("/c.m4a"), nav.upNextSnapshot())
                nav.removeUpNext(0)
                assertTrue(nav.upNextSnapshot().isEmpty())
                nav.enqueue("/c.m4a")
                nav.clearUpNext()
                assertTrue(nav.upNextSnapshot().isEmpty())
        }

        @Test
        fun bilingualLyricsAndOffsetParsingWork() {
                val lrc = """
                        [offset:500]
                        [00:10.00]Hello World
                        [00:10.01]你好世界
                        [00:20.00]Second Line // 第二行译文
                """.trimIndent()
                assertEquals(500, LyricsManager.parseOffsetMs(lrc))
                val parsed = LyricsManager.parseLrcText(lrc)
                assertEquals(2, parsed.size)
                assertEquals(9_500L, parsed[0].timeMs)
                assertEquals("Hello World", parsed[0].text)
                assertEquals("你好世界", parsed[0].trans)
                assertEquals(19_500L, parsed[1].timeMs)
                assertEquals("Second Line", parsed[1].text)
                assertEquals("第二行译文", parsed[1].trans)
        }

        @Test
        fun batchUrlExtractTagsReplayGainVersionAndLanGuardWork() {
                val urls = VideoImporter.extractAllSupportedUrls(
                        "看 https://www.bilibili.com/video/BV1owU9znEsr 和 https://youtu.be/55moNn0leAU 以及重复 https://www.bilibili.com/video/BV1owU9znEsr",
                )
                assertEquals(2, urls.size)

                assertEquals(1.0f, AudioFxEngine.dbToLinear(0f), 0.001f)
                assertTrue(AudioFxEngine.dbToLinear(-6f) in 0.49f..0.51f)
                assertEquals(
                        "鸣潮,纯音乐,燃向",
                        TrackMetaStore.normalizeTags("#鸣潮，纯音乐、 燃向, 鸣潮"),
                )

                assertTrue(BackupAndUpdateManager.isVersionNewer("v1.5.0", "v1.4.0"))
                assertFalse(BackupAndUpdateManager.isVersionNewer("v1.4.0", "v1.4.0"))
                assertFalse(BackupAndUpdateManager.isVersionNewer("v1.3.2", "v1.4.0"))

                assertTrue(LanSyncManager.isPrivateLanIpv4("192.168.1.25"))
                assertTrue(LanSyncManager.isPrivateLanIpv4("10.0.0.2"))
                assertTrue(LanSyncManager.isPrivateLanIpv4("172.16.5.9"))
                assertFalse(LanSyncManager.isPrivateLanIpv4("8.8.8.8"))
                assertFalse(LanSyncManager.isPrivateLanIpv4("172.32.0.1"))
        }

        @Test
        fun biliStreamOrderingDeprioritizesPcdnAndValidatesMediaHeader() {
                val playJson = """
                        {"data":{"dash":{"audio":[
                          {"id":30280,"bandwidth":173000,
                           "baseUrl":"https://xy1x2x3x4xy.mcdn.bilivideo.cn:8082/a.m4s",
                           "backupUrl":["https://cn-gddg-cm-01-02.bilivideo.com/a.m4s"]},
                          {"id":30216,"bandwidth":65000,
                           "baseUrl":"https://upos-sz-estgoss.bilivideo.com/b.m4s"}
                        ]}}}
                """.trimIndent()
                val streams = VideoImporter.parseBiliDashAudioStreams(playJson)
                assertEquals(2, streams.size)
                val ordered = VideoImporter.orderBiliStreams(streams, 128)
                assertEquals(30280, ordered.first().id)
                assertEquals(
                        "https://cn-gddg-cm-01-02.bilivideo.com/a.m4s",
                        ordered.first().urls.first(),
                )
                assertEquals(
                        "https://xy1x2x3x4xy.mcdn.bilivideo.cn:8082/a.m4s",
                        ordered.first().urls.last(),
                )

                val tmpDir = java.io.File.createTempFile("lumi_media_", "").apply {
                        delete()
                        mkdirs()
                }
                try {
                        val html302 = java.io.File(tmpDir, "302.m4s")
                        html302.writeText(
                                "<html><head><title>302 Found</title></head></html>".repeat(40),
                        )
                        assertFalse(VideoImporter.isValidMediaFile(html302))

                        val tiny = java.io.File(tmpDir, "tiny.m4s")
                        tiny.writeBytes(byteArrayOf(0, 0, 0, 24, 'f'.code.toByte(), 't'.code.toByte(), 'y'.code.toByte(), 'p'.code.toByte(), 0, 0, 0, 0))
                        assertFalse(VideoImporter.isValidMediaFile(tiny))

                        val good = java.io.File(tmpDir, "good.m4s")
                        val buf = ByteArray(2048)
                        buf[3] = 0x20
                        "ftypiso5".toByteArray().copyInto(buf, 4)
                        good.writeBytes(buf)
                        assertTrue(VideoImporter.isValidMediaFile(good))
                } finally {
                        tmpDir.deleteRecursively()
                }
        }

        @Test
        fun updateMetadataSecuritySha256NotesAndExtWhitelistWork() {
                val goodSha = "CB75E50D869DEC1E35D6BFCA8061FEAA921BF30BD40A776268732D612CDB4284"
                assertTrue(BackupAndUpdateManager.isValidSha256Hex(goodSha))
                assertTrue(BackupAndUpdateManager.constantTimeHexEq(goodSha, goodSha.lowercase()))
                assertFalse(BackupAndUpdateManager.constantTimeHexEq(goodSha, goodSha.dropLast(1) + "0"))
                assertFalse(BackupAndUpdateManager.isValidSha256Hex("short"))
                assertFalse(BackupAndUpdateManager.isValidSha256Hex("Z".repeat(64)))

                val md = "## 新特性\n- **封面裁剪**：支持拖动与缩放\n---\n### 修复\n* 修复 `302` 问题"
                val formatted = BackupAndUpdateManager.formatMarkdownNotes(md)
                assertTrue(formatted.contains("▌ 新特性"))
                assertTrue(formatted.contains("• 封面裁剪：支持拖动与缩放"))
                assertTrue(formatted.contains("▌ 修复"))
                assertFalse(formatted.contains("**"))
                assertFalse(formatted.contains("`"))

                assertTrue(SafeFileOps.isAllowedImageExt("cover.JPG"))
                assertTrue(SafeFileOps.isAllowedImageExt("a.webp"))
                assertFalse(SafeFileOps.isAllowedImageExt("evil.exe"))
                assertFalse(SafeFileOps.isAllowedImageExt("script.sh"))
                assertTrue(SafeFileOps.isAllowedLrcExt("song.lrc"))
                assertFalse(SafeFileOps.isAllowedLrcExt("song.sh"))

                val goodRes = dev.lumigtk.app.data.UpdateCheckResult(
                        ok = true,
                        hasUpdate = true,
                        currentVersion = "v1.4.3",
                        latestVersion = "v1.4.4",
                        summary = "ok",
                        assetName = "LumiGTK-v1.4.4-android-arm64-v8a.apk",
                        assetUrl = "https://lumigtk.mikutrive.us.ci/downloads/LumiGTK-v1.4.4-android-arm64-v8a.apk",
                        assetSha256 = goodSha,
                )
                assertTrue(goodRes.canAutoUpdate)
                val badHostRes = goodRes.copy(
                        assetUrl = "https://evil.example.com/downloads/LumiGTK-v1.4.4-android-arm64-v8a.apk",
                )
                assertFalse(badHostRes.canAutoUpdate)
                val noShaRes = goodRes.copy(assetSha256 = "")
                assertFalse(noShaRes.canAutoUpdate)
        }

        @Test
        fun elrcWordLevelParsingAndLineProgressWorkAccurately() {
                val elrc = """
                        [00:10.00]<00:10.00>星<00:10.50>光<00:11.00>坠<00:11.50>落
                        [00:14.00]普通歌词行
                """.trimIndent()
                val lines = LyricsManager.parseLrcText(elrc)
                assertEquals(2, lines.size)
                assertEquals("星光坠落", lines[0].text)
                assertEquals(4, lines[0].words.size)
                assertEquals(10_000L, lines[0].words[0].timeMs)
                assertEquals(0, lines[0].words[0].charPos)
                assertEquals(11_500L, lines[0].words[3].timeMs)
                assertEquals(3, lines[0].words[3].charPos)

                // 逐字卡拉 OK 进度应在 [0, 1] 内单调递增
                val p0 = LyricsManager.lineProgress(lines, 0, 10_000L)
                val pMid = LyricsManager.lineProgress(lines, 0, 10_750L)
                val pEnd = LyricsManager.lineProgress(lines, 0, 13_900L)
                assertTrue(p0 in 0f..0.1f)
                assertTrue(pMid > p0 && pMid < pEnd)
                assertTrue(pEnd in 0.9f..1.0f)

                // 普通行均匀线性插值
                assertEquals(0.5f, LyricsManager.lineProgress(lines, 1, 16_000L), 0.1f)
        }

        @Test
        fun eqPresetsAndSmartFiltersHaveValidBounds() {
                assertEquals(6, EqPresets.labels.size)
                assertEquals(6, EqPresets.bands.size)
                for (b in EqPresets.bands) {
                        assertEquals(5, b.size)
                        for (db in b) {
                                assertTrue(db in -12..12)
                        }
                }
                assertEquals(5, SmartPlaylistFilter.entries.size)
                assertEquals(SmartPlaylistFilter.ALL, SmartPlaylistFilter.entries.first())
        }
}
