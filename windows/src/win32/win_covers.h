/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_COVERS_H
#define LUMIGTK_WIN_COVERS_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_common.h"
#include "win_settings.h"

/*
 * struct win_cover_load_res - 后台封面解码与氛围模糊图载荷（主线程释放）
 * @cover_img:    居中裁切后的正方形高清封面位图（32bppPBGRA）
 * @blur_img:     供全屏播放页使用的柔和封面氛围模糊底图（32bppPBGRA）
 * @has_palette:  是否成功从封面提取到三色 Monet 色板
 * @palette_rgb:  提取到的 RGB 三色数组
 * @cover_path:   实际加载的封面文件绝对路径
 */
struct win_cover_load_res {
	struct win_image_buf	cover_img;
	struct win_image_buf	blur_img;
	bool			has_palette;
	int			palette_rgb[3][3];
	wchar_t			cover_path[WIN_PATH_CAP];
};

/*
 * win_covers_dir - 获取并确保创建 %LOCALAPPDATA%\lumigtk\covers
 */
bool win_covers_dir(wchar_t *out, size_t cap);

/*
 * win_covers_get_path - 查询曲目当前生效的封面路径
 * @track_fname:   曲目文件名（不含目录）
 * @out_path:      输出封面绝对路径缓冲区
 * @cap:           缓冲区容量
 * @out_is_custom: 可选，返回当前封面是否为用户自定义封面
 *
 * 返回值: true 找到有效封面文件；false 无封面。
 */
bool win_covers_get_path(const wchar_t *track_fname, wchar_t *out_path,
			 size_t cap, bool *out_is_custom);

/*
 * win_covers_set_custom - 将用户选择的图片转存为该曲目的持久化自定义封面
 * @track_fname: 曲目文件名（不含目录）
 * @src_image:   用户选择的源图片路径
 *
 * 图片会被居中裁切并拷贝到程序自有 covers 目录，原图移动或删除不影响使用。
 * 返回值: true 保存成功；false 解码或写入失败。
 */
bool win_covers_set_custom(const wchar_t *track_fname,
			   const wchar_t *src_image);

/*
 * win_covers_set_custom_cropped - 将指定归一化裁剪区域保存为曲目自定义封面
 * @cx, @cy, @cw, @ch: 源图归一化裁剪框 [0..1]
 */
bool win_covers_set_custom_cropped(const wchar_t *track_fname,
				   const wchar_t *src_image,
				   float cx, float cy, float cw, float ch);

/*
 * win_covers_set_auto - 登记自动提取的视频/音频封面（不覆盖用户自定义封面）
 * @track_fname: 曲目文件名（不含目录）
 * @src_image:   临时封面图片路径
 *
 * 返回值: true 已保存或已有用户自定义封面；false 失败。
 */
bool win_covers_set_auto(const wchar_t *track_fname, const wchar_t *src_image);

/*
 * win_covers_clear_custom - 清除用户自定义封面（若有自动封面则恢复，否则无封面）
 * @track_fname: 曲目文件名（不含目录）
 *
 * 返回值: true 索引已更新；false 原本无自定义封面。
 */
bool win_covers_clear_custom(const wchar_t *track_fname);

/*
 * win_covers_reload_cache - 丢弃内存封面索引缓存，下次读取时从 covers.tsv 重载
 */
void win_covers_reload_cache(void);

/*
 * win_covers_merge_tsv - 安全并集合并远端 covers.tsv（不覆盖已有自定义封面）
 */
int win_covers_merge_tsv(const char *tsv_utf8);

/*
 * win_covers_on_rename - 曲目重命名或音频优化换扩展名时同步迁移封面记录
 */
void win_covers_on_rename(const wchar_t *old_fname, const wchar_t *new_fname);

/*
 * win_covers_on_delete - 曲目删除时清理对应封面索引与孤立封面文件
 */
void win_covers_on_delete(const wchar_t *track_fname);

/*
 * win_covers_orphan_bytes - 统计 covers 目录中已被替换或未被引用的残留封面字节数
 */
uint64_t win_covers_orphan_bytes(void);

/*
 * win_covers_gc_orphans - 清理 covers 目录中已被替换或未被引用的残留封面文件
 *
 * 返回值: 实际释放的字节数。
 */
uint64_t win_covers_gc_orphans(void);

/*
 * win_covers_extract_embedded - 从本地音频内嵌标签提取专辑封面（若尚无封面）
 * @audio_path:  音频文件绝对路径
 * @track_fname: 曲目文件名（不含目录）
 *
 * 返回值: true 提取并保存了内嵌封面；false 无内嵌封面或已有封面。
 */
bool win_covers_extract_embedded(const wchar_t *audio_path,
				 const wchar_t *track_fname);

/*
 * win_covers_save_image - 保留完整长宽比将图片转存为受控尺寸的 JPEG
 */
bool win_covers_save_image(const wchar_t *src_path, const wchar_t *dst_path,
			   uint32_t max_dim);

/*
 * win_covers_save_cropped_image - 按归一化区域 [cx,cy,cw,ch] 裁切图片并保存为 JPEG
 */
bool win_covers_save_cropped_image(const wchar_t *src_path,
				   const wchar_t *dst_path,
				   float cx, float cy, float cw, float ch,
				   uint32_t max_dim);

/*
 * win_covers_sha256_file_hex - 计算文件内容的 SHA-256 前 16 字节十六进制摘要（32 字符）
 * @path:    源文件路径
 * @out_hex: 输出至少 33 个 wchar_t 的缓冲区
 *
 * 用于歌曲封面与歌单封面的内容寻址去重，确保多首歌/歌单共用同一图片仅存一份。
 * 返回值: true 计算成功；false 文件不可读或超限。
 */
bool win_covers_sha256_file_hex(const wchar_t *path, wchar_t out_hex[33]);

/*
 * win_covers_sha256_file_full_hex - 计算文件完整 256 位 SHA-256（64 字符大写十六进制）
 * @path:    源文件路径（最大 256 MB，供自动更新安装包完整性校验）
 * @out_hex: 输出至少 65 个 wchar_t 的缓冲区
 */
bool win_covers_sha256_file_full_hex(const wchar_t *path, wchar_t out_hex[65]);

/*
 * win_decode_square_cover - 通过 WIC 居中裁切为正方形并缩放到 max_dim
 */
bool win_decode_square_cover(const wchar_t *path, uint32_t max_dim,
			     struct win_image_buf *out);

/*
 * win_make_blurred_bg - 由封面位图生成柔和的多通盒式模糊氛围底图
 */
bool win_make_blurred_bg(const struct win_image_buf *src,
			 struct win_image_buf *out);

/*
 * win_cover_request_async - 在后台线程解码指定曲目的封面、模糊底图与配色
 * @hwnd:        接收 WM_APP_COVER_READY 的主窗口句柄
 * @req_id:      递增请求编号（用于丢弃过期切歌结果）
 * @audio_path:  音频文件绝对路径（用于在无缓存封面时尝试提取内嵌封面）
 * @track_fname: 曲目文件名（不含目录）
 */
void win_cover_request_async(HWND hwnd, uintptr_t req_id,
			     const wchar_t *audio_path,
			     const wchar_t *track_fname);

#endif /* LUMIGTK_WIN_COVERS_H */
