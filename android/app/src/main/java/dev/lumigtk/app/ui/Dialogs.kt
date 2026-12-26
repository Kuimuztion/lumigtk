/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.PlaylistAdd
import androidx.compose.material.icons.automirrored.rounded.QueueMusic
import androidx.compose.material.icons.rounded.AudioFile
import androidx.compose.material.icons.rounded.AutoAwesome
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.ContentCut
import androidx.compose.material.icons.rounded.ContentPaste
import androidx.compose.material.icons.rounded.DeleteOutline
import androidx.compose.material.icons.rounded.Edit
import androidx.compose.material.icons.rounded.Favorite
import androidx.compose.material.icons.rounded.FavoriteBorder
import androidx.compose.material.icons.rounded.Image
import androidx.compose.material.icons.rounded.Lyrics
import androidx.compose.material.icons.rounded.MusicNote
import androidx.compose.material.icons.rounded.QueuePlayNext
import androidx.compose.material.icons.rounded.RemoveCircleOutline
import androidx.compose.material.icons.rounded.Restore
import androidx.compose.material.icons.rounded.Search
import androidx.compose.material.icons.rounded.Share
import androidx.compose.material.icons.rounded.Tag
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CheckboxDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.ui.text.font.FontFamily
import dev.lumigtk.app.data.LanSyncServerState
import dev.lumigtk.app.data.ListeningStatsSummary
import dev.lumigtk.app.data.UpdateCheckResult
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import coil.compose.AsyncImage
import dev.lumigtk.app.model.HomeCardKind
import dev.lumigtk.app.model.PlaylistItem
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.theme.MonetPalette
import java.io.File

/**
 * 解析时间裁剪输入（支持 mm:ss 或纯秒数，留空返回 -1.0）。
 */
internal fun parseTrimSeconds(raw: String): Double {
        val text = raw.trim()
        if (text.isEmpty()) {
                return -1.0
        }
        val parts = text.split(':')
        return when (parts.size) {
                1 -> parts[0].toDoubleOrNull()?.takeIf { it >= 0.0 } ?: -1.0
                2 -> {
                        val m = parts[0].toDoubleOrNull() ?: return -1.0
                        val s = parts[1].toDoubleOrNull() ?: return -1.0
                        if (m >= 0.0 && s >= 0.0) m * 60.0 + s else -1.0
                }
                3 -> {
                        val h = parts[0].toDoubleOrNull() ?: return -1.0
                        val m = parts[1].toDoubleOrNull() ?: return -1.0
                        val s = parts[2].toDoubleOrNull() ?: return -1.0
                        if (h >= 0.0 && m >= 0.0 && s >= 0.0) {
                                h * 3600.0 + m * 60.0 + s
                        } else {
                                -1.0
                        }
                }
                else -> -1.0
        }
}

/**
 * M3 手动链接导入对话框（支持可选起止时间裁剪 + 自动抓取封面与字幕）。
 */
@Composable
fun ImportLinkDialog(
        initialText: String,
        pal: MonetPalette,
        onReadClipboard: () -> String,
        onConfirmUrl: (String, Double, Double) -> Unit,
        onPickLocalAudio: () -> Unit,
        onDismiss: () -> Unit,
) {
        var input by remember { mutableStateOf(initialText) }
        var startStr by remember { mutableStateOf("") }
        var endStr by remember { mutableStateOf("") }
        var trimError by remember { mutableStateOf("") }

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = {
                        Text(text = "导入音乐", fontWeight = FontWeight.SemiBold)
                },
                text = {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                                Text(
                                        text = "支持单条或多条 B 站（多 P 自动展开）、抖音、快手、YouTube、TikTok 视频链接（自动抓取封面与可选字幕）。",
                                        fontSize = 13.sp,
                                )
                                OutlinedTextField(
                                        value = input,
                                        onValueChange = { input = it },
                                        placeholder = { Text("粘贴视频链接或分享口令") },
                                        singleLine = false,
                                        maxLines = 3,
                                        shape = RoundedCornerShape(14.dp),
                                        colors = dialogFieldColors(pal),
                                        modifier = Modifier.fillMaxWidth(),
                                )
                                Text(
                                        text = "裁剪区间（选填，留空导入完整音频，如 00:00 至 02:00）",
                                        fontSize = 11.sp,
                                        color = pal.onSurfaceVariant,
                                )
                                Row(
                                        modifier = Modifier.fillMaxWidth(),
                                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                                ) {
                                        OutlinedTextField(
                                                value = startStr,
                                                onValueChange = {
                                                        startStr = it
                                                        trimError = ""
                                                },
                                                placeholder = { Text("开始 00:00") },
                                                singleLine = true,
                                                shape = RoundedCornerShape(12.dp),
                                                colors = dialogFieldColors(pal),
                                                modifier = Modifier.weight(1f),
                                        )
                                        OutlinedTextField(
                                                value = endStr,
                                                onValueChange = {
                                                        endStr = it
                                                        trimError = ""
                                                },
                                                placeholder = { Text("结束 02:00") },
                                                singleLine = true,
                                                shape = RoundedCornerShape(12.dp),
                                                colors = dialogFieldColors(pal),
                                                modifier = Modifier.weight(1f),
                                        )
                                }
                                if (trimError.isNotEmpty()) {
                                        Text(
                                                text = trimError,
                                                fontSize = 12.sp,
                                                color = pal.error,
                                        )
                                }
                                ImportActionRow(
                                        pal = pal,
                                        onPaste = {
                                                val clip = onReadClipboard()
                                                if (clip.isNotBlank()) {
                                                        input = clip
                                                }
                                        },
                                        onPickLocal = {
                                                onDismiss()
                                                onPickLocalAudio()
                                        },
                                )
                        }
                },
                dismissButton = { DialogCancelButton(pal, onDismiss) },
                confirmButton = {
                        DialogPrimaryButton(
                                label = "开始导入",
                                bg = pal.primary,
                                fg = pal.onPrimary,
                                onClick = {
                                        val sTrim = startStr.trim()
                                        val eTrim = endStr.trim()
                                        val st = parseTrimSeconds(sTrim)
                                        val en = parseTrimSeconds(eTrim)
                                        if (sTrim.isNotEmpty() && st < 0.0) {
                                                trimError = "开始时间格式无效（示例 00:30 或 30）"
                                                return@DialogPrimaryButton
                                        }
                                        if (eTrim.isNotEmpty() && en < 0.0) {
                                                trimError = "结束时间格式无效（示例 02:00 或 120）"
                                                return@DialogPrimaryButton
                                        }
                                        if (en >= 0.0 &&
                                                en <= st.coerceAtLeast(0.0)
                                        ) {
                                                trimError = "结束时间必须大于开始时间"
                                                return@DialogPrimaryButton
                                        }
                                        onConfirmUrl(input, st, en)
                                },
                        )
                },
        )
}

