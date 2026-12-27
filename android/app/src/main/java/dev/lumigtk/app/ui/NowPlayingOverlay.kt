/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import android.graphics.Bitmap
import android.os.SystemClock
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.automirrored.rounded.PlaylistPlay
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.Favorite
import androidx.compose.material.icons.rounded.FavoriteBorder
import androidx.compose.material.icons.rounded.Lyrics
import androidx.compose.material.icons.rounded.Pause
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.Repeat
import androidx.compose.material.icons.rounded.RepeatOne
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material.icons.rounded.Shuffle
import androidx.compose.material.icons.rounded.SkipNext
import androidx.compose.material.icons.rounded.SkipPrevious
import androidx.compose.material.icons.rounded.Speed
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.Icon
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.nestedscroll.NestedScrollConnection
import androidx.compose.ui.input.nestedscroll.NestedScrollSource
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import coil.compose.AsyncImage
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.model.LyricLine
import dev.lumigtk.app.model.PlayMode
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.player.LumiUiState
import dev.lumigtk.app.theme.MonetEngine
import dev.lumigtk.app.theme.MonetPalette
import java.io.File
import kotlin.math.abs

/**
 * 全屏沉浸播放页（自底向上丝滑展开/收起，与 Windows v1.3.0 视觉与交互 1:1 一致）：
 * - 封面柔焦氛围背景 + 独立封面 Monet 取色（严格隔离，绝不影响曲库/首页配色）；
 * - 彻底取消歌词区与底栏多余外框模版，令柔焦背景完整通透呈现；
 * - 中央大圆形封面（点击直接更换封面）+ M3 动态极坐标波浪进度环（可拖拽 seek）；
 * - 居中平滑滚动同步歌词（纯音乐无歌词时自动让位并居中大封面）；
 * - 内置倍速胶囊弹窗、心形收藏、歌词操作菜单、播放控制。
 */
@Composable
fun NowPlayingOverlay(
        visible: Boolean,
        state: LumiUiState,
        basePal: MonetPalette,
        onClose: () -> Unit,
        onOpenSettings: () -> Unit,
        onChangeCover: (TrackItem) -> Unit,
        onToggleFavorite: (TrackItem) -> Unit,
        onTogglePlay: () -> Unit,
        onPrev: () -> Unit,
        onNext: () -> Unit,
        onSeekMute: (Boolean) -> Unit,
        onSeekTo: (Long) -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
        onSpeedChange: (Float) -> Unit,
        onToggleLyrics: () -> Unit,
        onImportLyrics: (TrackItem) -> Unit,
        onFetchOnlineLyrics: (TrackItem) -> Unit,
        onClearLyrics: (TrackItem) -> Unit,
        onShiftLyricsOffset: (Int) -> Unit,
        onSetAbA: () -> Unit,
        onSetAbB: () -> Unit,
        onTrimAb: () -> Unit,
        onExportLyricsPoster: (MonetPalette) -> Unit,
        onOpenLyricsEditor: () -> Unit,
) {
        val npPal = remember(
                state.settings.darkMode,
                state.settings.coverDynamicColor,
                state.nowPlayingSeedColor,
                basePal,
        ) {
                val seed = state.nowPlayingSeedColor
                if (state.settings.coverDynamicColor && seed != null) {
                        MonetEngine.computePalette(
                                state.settings.copy(seedColor = seed),
                        )
                } else {
                        basePal
                }
        }

        AnimatedVisibility(
                visible = visible,
                enter = slideInVertically(
                        animationSpec = tween(
                                durationMillis = 300,
                                easing = FastOutSlowInEasing,
                        ),
                        initialOffsetY = { it },
                ) + fadeIn(tween(220)),
                exit = slideOutVertically(
                        animationSpec = tween(
                                durationMillis = 260,
                                easing = FastOutSlowInEasing,
                        ),
                        targetOffsetY = { it },
                ) + fadeOut(tween(180)),
        ) {
                NowPlayingBody(
                        state = state,
                        pal = npPal,
                        onClose = onClose,
                        onOpenSettings = onOpenSettings,
                        onChangeCover = onChangeCover,
                        onToggleFavorite = onToggleFavorite,
                        onTogglePlay = onTogglePlay,
                        onPrev = onPrev,
                        onNext = onNext,
                        onSeekMute = onSeekMute,
                        onSeekTo = onSeekTo,
                        onPlayModeChange = onPlayModeChange,
                        onSpeedChange = onSpeedChange,
                        onToggleLyrics = onToggleLyrics,
                        onImportLyrics = onImportLyrics,
                        onFetchOnlineLyrics = onFetchOnlineLyrics,
                        onClearLyrics = onClearLyrics,
                        onShiftLyricsOffset = onShiftLyricsOffset,
                        onSetAbA = onSetAbA,
                        onSetAbB = onSetAbB,
                        onTrimAb = onTrimAb,
                        onExportLyricsPoster = { onExportLyricsPoster(npPal) },
                        onOpenLyricsEditor = onOpenLyricsEditor,
                )
        }
}

