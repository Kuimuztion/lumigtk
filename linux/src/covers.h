/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_COVERS_H
#define LUMIGTK_COVERS_H

#include <cairo.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * covers_get_path - 查询曲目当前生效封面绝对路径（调用者须 g_free）
 */
char *covers_get_path(const char *track_fname, bool *out_is_custom);

/*
 * covers_set_custom - 将用户选择的图片居中裁切为正方形 JPEG 并持久保存
 *
 * 立即删除被替换的旧自定义封面与被遮盖的自动封面，不留冗余文件。
 */
bool covers_set_custom(const char *track_fname, const char *src_image);

/*
 * covers_set_custom_cropped - 按归一化裁剪框保存曲目自定义封面
 */
bool covers_set_custom_cropped(const char *track_fname, const char *src_image,
			       float cx, float cy, float cw, float ch);

/*
 * covers_set_auto - 登记自动提取的视频/音频封面（不覆盖用户自定义封面）
 */
bool covers_set_auto(const char *track_fname, const char *src_image);

/*
 * covers_clear_custom - 清除用户自定义封面（若有自动封面则回退，否则无封面）
 */
bool covers_clear_custom(const char *track_fname);

/*
 * covers_extract_embedded - 利用 ffmpeg 提取本地音频内嵌专辑封面（若尚无封面）
 */
bool covers_extract_embedded(const char *audio_path, const char *track_fname);

void covers_reload_cache(void);
int covers_merge_tsv(const char *tsv_utf8);
void covers_on_rename(const char *old_fname, const char *new_fname);
void covers_on_delete(const char *track_fname);

uint64_t covers_orphan_bytes(void);
uint64_t covers_gc_orphans(void);

/*
 * covers_save_scaled_jpeg - 保持纵横比或居中正方形裁切转存受控尺寸 JPEG
 */
bool covers_save_scaled_jpeg(const char *src_path, const char *dst_path,
			     int max_dim, bool square_crop);

/*
 * covers_save_cropped_jpeg - 按归一化区域 [cx,cy,cw,ch] 裁切并保存 JPEG
 */
bool covers_save_cropped_jpeg(const char *src_path, const char *dst_path,
			      float cx, float cy, float cw, float ch,
			      int max_dim);

/*
 * covers_sha256_file_hex - 计算文件内容的 SHA-256 前 16 字节十六进制摘要（32 字符）
 *
 * 返回值: 新分配字符串（须 g_free()），失败返回 NULL。
 */
char *covers_sha256_file_hex(const char *path);

/*
 * covers_make_blurred_surface - 生成用于全屏播放页的柔和多通盒式模糊 Cairo 表面
 *
 * 返回值: 新创建的 cairo_surface_t*，调用者须 cairo_surface_destroy()。
 */
cairo_surface_t *covers_make_blurred_surface(const char *image_path);

#endif /* LUMIGTK_COVERS_H */