@Composable
private fun ImportActionRow(
        pal: MonetPalette,
        onPaste: () -> Unit,
        onPickLocal: () -> Unit,
) {
        val tonalColors = ButtonDefaults.filledTonalButtonColors(
                containerColor = pal.secondaryContainer,
                contentColor = pal.onSecondaryContainer,
        )
        val outColors = ButtonDefaults.outlinedButtonColors(
                contentColor = pal.onSurface,
        )
        Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
                FilledTonalButton(
                        onClick = onPaste,
                        shape = CircleShape,
                        colors = tonalColors,
                        modifier = Modifier.weight(1f),
                ) {
                        Icon(
                                Icons.Rounded.ContentPaste,
                                contentDescription = null,
                                modifier = Modifier.size(16.dp),
                        )
                        Spacer(Modifier.width(4.dp))
                        Text("粘贴", fontSize = 13.sp)
                }
                OutlinedButton(
                        onClick = onPickLocal,
                        shape = CircleShape,
                        border = BorderStroke(1.dp, pal.outlineVariant),
                        colors = outColors,
                        modifier = Modifier.weight(1f),
                ) {
                        Icon(
                                Icons.Rounded.AudioFile,
                                contentDescription = null,
                                modifier = Modifier.size(16.dp),
                        )
                        Spacer(Modifier.width(4.dp))
                        Text("本地音频", fontSize = 13.sp)
                }
        }
}

/**
 * 通用名称输入对话框（用于重命名曲目、新建歌单、重命名歌单）。
 */
@Composable
fun NameInputDialog(
        title: String,
        initialValue: String,
        placeholder: String,
        confirmLabel: String,
        pal: MonetPalette,
        onConfirm: (String) -> Unit,
        onDismiss: () -> Unit,
) {
        var value by remember(initialValue) { mutableStateOf(initialValue) }

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                shape = RoundedCornerShape(24.dp),
                title = { Text(text = title, fontWeight = FontWeight.SemiBold) },
                text = {
                        OutlinedTextField(
                                value = value,
                                onValueChange = { value = it },
                                placeholder = { Text(placeholder) },
                                singleLine = true,
                                shape = RoundedCornerShape(14.dp),
                                colors = dialogFieldColors(pal),
                                modifier = Modifier.fillMaxWidth(),
                        )
                },
                dismissButton = { DialogCancelButton(pal, onDismiss) },
                confirmButton = {
                        DialogPrimaryButton(
                                label = confirmLabel,
                                bg = pal.primary,
                                fg = pal.onPrimary,
                                onClick = { onConfirm(value) },
                        )
                },
        )
}

/**
 * 通用删除确认对话框（曲目 / 歌单共用）。
 */
@Composable
fun ConfirmDeleteDialog(
        title: String,
        message: String,
        pal: MonetPalette,
        onConfirm: () -> Unit,
        onDismiss: () -> Unit,
) {
        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = { Text(text = title, fontWeight = FontWeight.SemiBold) },
                text = { Text(message) },
                dismissButton = { DialogCancelButton(pal, onDismiss) },
                confirmButton = {
                        DialogPrimaryButton(
                                label = "删除",
                                bg = pal.error,
                                fg = pal.onError,
                                onClick = onConfirm,
                        )
                },
        )
}