@Composable
private fun NowPlayingBody(
        state: LumiUiState,
        pal: MonetPalette,
        onClose: () -> Unit,
        onOpenSettings: () -> Unit,
        onChangeCover: (TrackItem) -> Unit,
        onToggleFavorite: (TrackItem) -> Unit,
        onTogglePlay: () -> Unit,
        onPrev: () -> Unit,
        onNext: () -> Unit,
        onSeekMute: (Boolean) -> Unit,
        onSeekTo: (Long) -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
        onSpeedChange: (Float) -> Unit,
        onToggleLyrics: () -> Unit,
        onImportLyrics: (TrackItem) -> Unit,
        onFetchOnlineLyrics: (TrackItem) -> Unit,
        onClearLyrics: (TrackItem) -> Unit,
        onShiftLyricsOffset: (Int) -> Unit,
        onSetAbA: () -> Unit,
        onSetAbB: () -> Unit,
        onTrimAb: () -> Unit,
        onExportLyricsPoster: () -> Unit,
        onOpenLyricsEditor: () -> Unit,
) {
        val curTrack = state.tracks.firstOrNull {
                it.path == state.currentTrackPath
        }
        val fname = curTrack?.let { File(it.path).name }.orEmpty()
        val coverPath = state.trackCovers[fname].orEmpty()
        val isFav = fname.isNotEmpty() && fname in state.favorites
        var dragPreviewFrac by remember { mutableFloatStateOf(-1f) }
        val dur = state.durationMs
        val pos = if (dragPreviewFrac >= 0f && dur > 0L) {
                (dragPreviewFrac * dur).toLong()
        } else {
                state.positionMs
        }
        val frac = if (dur > 0L) {
                (pos.toFloat() / dur.toFloat()).coerceIn(0f, 1f)
        } else {
                0f
        }
        val hasLyrics = state.currentLyrics.isNotEmpty() &&
                state.showLyricsInNowPlaying
        val canSeek = curTrack != null && dur > 0L

        LaunchedEffect(state.currentTrackPath) {
                dragPreviewFrac = -1f
                onSeekMute(false)
        }
        DisposableEffect(Unit) {
                onDispose { onSeekMute(false) }
        }

        Box(modifier = Modifier.fillMaxSize()) {
                // 底层氛围背景 + 独立兄弟层触摸屏障：
                // 仅吸收落到空白区域的触摸以彻底阻断穿透到下方曲库/首页 ⋮ 菜单，
                // 绝不作为祖先节点干扰上层波浪进度条、极坐标波浪环与歌词滑动手势。
                Box(
                        modifier = Modifier
                                .fillMaxSize()
                                .background(pal.surface)
                                .pointerInput(Unit) {
                                        awaitPointerEventScope {
                                                while (true) {
                                                        awaitPointerEvent().changes
                                                                .forEach { it.consume() }
                                                }
                                        }
                                },
                ) {
                        NowPlayingBackdrop(
                                blurBitmap = state.nowPlayingBlurBitmap,
                                wallpaperPath = state.settings.wallpaperPath,
                                useCoverBlur = state.settings.nowPlayingBlurBg,
                                darkMode = state.settings.darkMode,
                                pal = pal,
                        )
                }

                Column(
                        modifier = Modifier
                                .fillMaxSize()
                                .statusBarsPadding()
                                .navigationBarsPadding()
                                .padding(horizontal = 20.dp, vertical = 10.dp),
                        horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                        NowPlayingTopBar(
                                title = curTrack?.title ?: "未播放",
                                pal = pal,
                                onClose = onClose,
                        )
                        Spacer(Modifier.height(8.dp))

                        // 主舞台：有歌词时上圆盘 + 下居中通透歌词，纯音乐时居中大圆盘
                        if (hasLyrics) {
                                PolarWavyCoverRing(
                                        coverPath = coverPath,
                                        fraction = frac,
                                        isPlaying = state.isPlaying,
                                        enabled = canSeek,
                                        wavyEnabled = state.settings.wavyRingEnabled,
                                        vinylSpin = state.settings.coverVinylSpin,
                                        pal = pal,
                                        ringSize = 216.dp,
                                        audioReactive = state.settings.audioReactive,
                                        energy = state.currentEnergy,
                                        onCoverClick = {
                                                curTrack?.let(onChangeCover)
                                        },
                                        onRingDragStart = { onSeekMute(true) },
                                        onRingDragFraction = {
                                                dragPreviewFrac = it
                                        },
                                        onRingSeekCommit = { f ->
                                                dragPreviewFrac = -1f
                                                if (dur > 0L) {
                                                        onSeekTo((f * dur).toLong())
                                                }
                                                onSeekMute(false)
                                        },
                                        onRingDragCancel = {
                                                dragPreviewFrac = -1f
                                                onSeekMute(false)
                                        },
                                )
                                Spacer(Modifier.height(14.dp))
                                CenteredLyricsView(
                                        lines = state.currentLyrics,
                                        positionMs = pos,
                                        pal = pal,
                                        onSeekTo = onSeekTo,
                                        modifier = Modifier
                                                .weight(1f)
                                                .fillMaxWidth(),
                                )
                        } else {
                                Box(
                                        contentAlignment = Alignment.Center,
                                        modifier = Modifier
                                                .weight(1f)
                                                .fillMaxWidth(),
                                ) {
                                        PolarWavyCoverRing(
                                                coverPath = coverPath,
                                                fraction = frac,
                                                isPlaying = state.isPlaying,
                                                enabled = canSeek,
                                                wavyEnabled = state.settings.wavyRingEnabled,
                                                vinylSpin = state.settings.coverVinylSpin,
                                                pal = pal,
                                                ringSize = 276.dp,
                                                audioReactive = state.settings.audioReactive,
                                                energy = state.currentEnergy,
                                                onCoverClick = {
                                                        curTrack?.let(onChangeCover)
                                                },
                                                onRingDragStart = {
                                                        onSeekMute(true)
                                                },
                                                onRingDragFraction = {
                                                        dragPreviewFrac = it
                                                },
                                                onRingSeekCommit = { f ->
                                                        dragPreviewFrac = -1f
                                                        if (dur > 0L) {
                                                                onSeekTo(
                                                                        (f * dur).toLong(),
                                                                )
                                                        }
                                                        onSeekMute(false)
                                                },
                                                onRingDragCancel = {
                                                        dragPreviewFrac = -1f
                                                        onSeekMute(false)
                                                },
                                        )
                                }
                        }

                        Spacer(Modifier.height(10.dp))

                        // 无框通透底部控制区（左：模式/倍速/歌词胶囊，右：收藏/设置，下：波浪进度条与居中播放键）
                        NowPlayingBottomDeck(
                                hasTrack = curTrack != null,
                                isFav = isFav,
                                hasLyrics = state.currentLyrics.isNotEmpty(),
                                showLyrics = state.showLyricsInNowPlaying,
                                fetchingLyrics = state.fetchingLyrics,
                                lyricOffsetMs = state.currentLyricOffsetMs,
                                speed = state.settings.playbackSpeed,
                                frac = frac,
                                posMs = pos,
                                durMs = dur,
                                waveformBars = remember(state.waveformBars) {
                                        if (state.waveformBars.isNotEmpty()) {
                                                state.waveformBars.toFloatArray()
                                        } else {
                                                null
                                        }
                                },
                                abAMs = state.abAMs,
                                abBMs = state.abBMs,
                                isPlaying = state.isPlaying,
                                audioReactive = state.settings.audioReactive,
                                energy = state.currentEnergy,
                                playMode = state.settings.playMode,
                                pal = pal,
                                onToggleFavorite = {
                                        curTrack?.let(onToggleFavorite)
                                },
                                onOpenSettings = onOpenSettings,
                                onSpeedChange = onSpeedChange,
                                onToggleLyrics = onToggleLyrics,
                                onImportLyrics = {
                                        curTrack?.let(onImportLyrics)
                                },
                                onFetchOnlineLyrics = {
                                        curTrack?.let(onFetchOnlineLyrics)
                                },
                                onClearLyrics = {
                                        curTrack?.let(onClearLyrics)
                                },
                                onShiftLyricsOffset = onShiftLyricsOffset,
                                onSetAbA = onSetAbA,
                                onSetAbB = onSetAbB,
                                onTrimAb = onTrimAb,
                                onExportLyricsPoster = onExportLyricsPoster,
                                onOpenLyricsEditor = onOpenLyricsEditor,
                                onSeekMute = onSeekMute,
                                onDragFraction = { dragPreviewFrac = it },
                                onSeekCommit = { f ->
                                        dragPreviewFrac = -1f
                                        if (dur > 0L) {
                                                onSeekTo((f * dur).toLong())
                                        }
                                        onSeekMute(false)
                                },
                                onSeekCancel = {
                                        dragPreviewFrac = -1f
                                        onSeekMute(false)
                                },
                                onPrev = onPrev,
                                onTogglePlay = onTogglePlay,
                                onNext = onNext,
                                onPlayModeChange = onPlayModeChange,
                        )
                }
        }
}

