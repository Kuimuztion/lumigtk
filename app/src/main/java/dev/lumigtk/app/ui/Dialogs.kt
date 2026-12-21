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
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.AudioFile
import androidx.compose.material.icons.rounded.ContentPaste
import androidx.compose.material.icons.rounded.DeleteOutline
import androidx.compose.material.icons.rounded.Edit
import androidx.compose.material.icons.rounded.Share
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.lumigtk.app.model.TrackItem
import dev.lumigtk.app.theme.MonetPalette

/**
 * M3 手动链接导入对话框（剪贴板无有效链接或需要选择本地音频时弹出）。
 */
@Composable
fun ImportLinkDialog(
        initialText: String,
        pal: MonetPalette,
        onReadClipboard: () -> String,
        onConfirmUrl: (String) -> Unit,
        onPickLocalAudio: () -> Unit,
        onDismiss: () -> Unit,
) {
        var input by remember { mutableStateOf(initialText) }

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                textContentColor = pal.onSurfaceVariant,
                shape = RoundedCornerShape(24.dp),
                title = {
                        Text(
                                text = "导入音乐",
                                fontWeight = FontWeight.SemiBold,
                        )
                },
                text = {
                        Column(
                                verticalArrangement = Arrangement.spacedBy(12.dp),
                        ) {
                                Text(
                                        text = "支持 B 站、抖音、快手视频链接（含分享口令），自动优化音频体积。",
                                        fontSize = 13.sp,
                                )
                                OutlinedTextField(
                                        value = input,
                                        onValueChange = { input = it },
                                        placeholder = { Text("粘贴视频链接或分享口令") },
                                        singleLine = false,
                                        maxLines = 4,
                                        shape = RoundedCornerShape(14.dp),
                                        colors = OutlinedTextFieldDefaults.colors(
                                                focusedBorderColor = pal.primary,
                                                unfocusedBorderColor = pal.outline,
                                                focusedTextColor = pal.onSurface,
                                                unfocusedTextColor = pal.onSurface,
                                                cursorColor = pal.primary,
                                        ),
                                        modifier = Modifier.fillMaxWidth(),
                                )
                                Row(
                                        modifier = Modifier.fillMaxWidth(),
                                        horizontalArrangement =
                                                Arrangement.spacedBy(8.dp),
                                ) {
                                        FilledTonalButton(
                                                onClick = {
                                                        val clip = onReadClipboard()
                                                        if (clip.isNotBlank()) {
                                                                input = clip
                                                        }
                                                },
                                                shape = CircleShape,
                                                colors = ButtonDefaults
                                                        .filledTonalButtonColors(
                                                                containerColor =
                                                                        pal.secondaryContainer,
                                                                contentColor =
                                                                        pal.onSecondaryContainer,
                                                        ),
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
                                                onClick = {
                                                        onDismiss()
                                                        onPickLocalAudio()
                                                },
                                                shape = CircleShape,
                                                border = BorderStroke(
                                                        1.dp,
                                                        pal.outlineVariant,
                                                ),
                                                colors = ButtonDefaults
                                                        .outlinedButtonColors(
                                                                contentColor = pal.onSurface,
                                                        ),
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
                },
                dismissButton = {
                        TextButton(
                                onClick = onDismiss,
                                shape = CircleShape,
                        ) {
                                Text("取消", color = pal.onSurfaceVariant)
                        }
                },
                confirmButton = {
                        Button(
                                onClick = { onConfirmUrl(input) },
                                shape = CircleShape,
                                colors = ButtonDefaults.buttonColors(
                                        containerColor = pal.primary,
                                        contentColor = pal.onPrimary,
                                ),
                        ) {
                                Text("开始导入")
                        }
                },
        )
}

/**
 * M3 曲目重命名对话框（与 Windows 版重命名对话框对齐）。
 */
@Composable
fun RenameTrackDialog(
        track: TrackItem,
        pal: MonetPalette,
        onConfirm: (String) -> Unit,
        onDismiss: () -> Unit,
) {
        var title by remember(track.path) { mutableStateOf(track.title) }

        AlertDialog(
                onDismissRequest = onDismiss,
                containerColor = pal.surfaceHigh,
                titleContentColor = pal.onSurface,
                shape = RoundedCornerShape(24.dp),
                title = {
                        Text(
                                text = "重命名曲目",
                                fontWeight = FontWeight.SemiBold,
                        )
                },
                text = {
                        OutlinedTextField(
                                value = title,
                                onValueChange = { title = it },
                                singleLine = true,
                                shape = RoundedCornerShape(14.dp),
                                colors = OutlinedTextFieldDefaults.colors(
                                        focusedBorderColor = pal.primary,
                                        unfocusedBorderColor = pal.outline,
                                        focusedTextColor = pal.onSurface,
                                        unfocusedTextColor = pal.onSurface,
                                        cursorColor = pal.primary,
                                ),
                                modifier = Modifier.fillMaxWidth(),
                        )
                },
                dismissButton = {
                        TextButton(
                                onClick = onDismiss,
                                shape = CircleShape,
                        ) {
                                Text("取消", color = pal.onSurfaceVariant)
                        }
                },
                confirmButton = {
                        Button(
                                onClick = { onConfirm(title) },
                                shape = CircleShape,
                                colors = ButtonDefaults.buttonColors(
                                        containerColor = pal.primary,
                                        contentColor = pal.onPrimary,
                                ),
                        ) {
                                Text("确定")
                        }
                },
        )
}

/**
 * M3 删除确认对话框。
 */
@Composable
fun DeleteTrackDialog(
        track: TrackItem,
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
                title = {
                        Text(
                                text = "删除曲目",
                                fontWeight = FontWeight.SemiBold,
                        )
                },
                text = {
                        Text("确定要删除“${track.title}”吗？此操作无法撤销。")
                },
                dismissButton = {
                        TextButton(
                                onClick = onDismiss,
                                shape = CircleShape,
                        ) {
                                Text("取消", color = pal.onSurfaceVariant)
                        }
                },
                confirmButton = {
                        Button(
                                onClick = onConfirm,
                                shape = CircleShape,
                                colors = ButtonDefaults.buttonColors(
                                        containerColor = pal.error,
                                        contentColor = pal.onError,
                                ),
                        ) {
                                Text("删除")
                        }
                },
        )
}

/**
 * 单首曲目长按 / 更多操作 M3 底部菜单（重命名、分享、删除）。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TrackActionSheet(
        track: TrackItem,
        pal: MonetPalette,
        onRename: () -> Unit,
        onShare: () -> Unit,
        onDelete: () -> Unit,
        onDismiss: () -> Unit,
) {
        ModalBottomSheet(
                onDismissRequest = onDismiss,
                dragHandle = {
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
                                                .background(
                                                        pal.onSurfaceVariant
                                                                .copy(
                                                                        alpha = 0.42f,
                                                                ),
                                                ),
                                )
                        }
                },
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
                        verticalArrangement = Arrangement.spacedBy(4.dp),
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
                        .padding(horizontal = 14.dp, vertical = 14.dp),
        ) {
                Icon(
                        imageVector = icon,
                        contentDescription = null,
                        tint = tint,
                        modifier = Modifier.size(22.dp),
                )
                Text(
                        text = label,
                        fontSize = 15.sp,
                        color = tint,
                )
        }
}