/**
 * 曲目完整操作底部菜单（与 Windows 右键/三点菜单功能 1:1 一致）。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TrackActionSheet(
        track: TrackItem,
        isFavorite: Boolean,
        inPlaylistName: String?,
        currentTags: String,
        pal: MonetPalette,
        onPlayNext: () -> Unit,
        onEnqueue: () -> Unit,
        onAddToPlaylist: () -> Unit,
        onToggleFavorite: () -> Unit,
        onEditTags: () -> Unit,
        onTrimAudio: () -> Unit,
        onChangeCover: () -> Unit,
        onRestoreCover: () -> Unit,
        onImportLyrics: () -> Unit,
        onFetchOnlineLyrics: () -> Unit,
        onRemoveFromPlaylist: (() -> Unit)?,
        onRename: () -> Unit,
        onShare: () -> Unit,
        onDelete: () -> Unit,
        onDismiss: () -> Unit,
) {
        ModalBottomSheet(
                onDismissRequest = onDismiss,
                dragHandle = { SilentSheetDragHandle(pal) },
                containerColor = pal.surfaceHigh,
                contentColor = pal.onSurface,
                shape = RoundedCornerShape(topStart = 28.dp, topEnd = 28.dp),
        ) {
                Column(
                        modifier = Modifier
                                .fillMaxWidth()
                                .verticalScroll(rememberScrollState())
                                .padding(horizontal = 16.dp)
                                .navigationBarsPadding()
                                .padding(bottom = 20.dp),
                        verticalArrangement = Arrangement.spacedBy(2.dp),
                ) {
                        Text(
                                text = track.title,
                                fontSize = 16.sp,
                                fontWeight = FontWeight.SemiBold,
                                maxLines = 2,
                                overflow = TextOverflow.Ellipsis,
                                color = pal.onSurface,
                                modifier = Modifier.padding(
                                        horizontal = 12.dp,
                                        vertical = 8.dp,
                                ),
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.QueuePlayNext,
                                label = "下一首播放",
                                tint = pal.primary,
                                onClick = {
                                        onDismiss()
                                        onPlayNext()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.AutoMirrored.Rounded.QueueMusic,
                                label = "加入待播队列",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onEnqueue()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.AutoMirrored.Rounded.PlaylistAdd,
                                label = "添加到歌单",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onAddToPlaylist()
                                },
                        )
                        if (onRemoveFromPlaylist != null && inPlaylistName != null) {
                                ActionSheetRow(
                                        icon = Icons.Rounded.RemoveCircleOutline,
                                        label = "从“$inPlaylistName”移除",
                                        tint = pal.primary,
                                        onClick = {
                                                onDismiss()
                                                onRemoveFromPlaylist()
                                        },
                                )
                        }
                        ActionSheetRow(
                                icon = if (isFavorite) {
                                        Icons.Rounded.Favorite
                                } else {
                                        Icons.Rounded.FavoriteBorder
                                },
                                label = if (isFavorite) "取消收藏" else "添加到收藏",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onToggleFavorite()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Tag,
                                label = if (currentTags.isNotEmpty()) {
                                        "编辑标签 (#$currentTags)"
                                } else {
                                        "编辑标签 (#标签)"
                                },
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onEditTags()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.ContentCut,
                                label = "无损裁剪片头 / 片尾",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onTrimAudio()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Image,
                                label = "更换封面",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onChangeCover()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Restore,
                                label = "恢复默认封面",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onRestoreCover()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Lyrics,
                                label = "导入歌词 (.lrc)",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onImportLyrics()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.AutoAwesome,
                                label = "尝试匹配在线歌词",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onFetchOnlineLyrics()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Edit,
                                label = "重命名曲目",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onRename()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Share,
                                label = "导出 / 分享音频文件",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onShare()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.DeleteOutline,
                                label = "删除曲目",
                                tint = pal.error,
                                onClick = {
                                        onDismiss()
                                        onDelete()
                                },
                        )
                }
        }
}

/**
 * 歌单右侧三点菜单（重命名 / 更换封面 / 删除歌单）。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PlaylistActionSheet(
        playlist: PlaylistItem,
        pal: MonetPalette,
        onRename: () -> Unit,
        onChangeCover: () -> Unit,
        onDelete: () -> Unit,
        onDismiss: () -> Unit,
) {
        ModalBottomSheet(
                onDismissRequest = onDismiss,
                dragHandle = { SilentSheetDragHandle(pal) },
                containerColor = pal.surfaceHigh,
                contentColor = pal.onSurface,
                shape = RoundedCornerShape(topStart = 28.dp, topEnd = 28.dp),
        ) {
                Column(
                        modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 16.dp)
                                .navigationBarsPadding()
                                .padding(bottom = 20.dp),
                        verticalArrangement = Arrangement.spacedBy(2.dp),
                ) {
                        Text(
                                text = playlist.name,
                                fontSize = 16.sp,
                                fontWeight = FontWeight.SemiBold,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                                modifier = Modifier.padding(
                                        horizontal = 12.dp,
                                        vertical = 8.dp,
                                ),
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Edit,
                                label = "重命名歌单",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onRename()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Image,
                                label = "更换封面",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onChangeCover()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.DeleteOutline,
                                label = "删除歌单",
                                tint = pal.error,
                                onClick = {
                                        onDismiss()
                                        onDelete()
                                },
                        )
                }
        }
}

/**
 * 首页三大封面入口卡片菜单（更换入口封面 / 恢复默认封面）。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun HomeCardActionSheet(
        kind: HomeCardKind,
        pal: MonetPalette,
        onChangeCover: () -> Unit,
        onRestoreCover: () -> Unit,
        onDismiss: () -> Unit,
) {
        ModalBottomSheet(
                onDismissRequest = onDismiss,
                dragHandle = { SilentSheetDragHandle(pal) },
                containerColor = pal.surfaceHigh,
                contentColor = pal.onSurface,
                shape = RoundedCornerShape(topStart = 28.dp, topEnd = 28.dp),
        ) {
                Column(
                        modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 16.dp)
                                .navigationBarsPadding()
                                .padding(bottom = 20.dp),
                        verticalArrangement = Arrangement.spacedBy(2.dp),
                ) {
                        Text(
                                text = "${kind.label} 封面设置",
                                fontSize = 16.sp,
                                fontWeight = FontWeight.SemiBold,
                                modifier = Modifier.padding(
                                        horizontal = 12.dp,
                                        vertical = 8.dp,
                                ),
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Image,
                                label = "更换入口封面",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onChangeCover()
                                },
                        )
                        ActionSheetRow(
                                icon = Icons.Rounded.Restore,
                                label = "恢复默认封面",
                                tint = pal.onSurface,
                                onClick = {
                                        onDismiss()
                                        onRestoreCover()
                                },
                        )
                }
        }
}

/**
 * “添加到歌单”选择弹窗（支持直接选择现有歌单或新建歌单）。
 */