@Composable
private fun NowPlayingBackdrop(
        blurBitmap: Bitmap?,
        wallpaperPath: String,
        useCoverBlur: Boolean,
        darkMode: Boolean,
        pal: MonetPalette,
) {
        val imageBmp = remember(blurBitmap) { blurBitmap?.asImageBitmap() }
        val wpFile = remember(wallpaperPath) {
                wallpaperPath.takeIf { it.isNotEmpty() }
                        ?.let(::File)
        }
        if (useCoverBlur && imageBmp != null) {
                Image(
                        bitmap = imageBmp,
                        contentDescription = null,
                        contentScale = ContentScale.Crop,
                        modifier = Modifier.fillMaxSize(),
                )
        } else if (wpFile != null) {
                AsyncImage(
                        model = wpFile,
                        contentDescription = null,
                        contentScale = ContentScale.Crop,
                        modifier = Modifier.fillMaxSize(),
                )
        }
        // 柔和压暗/提亮渐变遮罩，确保居中无框文字与控件始终清晰可读
        val topTint = if (darkMode) {
                pal.surface.copy(alpha = 0.50f)
        } else {
                pal.surface.copy(alpha = 0.62f)
        }
        val botTint = if (darkMode) {
                pal.surface.copy(alpha = 0.72f)
        } else {
                pal.surface.copy(alpha = 0.80f)
        }
        Box(
                modifier = Modifier
                        .fillMaxSize()
                        .background(Brush.verticalGradient(listOf(topTint, botTint))),
        )
}

