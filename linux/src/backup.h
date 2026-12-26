/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_BACKUP_H
#define LUMIGTK_BACKUP_H

#include <stdbool.h>
#include <stddef.h>

typedef void (*update_check_done_fn)(bool ok, bool has_update,
				     const char *latest_ver,
				     const char *release_title,
				     const char *summary,
				     const char *release_notes,
				     const char *download_url, void *data);

/*
 * backup_export - 打包导出三端互通的 .lumibak 迁移备份包
 */
bool backup_export(const char *dst_path, bool include_audio, int *out_files,
		   char *err_msg, size_t err_cap);

/*
 * backup_import - 安全校验并导入 .lumibak 迁移备份包（严防路径穿越、炸弹与非法后缀）
 */
bool backup_import(const char *src_path, int *out_files,
		   char *err_msg, size_t err_cap);

/*
 * update_check_async - 异步请求官方服务器检查 Linux 新版本并获取完整更新说明
 */
bool update_check_async(update_check_done_fn cb, void *data);

#endif /* LUMIGTK_BACKUP_H */