@Composable
fun PickPlaylistDialog(
        track: TrackItem,
        playlists: List<PlaylistItem>,
        pal: MonetPalette,
        onSelectPlaylist: (PlaylistItem) -> Unit,
        onCreateNew: () -> Unit,
        onDismiss: () -> Unit,
) {
        val fname = File(track.path).name
        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                shape = RoundedCornerShape(24.dp),
                title = {
                        Text("添加到歌单", fontWeight = FontWeight.SemiBold)
                },
                text = {
                        if (playlists.isEmpty()) {
                                Text(
                                        text = "暂无歌单，先创建一个新歌单吧。",
                                        color = pal.onSurfaceVariant,
                                        fontSize = 14.sp,
                                )
                        } else {
                                LazyColumn(
                                        modifier = Modifier.heightIn(max = 300.dp),
                                        verticalArrangement = Arrangement.spacedBy(4.dp),
                                ) {
                                        items(playlists, key = { it.id }) { pl ->
                                                val exists = fname in pl.trackNames
                                                Row(
                                                        verticalAlignment = Alignment.CenterVertically,
                                                        horizontalArrangement = Arrangement.SpaceBetween,
                                                        modifier = Modifier
                                                                .fillMaxWidth()
                                                                .clip(CircleShape)
                                                                .clickable {
                                                                        onSelectPlaylist(pl)
                                                                        onDismiss()
                                                                }
                                                                .padding(
                                                                        horizontal = 12.dp,
                                                                        vertical = 10.dp,
                                                                ),
                                                ) {
                                                        Column(modifier = Modifier.weight(1f)) {
                                                                Text(
                                                                        text = pl.name,
                                                                        color = pal.onSurface,
                                                                        fontSize = 14.sp,
                                                                        fontWeight = FontWeight.Medium,
                                                                        maxLines = 1,
                                                                        overflow = TextOverflow.Ellipsis,
                                                                )
                                                                Text(
                                                                        text = "${pl.trackNames.size} 首曲目",
                                                                        color = pal.onSurfaceVariant,
                                                                        fontSize = 12.sp,
                                                                )
                                                        }
                                                        if (exists) {
                                                                Icon(
                                                                        Icons.Rounded.Check,
                                                                        contentDescription = null,
                                                                        tint = pal.primary,
                                                                        modifier = Modifier.size(18.dp),
                                                                )
                                                        }
                                                }
                                        }
                                }
                        }
                },
                dismissButton = {
                        TextButton(
                                onClick = {
                                        onDismiss()
                                        onCreateNew()
                                },
                                shape = CircleShape,
                        ) {
                                Text("+ 新建歌单", color = pal.primary)
                        }
                },
                confirmButton = { DialogCancelButton(pal, onDismiss) },
        )
}

/**
 * 歌单详情页内“+ 添加歌曲”多选搜索弹窗（带每曲圆形封面头像，无需切页折返）。
 */