@Composable
private fun NowPlayingTopBar(
        title: String,
        pal: MonetPalette,
        onClose: () -> Unit,
) {
        Box(
                modifier = Modifier
                        .fillMaxWidth()
                        .height(40.dp),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier
                                .align(Alignment.CenterStart)
                                .clip(CircleShape)
                                .clickable(onClick = onClose)
                                .padding(horizontal = 8.dp, vertical = 8.dp),
                ) {
                        Icon(
                                imageVector = Icons.AutoMirrored.Rounded.ArrowBack,
                                contentDescription = "返回",
                                tint = pal.onSurface,
                                modifier = Modifier.size(22.dp),
                        )
                        Text(
                                text = "返回",
                                color = pal.onSurface,
                                fontSize = 15.sp,
                                fontWeight = FontWeight.Medium,
                        )
                }
                Text(
                        text = title,
                        color = pal.onSurface,
                        fontSize = 16.sp,
                        fontWeight = FontWeight.SemiBold,
                        textAlign = TextAlign.Center,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier
                                .align(Alignment.Center)
                                .fillMaxWidth()
                                .padding(horizontal = 84.dp),
                )
        }
}

@Composable
private fun CenteredLyricsView(
        lines: List<LyricLine>,
        positionMs: Long,
        pal: MonetPalette,
        onSeekTo: (Long) -> Unit,
        modifier: Modifier = Modifier,
) {
        val activeIdx = remember(lines, positionMs) {
                LyricsManager.activeIndex(lines, positionMs)
        }
        val listState = rememberLazyListState()
        var manualUntilMs by remember(lines) { mutableLongStateOf(0L) }
        var resumeTick by remember(lines) { mutableIntStateOf(0) }
        val scrollGuard = remember(lines) {
                object : NestedScrollConnection {
                        override fun onPreScroll(
                                available: Offset,
                                source: NestedScrollSource,
                        ): Offset {
                                if (source == NestedScrollSource.UserInput &&
                                        available.y != 0f
                                ) {
                                        manualUntilMs = SystemClock.elapsedRealtime() + 4000L
                                }
                                return Offset.Zero
                        }
                }
        }

        LaunchedEffect(manualUntilMs) {
                val waitMs = manualUntilMs - SystemClock.elapsedRealtime()
                if (waitMs > 0L) {
                        kotlinx.coroutines.delay(waitMs + 40L)
                        resumeTick++
                }
        }

        LaunchedEffect(activeIdx, resumeTick) {
                if (activeIdx >= 0 && activeIdx < lines.size &&
                        SystemClock.elapsedRealtime() >= manualUntilMs
                ) {
                        val target = (activeIdx - 2).coerceAtLeast(0)
                        listState.animateScrollToItem(target)
                }
        }

        // 无外框模版，歌词直接居中悬浮在柔焦背景上，点击任意行可快速跳转
        LazyColumn(
                state = listState,
                contentPadding = PaddingValues(vertical = 28.dp, horizontal = 8.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
                modifier = modifier.nestedScroll(scrollGuard),
        ) {
                itemsIndexed(lines) { idx, line ->
                        val active = idx == activeIdx
                        Column(
                                horizontalAlignment = Alignment.CenterHorizontally,
                                modifier = Modifier
                                        .fillMaxWidth()
                                        .clip(RoundedCornerShape(10.dp))
                                        .clickable { onSeekTo(line.timeMs) }
                                        .padding(vertical = 3.dp, horizontal = 8.dp),
                        ) {
                                if (active && line.words.isNotEmpty() && line.text.isNotEmpty()) {
                                        val prog = LyricsManager.lineProgress(lines, idx, positionMs)
                                        val split = (prog * line.text.length).toInt()
                                                .coerceIn(0, line.text.length)
                                        val annotated = buildAnnotatedString {
                                                withStyle(SpanStyle(color = pal.primary)) {
                                                        append(line.text.substring(0, split))
                                                }
                                                withStyle(
                                                        SpanStyle(
                                                                color = pal.primary.copy(alpha = 0.45f),
                                                        ),
                                                ) {
                                                        append(line.text.substring(split))
                                                }
                                        }
                                        Text(
                                                text = annotated,
                                                fontSize = 18.sp,
                                                fontWeight = FontWeight.Bold,
                                                textAlign = TextAlign.Center,
                                                lineHeight = 26.sp,
                                        )
                                } else {
                                        Text(
                                                text = line.text,
                                                color = if (active) {
                                                        pal.primary
                                                } else {
                                                        pal.onSurface.copy(alpha = 0.66f)
                                                },
                                                fontSize = if (active) 18.sp else 15.sp,
                                                fontWeight = if (active) {
                                                        FontWeight.Bold
                                                } else {
                                                        FontWeight.Normal
                                                },
                                                textAlign = TextAlign.Center,
                                                lineHeight = if (active) 26.sp else 22.sp,
                                        )
                                }
                                if (line.trans.isNotEmpty()) {
                                        Text(
                                                text = line.trans,
                                                color = if (active) {
                                                        pal.primary.copy(alpha = 0.86f)
                                                } else {
                                                        pal.onSurface.copy(alpha = 0.48f)
                                                },
                                                fontSize = if (active) 14.sp else 12.sp,
                                                fontWeight = FontWeight.Normal,
                                                textAlign = TextAlign.Center,
                                                lineHeight = if (active) 20.sp else 17.sp,
                                                modifier = Modifier.padding(top = 2.dp),
                                        )
                                }
                        }
                }
        }
}

@Composable
private fun NowPlayingBottomDeck(
        hasTrack: Boolean,
        isFav: Boolean,
        hasLyrics: Boolean,
        showLyrics: Boolean,
        fetchingLyrics: Boolean,
        lyricOffsetMs: Int,
        speed: Float,
        frac: Float,
        posMs: Long,
        durMs: Long,
        waveformBars: FloatArray?,
        abAMs: Long,
        abBMs: Long,
        isPlaying: Boolean,
        audioReactive: Boolean,
        energy: Float,
        playMode: PlayMode,
        pal: MonetPalette,
        onToggleFavorite: () -> Unit,
        onOpenSettings: () -> Unit,
        onSpeedChange: (Float) -> Unit,
        onToggleLyrics: () -> Unit,
        onImportLyrics: () -> Unit,
        onFetchOnlineLyrics: () -> Unit,
        onClearLyrics: () -> Unit,
        onShiftLyricsOffset: (Int) -> Unit,
        onSetAbA: () -> Unit,
        onSetAbB: () -> Unit,
        onTrimAb: () -> Unit,
        onExportLyricsPoster: () -> Unit,
        onOpenLyricsEditor: () -> Unit,
        onSeekMute: (Boolean) -> Unit,
        onDragFraction: (Float) -> Unit,
        onSeekCommit: (Float) -> Unit,
        onSeekCancel: () -> Unit,
        onPrev: () -> Unit,
        onTogglePlay: () -> Unit,
        onNext: () -> Unit,
        onPlayModeChange: (PlayMode) -> Unit,
) {
        Column(
                verticalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier
                        .fillMaxWidth()
                        .padding(bottom = 8.dp),
        ) {
                // 选项栏：左对齐紧凑胶囊（模式 / 倍速 / 歌词），右对齐圆形图标（收藏 / 设置）
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth(),
                ) {
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                                modifier = Modifier
                                        .weight(1f)
                                        .horizontalScroll(rememberScrollState()),
                        ) {
                                NowPlayingModePill(
                                        current = playMode,
                                        pal = pal,
                                        onSelect = onPlayModeChange,
                                )
                                SpeedPillPopup(
                                        currentSpeed = speed,
                                        pal = pal,
                                        onSelect = onSpeedChange,
                                )
                                LyricsActionPopup(
                                        hasTrack = hasTrack,
                                        hasLyrics = hasLyrics,
                                        showLyrics = showLyrics,
                                        fetchingLyrics = fetchingLyrics,
                                        lyricOffsetMs = lyricOffsetMs,
                                        pal = pal,
                                        onToggleLyrics = onToggleLyrics,
                                        onImportLyrics = onImportLyrics,
                                        onFetchOnlineLyrics = onFetchOnlineLyrics,
                                        onClearLyrics = onClearLyrics,
                                        onShiftLyricsOffset = onShiftLyricsOffset,
                                )
                        }
                        Spacer(Modifier.width(8.dp))
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                                Surface(
                                        onClick = onToggleFavorite,
                                        enabled = hasTrack,
                                        shape = CircleShape,
                                        color = pal.surfaceContainer.copy(alpha = 0.45f),
                                        modifier = Modifier.size(34.dp),
                                ) {
                                        Box(contentAlignment = Alignment.Center) {
                                                Icon(
                                                        imageVector = if (isFav) {
                                                                Icons.Rounded.Favorite
                                                        } else {
                                                                Icons.Rounded.FavoriteBorder
                                                        },
                                                        contentDescription = "收藏",
                                                        tint = if (isFav) {
                                                                pal.primary
                                                        } else {
                                                                pal.onSurface
                                                        },
                                                        modifier = Modifier.size(18.dp),
                                                )
                                        }
                                }
                                Surface(
                                        onClick = onOpenSettings,
                                        shape = CircleShape,
                                        color = pal.surfaceContainer.copy(alpha = 0.45f),
                                        contentColor = pal.onSurface,
                                        modifier = Modifier.size(34.dp),
                                ) {
                                        Box(contentAlignment = Alignment.Center) {
                                                Icon(
                                                        imageVector = Icons.Rounded.Settings,
                                                        contentDescription = "设置",
                                                        modifier = Modifier.size(18.dp),
                                                )
                                        }
                                }
                        }
                }

                val hasAbA = abAMs >= 0L
                val hasAbB = hasAbA && abBMs > abAMs
                val abAFrac = if (hasAbA && durMs > 0L) (abAMs.toFloat() / durMs.toFloat()) else -1f
                val abBFrac = if (hasAbB && durMs > 0L) (abBMs.toFloat() / durMs.toFloat()) else -1f

                WavyScrubber(
                        fraction = frac,
                        isPlaying = isPlaying,
                        enabled = hasTrack && durMs > 0L,
                        activeColor = pal.primary,
                        inactiveColor = pal.onSurface.copy(alpha = 0.24f),
                        waveformBars = waveformBars,
                        abAFraction = abAFrac,
                        abBFraction = abBFrac,
                        abAccentColor = pal.tertiary,
                        audioReactive = audioReactive,
                        energy = energy,
                        onDragStart = { onSeekMute(true) },
                        onDragFraction = onDragFraction,
                        onSeekCommit = onSeekCommit,
                        onSeekCancel = onSeekCancel,
                )

                // v1.5.0 快捷工具胶囊行：设A / 设B / 裁剪AB / 歌词海报 / 编辑歌词
                if (hasTrack) {
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                                modifier = Modifier
                                        .fillMaxWidth()
                                        .horizontalScroll(rememberScrollState()),
                        ) {
                                val aLbl = if (hasAbA) "A ${formatMmSsText(abAMs)}" else "设 A 点"
                                val bLbl = if (hasAbB) "B ${formatMmSsText(abBMs)}" else "设 B 点"
                                CompactUtilityPill(aLbl, hasAbA, pal, onSetAbA)
                                CompactUtilityPill(bLbl, hasAbB, pal, onSetAbB)
                                CompactUtilityPill("裁剪 AB", hasAbB, pal, onTrimAb, enabled = hasAbB)
                                CompactUtilityPill("歌词海报", false, pal, onExportLyricsPoster)
                                CompactUtilityPill("编辑歌词", false, pal, onOpenLyricsEditor)
                        }
                }

                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth(),
                ) {
                        Text(
                                text = formatMmSsText(posMs),
                                color = pal.onSurfaceVariant,
                                fontSize = 12.sp,
                                fontFamily = FontFamily.Monospace,
                        )
                        Text(
                                text = formatMmSsText(durMs),
                                color = pal.onSurfaceVariant,
                                fontSize = 12.sp,
                                fontFamily = FontFamily.Monospace,
                        )
                }

                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(
                                22.dp,
                                Alignment.CenterHorizontally,
                        ),
                        modifier = Modifier
                                .fillMaxWidth()
                                .padding(top = 4.dp),
                ) {
                        Surface(
                                onClick = onPrev,
                                shape = CircleShape,
                                color = pal.secondaryContainer.copy(alpha = 0.85f),
                                contentColor = pal.onSecondaryContainer,
                                modifier = Modifier.size(48.dp),
                        ) {
                                Box(contentAlignment = Alignment.Center) {
                                        Icon(
                                                Icons.Rounded.SkipPrevious,
                                                contentDescription = "上一首",
                                                modifier = Modifier.size(25.dp),
                                        )
                                }
                        }
                        Surface(
                                onClick = onTogglePlay,
                                shape = CircleShape,
                                color = pal.primary,
                                contentColor = pal.onPrimary,
                                modifier = Modifier.size(60.dp),
                        ) {
                                Box(contentAlignment = Alignment.Center) {
                                        Icon(
                                                imageVector = if (isPlaying) {
                                                        Icons.Rounded.Pause
                                                } else {
                                                        Icons.Rounded.PlayArrow
                                                },
                                                contentDescription = "播放暂停",
                                                modifier = Modifier.size(30.dp),
                                        )
                                }
                        }
                        Surface(
                                onClick = onNext,
                                shape = CircleShape,
                                color = pal.secondaryContainer.copy(alpha = 0.85f),
                                contentColor = pal.onSecondaryContainer,
                                modifier = Modifier.size(48.dp),
                        ) {
                                Box(contentAlignment = Alignment.Center) {
                                        Icon(
                                                Icons.Rounded.SkipNext,
                                                contentDescription = "下一首",
                                                modifier = Modifier.size(25.dp),
                                        )
                                }
                        }
                }
        }
}