@Composable
fun AddTracksToPlaylistDialog(
        playlist: PlaylistItem,
        allTracks: List<TrackItem>,
        trackCovers: Map<String, String>,
        pal: MonetPalette,
        onConfirm: (List<String>) -> Unit,
        onDismiss: () -> Unit,
) {
        var query by remember { mutableStateOf("") }
        val existingSet = remember(playlist) { playlist.trackNames.toSet() }
        val selected = remember { mutableStateListOf<String>() }
        val filtered = remember(allTracks, query, existingSet) {
                val q = query.trim().lowercase()
                allTracks.filter { t ->
                        val fn = File(t.path).name
                        fn !in existingSet &&
                                (q.isEmpty() || t.title.lowercase().contains(q))
                }
        }

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                shape = RoundedCornerShape(24.dp),
                title = {
                        Text(
                                text = "添加歌曲到“${playlist.name}”",
                                fontWeight = FontWeight.SemiBold,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                        )
                },
                text = {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                                OutlinedTextField(
                                        value = query,
                                        onValueChange = { query = it },
                                        placeholder = { Text("搜索曲库歌曲…") },
                                        leadingIcon = {
                                                Icon(
                                                        Icons.Rounded.Search,
                                                        contentDescription = null,
                                                        modifier = Modifier.size(18.dp),
                                                )
                                        },
                                        singleLine = true,
                                        shape = CircleShape,
                                        colors = dialogFieldColors(pal),
                                        modifier = Modifier.fillMaxWidth(),
                                )
                                if (filtered.isEmpty()) {
                                        Text(
                                                text = "没有可添加的新歌曲",
                                                color = pal.onSurfaceVariant,
                                                fontSize = 13.sp,
                                                modifier = Modifier.padding(8.dp),
                                        )
                                } else {
                                        LazyColumn(
                                                modifier = Modifier.heightIn(max = 320.dp),
                                                verticalArrangement = Arrangement.spacedBy(4.dp),
                                        ) {
                                                items(filtered, key = { it.path }) { trk ->
                                                        val fn = File(trk.path).name
                                                        val checked = fn in selected
                                                        val cp = trackCovers[fn].orEmpty()
                                                        Row(
                                                                verticalAlignment = Alignment.CenterVertically,
                                                                horizontalArrangement = Arrangement.spacedBy(10.dp),
                                                                modifier = Modifier
                                                                        .fillMaxWidth()
                                                                        .clip(CircleShape)
                                                                        .clickable {
                                                                                if (checked) {
                                                                                        selected.remove(fn)
                                                                                } else {
                                                                                        selected.add(fn)
                                                                                }
                                                                        }
                                                                        .padding(
                                                                                horizontal = 6.dp,
                                                                                vertical = 4.dp,
                                                                        ),
                                                        ) {
                                                                Checkbox(
                                                                        checked = checked,
                                                                        onCheckedChange = {
                                                                                if (checked) {
                                                                                        selected.remove(fn)
                                                                                } else {
                                                                                        selected.add(fn)
                                                                                }
                                                                        },
                                                                        colors = CheckboxDefaults.colors(
                                                                                checkedColor = pal.primary,
                                                                                checkmarkColor = pal.onPrimary,
                                                                        ),
                                                                )
                                                                Box(
                                                                        contentAlignment = Alignment.Center,
                                                                        modifier = Modifier
                                                                                .size(34.dp)
                                                                                .clip(CircleShape)
                                                                                .background(pal.primaryContainer),
                                                                ) {
                                                                        if (cp.isNotEmpty() && File(cp).isFile) {
                                                                                AsyncImage(
                                                                                        model = File(cp),
                                                                                        contentDescription = null,
                                                                                        contentScale = ContentScale.Crop,
                                                                                        modifier = Modifier.fillMaxWidth(),
                                                                                )
                                                                        } else {
                                                                                Icon(
                                                                                        Icons.Rounded.MusicNote,
                                                                                        contentDescription = null,
                                                                                        tint = pal.onPrimaryContainer,
                                                                                        modifier = Modifier.size(16.dp),
                                                                                )
                                                                        }
                                                                }
                                                                Text(
                                                                        text = trk.title,
                                                                        color = pal.onSurface,
                                                                        fontSize = 14.sp,
                                                                        maxLines = 1,
                                                                        overflow = TextOverflow.Ellipsis,
                                                                        modifier = Modifier.weight(1f),
                                                                )
                                                        }
                                                }
                                        }
                                }
                        }
                },
                dismissButton = { DialogCancelButton(pal, onDismiss) },
                confirmButton = {
                        DialogPrimaryButton(
                                label = "添加 (${selected.size})",
                                bg = pal.primary,
                                fg = pal.onPrimary,
                                onClick = {
                                        if (selected.isNotEmpty()) {
                                                onConfirm(selected.toList())
                                        }
                                        onDismiss()
                                },
                        )
                },
        )
}

@Composable
private fun SilentSheetDragHandle(pal: MonetPalette) {
        val pillColor = pal.onSurfaceVariant.copy(alpha = 0.42f)
        Box(
                contentAlignment = Alignment.Center,
                modifier = Modifier
                        .fillMaxWidth()
                        .height(28.dp)
                        .clearAndSetSemantics { },
        ) {
                Box(
                        modifier = Modifier
                                .width(36.dp)
                                .height(4.dp)
                                .clip(CircleShape)
                                .background(pillColor),
                )
        }
}

@Composable
private fun ActionSheetRow(
        icon: ImageVector,
        label: String,
        tint: Color,
        onClick: () -> Unit,
) {
        Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(14.dp),
                modifier = Modifier
                        .fillMaxWidth()
                        .clip(CircleShape)
                        .clickable(onClick = onClick)
                        .padding(horizontal = 14.dp, vertical = 12.dp),
        ) {
                Icon(
                        imageVector = icon,
                        contentDescription = null,
                        tint = tint,
                        modifier = Modifier.size(21.dp),
                )
                Text(text = label, fontSize = 15.sp, color = tint)
        }
}

@Composable
private fun DialogCancelButton(pal: MonetPalette, onClick: () -> Unit) {
        TextButton(onClick = onClick, shape = CircleShape) {
                Text("取消", color = pal.onSurfaceVariant)
        }
}

@Composable
private fun DialogPrimaryButton(
        label: String,
        bg: Color,
        fg: Color,
        onClick: () -> Unit,
) {
        Button(
                onClick = onClick,
                shape = CircleShape,
                colors = ButtonDefaults.buttonColors(
                        containerColor = bg,
                        contentColor = fg,
                ),
        ) {
                Text(label)
        }
}

@Composable
private fun dialogFieldColors(pal: MonetPalette) =
        OutlinedTextFieldDefaults.colors(
                focusedBorderColor = pal.primary,
                unfocusedBorderColor = pal.outline,
                focusedTextColor = pal.onSurface,
                unfocusedTextColor = pal.onSurface,
                cursorColor = pal.primary,
        )

/**
 * 曲目自定义标签编辑对话框（逗号分隔，支持搜索框输入 #标签 快速筛选）。
 */
@Composable
fun EditTagsDialog(
        track: TrackItem,
        currentTags: String,
        pal: MonetPalette,
        onConfirm: (String) -> Unit,
        onDismiss: () -> Unit,
) {
        var value by remember(currentTags) { mutableStateOf(currentTags) }
        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = { Text("编辑曲目标签", fontWeight = FontWeight.SemiBold) },
                text = {
                        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                Text(
                                        text = "曲目：${track.title}\n用逗号分隔多个标签（例如：鸣潮, 纯音乐, 燃向），曲库搜索框输入 #标签 即可筛选。",
                                        fontSize = 12.sp,
                                )
                                OutlinedTextField(
                                        value = value,
                                        onValueChange = { value = it },
                                        placeholder = { Text("输入标签，留空清除") },
                                        singleLine = true,
                                        shape = RoundedCornerShape(14.dp),
                                        colors = dialogFieldColors(pal),
                                        modifier = Modifier.fillMaxWidth(),
                                )
                        }
                },
                dismissButton = { DialogCancelButton(pal, onDismiss) },
                confirmButton = {
                        DialogPrimaryButton(
                                label = "保存",
                                bg = pal.primary,
                                fg = pal.onPrimary,
                                onClick = {
                                        onConfirm(value)
                                        onDismiss()
                                },
                        )
                },
        )
}

/**
 * 原生无损裁剪片头/片尾对话框（MediaExtractor + MediaMuxer，零重新编码）。
 */
@Composable
fun TrimTrackDialog(
        track: TrackItem,
        pal: MonetPalette,
        onConfirm: (Double, Double) -> Unit,
        onDismiss: () -> Unit,
) {
        var startStr by remember { mutableStateOf("00:00") }
        var endStr by remember { mutableStateOf("") }
        var errText by remember { mutableStateOf("") }

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = { Text("无损裁剪音频", fontWeight = FontWeight.SemiBold) },
                text = {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                                Text(
                                        text = "曲目：${track.title}\n填入保留区间（支持 mm:ss 或纯秒数），原文件将被无损原子替换。",
                                        fontSize = 12.sp,
                                )
                                Row(
                                        modifier = Modifier.fillMaxWidth(),
                                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                                ) {
                                        OutlinedTextField(
                                                value = startStr,
                                                onValueChange = {
                                                        startStr = it
                                                        errText = ""
                                                },
                                                placeholder = { Text("开始 00:05") },
                                                singleLine = true,
                                                shape = RoundedCornerShape(12.dp),
                                                colors = dialogFieldColors(pal),
                                                modifier = Modifier.weight(1f),
                                        )
                                        OutlinedTextField(
                                                value = endStr,
                                                onValueChange = {
                                                        endStr = it
                                                        errText = ""
                                                },
                                                placeholder = { Text("结束 03:20") },
                                                singleLine = true,
                                                shape = RoundedCornerShape(12.dp),
                                                colors = dialogFieldColors(pal),
                                                modifier = Modifier.weight(1f),
                                        )
                                }
                                if (errText.isNotEmpty()) {
                                        Text(errText, fontSize = 12.sp, color = pal.error)
                                }
                        }
                },
                dismissButton = { DialogCancelButton(pal, onDismiss) },
                confirmButton = {
                        DialogPrimaryButton(
                                label = "执行裁剪",
                                bg = pal.primary,
                                fg = pal.onPrimary,
                                onClick = {
                                        val s = parseTrimSeconds(startStr)
                                        val e = parseTrimSeconds(endStr)
                                        if (s < 0.0 || e < 0.0 || e <= s + 0.5) {
                                                errText = "请输入有效起止时间（结束时间须比开始大至少 0.5 秒）"
                                                return@DialogPrimaryButton
                                        }
                                        onConfirm(s, e)
                                        onDismiss()
                                },
                        )
                },
        )
}

/**
 * 临时待播队列弹窗（查看、单条移除、清空）。
 */