@Composable
private fun CompactUtilityPill(
        label: String,
        active: Boolean,
        pal: MonetPalette,
        onClick: () -> Unit,
        enabled: Boolean = true,
) {
        Surface(
                onClick = onClick,
                enabled = enabled,
                shape = CircleShape,
                color = if (active) {
                        pal.secondaryContainer.copy(alpha = 0.88f)
                } else {
                        pal.surfaceContainer.copy(alpha = 0.52f)
                },
                contentColor = if (active) pal.onSecondaryContainer else pal.onSurface,
                border = BorderStroke(
                        1.dp,
                        if (active) pal.primary else pal.outlineVariant.copy(alpha = 0.5f),
                ),
        ) {
                Text(
                        text = label,
                        fontSize = 11.sp,
                        fontWeight = if (active) FontWeight.SemiBold else FontWeight.Medium,
                        maxLines = 1,
                        softWrap = false,
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
                )
        }
}

@Composable
private fun SpeedPillPopup(
        currentSpeed: Float,
        pal: MonetPalette,
        onSelect: (Float) -> Unit,
) {
        var expanded by remember { mutableStateOf(false) }
        val speeds = listOf(0.75f, 1.0f, 1.25f, 1.5f, 2.0f)
        Box {
                Surface(
                        onClick = { expanded = !expanded },
                        shape = CircleShape,
                        color = pal.surfaceContainer.copy(alpha = 0.55f),
                        contentColor = pal.onSurface,
                        border = BorderStroke(
                                1.dp,
                                pal.outlineVariant.copy(alpha = 0.55f),
                        ),
                ) {
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(4.dp),
                                modifier = Modifier.padding(
                                        horizontal = 9.dp,
                                        vertical = 6.dp,
                                ),
                        ) {
                                Icon(
                                        Icons.Rounded.Speed,
                                        contentDescription = null,
                                        modifier = Modifier.size(14.dp),
                                )
                                Text(
                                        text = "${currentSpeed}x",
                                        fontSize = 12.sp,
                                        fontWeight = FontWeight.Medium,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                }
                DropdownMenu(
                        expanded = expanded,
                        onDismissRequest = { expanded = false },
                        shape = RoundedCornerShape(16.dp),
                        containerColor = pal.menuBg,
                ) {
                        speeds.forEach { sp ->
                                val active = abs(currentSpeed - sp) < 0.02f
                                PopupMenuPillItem(
                                        label = "倍速 ${sp}x",
                                        active = active,
                                        pal = pal,
                                        onClick = {
                                                onSelect(sp)
                                                expanded = false
                                        },
                                )
                        }
                }
        }
}

@Composable
private fun LyricsActionPopup(
        hasTrack: Boolean,
        hasLyrics: Boolean,
        showLyrics: Boolean,
        fetchingLyrics: Boolean,
        lyricOffsetMs: Int,
        pal: MonetPalette,
        onToggleLyrics: () -> Unit,
        onImportLyrics: () -> Unit,
        onFetchOnlineLyrics: () -> Unit,
        onClearLyrics: () -> Unit,
        onShiftLyricsOffset: (Int) -> Unit,
) {
        var expanded by remember { mutableStateOf(false) }
        val label = when {
                fetchingLyrics -> "匹配中…"
                hasLyrics && showLyrics -> "歌词"
                hasLyrics -> "显歌词"
                else -> "歌词"
        }
        Box {
                Surface(
                        onClick = { expanded = !expanded },
                        enabled = hasTrack,
                        shape = CircleShape,
                        color = if (hasLyrics && showLyrics) {
                                pal.secondaryContainer.copy(alpha = 0.85f)
                        } else {
                                pal.surfaceContainer.copy(alpha = 0.55f)
                        },
                        contentColor = if (hasLyrics && showLyrics) {
                                pal.onSecondaryContainer
                        } else {
                                pal.onSurface
                        },
                        border = BorderStroke(
                                1.dp,
                                pal.outlineVariant.copy(alpha = 0.55f),
                        ),
                ) {
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(4.dp),
                                modifier = Modifier.padding(
                                        horizontal = 9.dp,
                                        vertical = 6.dp,
                                ),
                        ) {
                                Icon(
                                        Icons.Rounded.Lyrics,
                                        contentDescription = null,
                                        modifier = Modifier.size(14.dp),
                                )
                                Text(
                                        text = label,
                                        fontSize = 12.sp,
                                        fontWeight = FontWeight.Medium,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                }
                DropdownMenu(
                        expanded = expanded,
                        onDismissRequest = { expanded = false },
                        shape = RoundedCornerShape(16.dp),
                        containerColor = pal.menuBg,
                ) {
                        if (hasLyrics) {
                                PopupMenuPillItem(
                                        label = if (showLyrics) "隐藏歌词" else "显示歌词",
                                        active = false,
                                        pal = pal,
                                        onClick = {
                                                onToggleLyrics()
                                                expanded = false
                                        },
                                )
                        }
                        PopupMenuPillItem(
                                label = "导入歌词 (.lrc)",
                                active = false,
                                pal = pal,
                                onClick = {
                                        onImportLyrics()
                                        expanded = false
                                },
                        )
                        PopupMenuPillItem(
                                label = "匹配/翻译双语歌词",
                                active = false,
                                pal = pal,
                                onClick = {
                                        onFetchOnlineLyrics()
                                        expanded = false
                                },
                        )
                        if (hasLyrics) {
                                PopupMenuPillItem(
                                        label = "歌词提前 0.5s (+0.5s)",
                                        active = false,
                                        pal = pal,
                                        onClick = {
                                                onShiftLyricsOffset(500)
                                        },
                                )
                                PopupMenuPillItem(
                                        label = "歌词延后 0.5s (-0.5s)",
                                        active = false,
                                        pal = pal,
                                        onClick = {
                                                onShiftLyricsOffset(-500)
                                        },
                                )
                                if (lyricOffsetMs != 0) {
                                        val offSec = lyricOffsetMs / 1000.0
                                        PopupMenuPillItem(
                                                label = "重置歌词偏移 (当前 %+.1fs)".format(offSec),
                                                active = true,
                                                pal = pal,
                                                onClick = {
                                                        onShiftLyricsOffset(0)
                                                        expanded = false
                                                },
                                        )
                                }
                                PopupMenuPillItem(
                                        label = "清除托管歌词",
                                        active = false,
                                        pal = pal,
                                        onClick = {
                                                onClearLyrics()
                                                expanded = false
                                        },
                                )
                        }
                }
        }
}

@Composable
private fun NowPlayingModePill(
        current: PlayMode,
        pal: MonetPalette,
        onSelect: (PlayMode) -> Unit,
) {
        var expanded by remember { mutableStateOf(false) }
        val icon: ImageVector = when (current) {
                PlayMode.SEQUENTIAL -> Icons.AutoMirrored.Rounded.PlaylistPlay
                PlayMode.LOOP -> Icons.Rounded.Repeat
                PlayMode.REPEAT_ONE -> Icons.Rounded.RepeatOne
                PlayMode.SHUFFLE -> Icons.Rounded.Shuffle
        }
        Box {
                Surface(
                        onClick = { expanded = !expanded },
                        shape = CircleShape,
                        color = pal.surfaceContainer.copy(alpha = 0.55f),
                        contentColor = pal.onSurface,
                        border = BorderStroke(
                                1.dp,
                                pal.outlineVariant.copy(alpha = 0.55f),
                        ),
                ) {
                        Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(4.dp),
                                modifier = Modifier.padding(
                                        horizontal = 9.dp,
                                        vertical = 6.dp,
                                ),
                        ) {
                                Icon(
                                        icon,
                                        contentDescription = null,
                                        modifier = Modifier.size(14.dp),
                                )
                                Text(
                                        text = current.label,
                                        fontSize = 12.sp,
                                        fontWeight = FontWeight.Medium,
                                        maxLines = 1,
                                        softWrap = false,
                                )
                        }
                }
                DropdownMenu(
                        expanded = expanded,
                        onDismissRequest = { expanded = false },
                        shape = RoundedCornerShape(16.dp),
                        containerColor = pal.menuBg,
                ) {
                        PlayMode.entries.forEach { m ->
                                PopupMenuPillItem(
                                        label = m.label,
                                        active = m == current,
                                        pal = pal,
                                        onClick = {
                                                onSelect(m)
                                                expanded = false
                                        },
                                )
                        }
                }
        }
}

@Composable
private fun PopupMenuPillItem(
        label: String,
        active: Boolean,
        pal: MonetPalette,
        onClick: () -> Unit,
) {
        Surface(
                onClick = onClick,
                shape = CircleShape,
                color = if (active) pal.secondaryContainer else Color.Transparent,
                contentColor = if (active) pal.onSecondaryContainer else pal.onSurface,
                modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 8.dp, vertical = 2.dp),
        ) {
                Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.padding(
                                horizontal = 14.dp,
                                vertical = 9.dp,
                        ),
                ) {
                        Text(
                                text = label,
                                fontSize = 14.sp,
                                fontWeight = if (active) {
                                        FontWeight.SemiBold
                                } else {
                                        FontWeight.Normal
                                },
                        )
                        if (active) {
                                Spacer(Modifier.width(8.dp))
                                Icon(
                                        Icons.Rounded.Check,
                                        contentDescription = null,
                                        modifier = Modifier.size(16.dp),
                                )
                        }
                }
        }
}

private fun formatMmSsText(ms: Long): String {
        val totalSec = (ms / 1000L).coerceAtLeast(0L)
        return "%02d:%02d".format(totalSec / 60L, totalSec % 60L)
}