@Composable
fun UpNextQueueDialog(
        upNextPaths: List<String>,
        allTracks: List<TrackItem>,
        pal: MonetPalette,
        onRemoveAt: (Int) -> Unit,
        onClearAll: () -> Unit,
        onDismiss: () -> Unit,
) {
        val byPath = remember(allTracks) { allTracks.associateBy { it.path } }
        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = {
                        Text(
                                text = "待播队列 (${upNextPaths.size})",
                                fontWeight = FontWeight.SemiBold,
                        )
                },
                text = {
                        if (upNextPaths.isEmpty()) {
                                Text(
                                        text = "待播队列为空。\n在曲目三点菜单点击“下一首播放”或“加入待播队列”即可临时插播。",
                                        fontSize = 13.sp,
                                )
                        } else {
                                LazyColumn(
                                        modifier = Modifier.heightIn(max = 300.dp),
                                        verticalArrangement = Arrangement.spacedBy(4.dp),
                                ) {
                                        itemsIndexed(upNextPaths) { idx, path ->
                                                val title = byPath[path]?.title
                                                        ?: File(path).nameWithoutExtension
                                                Row(
                                                        verticalAlignment = Alignment.CenterVertically,
                                                        horizontalArrangement = Arrangement.SpaceBetween,
                                                        modifier = Modifier
                                                                .fillMaxWidth()
                                                                .clip(CircleShape)
                                                                .background(
                                                                        pal.surfaceContainer.copy(alpha = 0.5f),
                                                                )
                                                                .padding(
                                                                        start = 12.dp,
                                                                        end = 4.dp,
                                                                        top = 6.dp,
                                                                        bottom = 6.dp,
                                                                ),
                                                ) {
                                                        Text(
                                                                text = "${idx + 1}. $title",
                                                                color = pal.onSurface,
                                                                fontSize = 13.sp,
                                                                maxLines = 1,
                                                                overflow = TextOverflow.Ellipsis,
                                                                modifier = Modifier.weight(1f),
                                                        )
                                                        Box(
                                                                contentAlignment = Alignment.Center,
                                                                modifier = Modifier
                                                                        .size(30.dp)
                                                                        .clip(CircleShape)
                                                                        .clickable { onRemoveAt(idx) },
                                                        ) {
                                                                Icon(
                                                                        Icons.Rounded.Close,
                                                                        contentDescription = "移除",
                                                                        tint = pal.onSurfaceVariant,
                                                                        modifier = Modifier.size(16.dp),
                                                                )
                                                        }
                                                }
                                        }
                                }
                        }
                },
                dismissButton = {
                        if (upNextPaths.isNotEmpty()) {
                                TextButton(onClick = onClearAll, shape = CircleShape) {
                                        Text("清空队列", color = pal.error)
                                }
                        }
                },
                confirmButton = { DialogCancelButton(pal, onDismiss) },
        )
}

/**
 * 纯本地听歌足迹 Top 10 统计弹窗。
 */
@Composable
fun ListeningStatsDialog(
        summary: ListeningStatsSummary,
        pal: MonetPalette,
        onDismiss: () -> Unit,
) {
        val totalMin = summary.totalListenSec / 60L
        val hours = totalMin / 60L
        val mins = totalMin % 60L
        val durText = if (hours > 0) "${hours}小时${mins}分钟" else "${mins}分钟"

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = { Text("本地听歌足迹", fontWeight = FontWeight.SemiBold) },
                text = {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                                Surface(
                                        shape = RoundedCornerShape(16.dp),
                                        color = pal.surfaceContainer,
                                        modifier = Modifier.fillMaxWidth(),
                                ) {
                                        Column(
                                                modifier = Modifier.padding(12.dp),
                                                verticalArrangement = Arrangement.spacedBy(4.dp),
                                        ) {
                                                Text(
                                                        text = "累计播放 ${summary.totalPlays} 次 · 聆听 $durText",
                                                        color = pal.primary,
                                                        fontSize = 14.sp,
                                                        fontWeight = FontWeight.SemiBold,
                                                )
                                                Text(
                                                        text = "已记录 ${summary.trackedSongs} 首曲目（100% 本地统计，零上传）",
                                                        color = pal.onSurfaceVariant,
                                                        fontSize = 11.sp,
                                                )
                                        }
                                }
                                if (summary.topTracks.isEmpty()) {
                                        Text(
                                                text = "还没有听歌记录，单曲播放满 15 秒将自动计入统计。",
                                                fontSize = 13.sp,
                                        )
                                } else {
                                        LazyColumn(
                                                modifier = Modifier.heightIn(max = 260.dp),
                                                verticalArrangement = Arrangement.spacedBy(6.dp),
                                        ) {
                                                itemsIndexed(summary.topTracks) { idx, rec ->
                                                        val title = rec.fileName.substringBeforeLast('.')
                                                        Row(
                                                                verticalAlignment = Alignment.CenterVertically,
                                                                horizontalArrangement = Arrangement.SpaceBetween,
                                                                modifier = Modifier.fillMaxWidth(),
                                                        ) {
                                                                Text(
                                                                        text = "${idx + 1}. $title",
                                                                        color = pal.onSurface,
                                                                        fontSize = 13.sp,
                                                                        maxLines = 1,
                                                                        overflow = TextOverflow.Ellipsis,
                                                                        modifier = Modifier
                                                                                .weight(1f)
                                                                                .padding(end = 8.dp),
                                                                )
                                                                Text(
                                                                        text = "${rec.playCount}次 · ${rec.listenSec / 60}分",
                                                                        color = pal.onSurfaceVariant,
                                                                        fontSize = 12.sp,
                                                                        fontFamily = FontFamily.Monospace,
                                                                )
                                                        }
                                                }
                                        }
                                }
                        }
                },
                confirmButton = {
                        DialogPrimaryButton(
                                label = "关闭",
                                bg = pal.primary,
                                fg = pal.onPrimary,
                                onClick = onDismiss,
                        )
                },
        )
}

/**
 * 零云端局域网增量同步对话框（LumiSync v1，与 Windows / Linux 100% 互通）。
 */
@Composable
fun LanSyncDialog(
        serverState: LanSyncServerState,
        busy: Boolean,
        pal: MonetPalette,
        onToggleServer: () -> Unit,
        onPullFromPeer: (String, String) -> Unit,
        onDismiss: () -> Unit,
) {
        var peerAddr by remember { mutableStateOf("") }
        var peerPin by remember { mutableStateOf("") }

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = { Text("局域网增量同步 (LumiSync)", fontWeight = FontWeight.SemiBold) },
                text = {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                                Surface(
                                        shape = RoundedCornerShape(16.dp),
                                        color = pal.surfaceContainer,
                                        modifier = Modifier.fillMaxWidth(),
                                ) {
                                        Column(
                                                modifier = Modifier.padding(12.dp),
                                                verticalArrangement = Arrangement.spacedBy(6.dp),
                                        ) {
                                                Text(
                                                        text = if (serverState.running) {
                                                                "本机共享服务已开启"
                                                        } else {
                                                                "开启后可由同局域网 Windows / Linux / Android 拉取本机曲库"
                                                        },
                                                        color = pal.onSurface,
                                                        fontSize = 13.sp,
                                                        fontWeight = FontWeight.Medium,
                                                )
                                                if (serverState.running) {
                                                        Text(
                                                                text = "地址：${serverState.endpoint}\n6 位配对码：${serverState.pin}",
                                                                color = pal.primary,
                                                                fontSize = 13.sp,
                                                                fontFamily = FontFamily.Monospace,
                                                                fontWeight = FontWeight.SemiBold,
                                                        )
                                                }
                                                FilledTonalButton(
                                                        onClick = onToggleServer,
                                                        shape = CircleShape,
                                                        colors = ButtonDefaults.filledTonalButtonColors(
                                                                containerColor = if (serverState.running) {
                                                                        pal.error.copy(alpha = 0.16f)
                                                                } else {
                                                                        pal.secondaryContainer
                                                                },
                                                                contentColor = if (serverState.running) {
                                                                        pal.error
                                                                } else {
                                                                        pal.onSecondaryContainer
                                                                },
                                                        ),
                                                        modifier = Modifier.fillMaxWidth(),
                                                ) {
                                                        Text(
                                                                if (serverState.running) {
                                                                        "停止本机同步服务"
                                                                } else {
                                                                        "开启本机局域网共享"
                                                                },
                                                        )
                                                }
                                        }
                                }
                                Text(
                                        text = "或输入另一台 LumiGTK 设备的地址与配对码进行增量拉取：",
                                        fontSize = 12.sp,
                                )
                                OutlinedTextField(
                                        value = peerAddr,
                                        onValueChange = { peerAddr = it },
                                        placeholder = { Text("对方地址，如 192.168.1.8:38542") },
                                        singleLine = true,
                                        shape = RoundedCornerShape(12.dp),
                                        colors = dialogFieldColors(pal),
                                        modifier = Modifier.fillMaxWidth(),
                                )
                                OutlinedTextField(
                                        value = peerPin,
                                        onValueChange = { peerPin = it.filter(Char::isDigit).take(6) },
                                        placeholder = { Text("6 位配对码") },
                                        singleLine = true,
                                        shape = RoundedCornerShape(12.dp),
                                        colors = dialogFieldColors(pal),
                                        modifier = Modifier.fillMaxWidth(),
                                )
                        }
                },
                dismissButton = { DialogCancelButton(pal, onDismiss) },
                confirmButton = {
                        Button(
                                onClick = { onPullFromPeer(peerAddr, peerPin) },
                                enabled = !busy && peerAddr.isNotBlank() && peerPin.length == 6,
                                shape = CircleShape,
                                colors = ButtonDefaults.buttonColors(
                                        containerColor = pal.primary,
                                        contentColor = pal.onPrimary,
                                ),
                        ) {
                                if (busy) {
                                        CircularProgressIndicator(
                                                strokeWidth = 2.dp,
                                                color = pal.onPrimary,
                                                modifier = Modifier.size(16.dp),
                                        )
                                        Spacer(Modifier.width(6.dp))
                                        Text("同步中…")
                                } else {
                                        Text("开始拉取")
                                }
                        }
                },
        )
}

/**
 * 官方服务器版本检测结果弹窗。
 */
@Composable
fun UpdateCheckDialog(
        result: UpdateCheckResult,
        pal: MonetPalette,
        onOpenSite: (String) -> Unit,
        onDismiss: () -> Unit,
) {
        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = {
                        Text(
                                text = if (result.hasUpdate) "发现新版本" else "版本检测",
                                fontWeight = FontWeight.SemiBold,
                        )
                },
                text = { Text(result.summary, fontSize = 14.sp) },
                dismissButton = { DialogCancelButton(pal, onDismiss) },
                confirmButton = {
                        if (result.hasUpdate) {
                                DialogPrimaryButton(
                                        label = "前往服务器下载",
                                        bg = pal.primary,
                                        fg = pal.onPrimary,
                                        onClick = {
                                                onOpenSite(result.downloadUrl)
                                                onDismiss()
                                        },
                                )
                        } else {
                                DialogPrimaryButton(
                                        label = "好的",
                                        bg = pal.primary,
                                        fg = pal.onPrimary,
                                        onClick = onDismiss,
                                )
                        }
                },
        )
}
