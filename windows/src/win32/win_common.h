/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_COMMON_H
#define LUMIGTK_WIN_COMMON_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define WIN_APP_NAME		L"lumigtk"
#define WIN_APP_VERSION		L"1.4.3"
#define WIN_PATH_CAP		1024

/*
 * win_utf8_to_wide - 将 UTF-8 字符串转换为新分配的 UTF-16 宽字符串
 */
wchar_t *win_utf8_to_wide(const char *s);

/*
 * win_wide_to_utf8 - 将 UTF-16 宽字符串转换为新分配的 UTF-8 字符串
 */
char *win_wide_to_utf8(const wchar_t *w);

/*
 * win_ensure_dir - 递归创建目录（若已存在则直接成功）
 */
bool win_ensure_dir(const wchar_t *path);

/*
 * win_config_dir - 获取并确保创建 %LOCALAPPDATA%\lumigtk
 */
bool win_config_dir(wchar_t *out, size_t cap);

/*
 * win_audio_dir - 获取并确保创建 %LOCALAPPDATA%\lumigtk\audio
 */
bool win_audio_dir(wchar_t *out, size_t cap);

/*
 * win_tmp_video_dir - 获取并确保创建 %TEMP%\lumigtk\video
 */
bool win_tmp_video_dir(wchar_t *out, size_t cap);

/*
 * win_tmp_work_dir - 获取并确保创建 %TEMP%\lumigtk\work
 */
bool win_tmp_work_dir(wchar_t *out, size_t cap);

/*
 * win_cookies_path - 查询可选的 %LOCALAPPDATA%\lumigtk\cookies.txt
 *
 * 返回值: true 文件存在且路径已写入 @out；false 不存在。
 */
bool win_cookies_path(wchar_t *out, size_t cap);

/*
 * win_import_cookies - 从外部路径复制导入 cookies.txt 到配置目录
 * @src_path: 用户选择的 cookies 文件路径，非 NULL
 *
 * 返回值: true 成功导入且非空；false 失败。
 */
bool win_import_cookies(const wchar_t *src_path);

/*
 * win_clear_cookies - 删除配置目录中的 cookies.txt
 */
void win_clear_cookies(void);

/*
 * win_temp_cache_bytes - 实时统计 %TEMP%\lumigtk 下的临时缓存总字节数
 *
 * 与 win_clear_temp_cache() 的统计/清理范围完全一致，不跟踪符号链接。
 * 返回值: 当前临时缓存总字节数。
 */
uint64_t win_temp_cache_bytes(void);

/*
 * win_clear_temp_cache - 递归清理 %TEMP%\lumigtk 下的临时下载缓存
 *
 * 绝不触碰曲库、壁纸或用户设置文件。
 * 返回值: 实际释放的字节总数。
 */
uint64_t win_clear_temp_cache(void);

/*
 * win_is_safe_basename - 校验为严格单段安全文件名（拒绝空串、. / ..、分隔符、冒号与控制字符）
 */
bool win_is_safe_basename(const wchar_t *name);

/*
 * win_is_supported_audio - 判断文件名扩展名是否为受支持的音频格式
 *
 * 支持 flac / mp3 / m4a / ogg / opus / wav / aac（与 Android 版一致）。
 */
bool win_is_supported_audio(const wchar_t *name);

/*
 * win_unique_audio_path - 在目录中生成不与已有文件重名的音频目标路径
 * @dir:  目标目录
 * @base: 清洗后的文件名主体（不含扩展名）
 * @ext:  扩展名（不含点号，如 L"flac" / L"mp3"）
 * @out:  输出完整路径缓冲区
 * @cap:  缓冲区容量（wchar_t 个数）
 */
void win_unique_audio_path(const wchar_t *dir, const wchar_t *base,
			   const wchar_t *ext, wchar_t *out, size_t cap);

/*
 * win_file_exists - 判断路径是否存在
 */
bool win_file_exists(const wchar_t *path);

/*
 * win_is_regular_file - 判断路径是否为常规文件（非目录）
 */
bool win_is_regular_file(const wchar_t *path);

/*
 * win_sanitize_filename - 清理 Windows 文件名中的非法字符与保留设备名
 */
void win_sanitize_filename(const wchar_t *src, wchar_t *dst, size_t cap);

/*
 * win_tail_utf8 - 截取 UTF-8 文本末尾不超过 max 字节并去首尾空白
 */
char *win_tail_utf8(const char *s, size_t max);

/*
 * win_last_line_utf8 - 提取多行文本最后一行非空内容（去除首尾空白）
 */
char *win_last_line_utf8(const char *s);

/*
 * win_error_msg - 构造带截断详情的宽字符错误提示
 */
wchar_t *win_error_msg(const wchar_t *prefix, const char *err);

/* 逐行读取子进程输出时的回调（在调用线程执行，UTF-8 行内容） */
typedef void (*win_line_fn)(const char *line, void *data);

/*
 * win_run_command - 静默同步执行子进程并捕获合并后的 UTF-8 输出
 */
bool win_run_command(const wchar_t *const *argv, char **out_buf);

/*
 * win_run_command_cancelable - 同 win_run_command，但可被 win_run_cancel 终止
 * 仅供导入线程的短链解析阶段使用；结束时须保证 win_run_cancel_reset 已复位。
 */
bool win_run_command_cancelable(const wchar_t *const *argv, char **out_buf);

/*
 * win_run_streamed - 静默执行子进程并逐行回调合并后的 stdout/stderr
 */
bool win_run_streamed(const wchar_t *const *argv, win_line_fn on_line,
		      void *data, char **tail);

/*
 * 取消正在运行的 win_run_streamed 子进程（导入线程取消入口）
 */
void win_run_cancel_reset(void);
void win_run_cancel(void);
bool win_run_is_cancelled(void);

/*
 * win_swprintf - 强制以 L'\0' 结尾的安全宽字符格式化（消除 _snwprintf 截断越界读）
 */
int win_swprintf(wchar_t *dst, size_t cap, const wchar_t *fmt, ...);

/*
 * win_atomic_fclose_replace - 校验 ferror/fflush/fclose 后原子替换目标文件
 * 若任一 I/O 步骤失败，删除临时文件且不触碰原目标。
 */
bool win_atomic_fclose_replace(FILE *fp, const wchar_t *tmp_path,
			       const wchar_t *dst_path);

/*
 * win_host_matches_domain - 去除尾点后按域名标签边界严格匹配主机后缀
 */
bool win_host_matches_domain(const wchar_t *host, size_t len,
			     const wchar_t *domain);

/*
 * win_extract_public_url_host - 严格解析公网 http(s) URL 权威段主机名
 * 拒绝控制字符、反斜杠、user:pass@、尾点本地域名、纯 IP 字面量及非法端口。
 */
bool win_extract_public_url_host(const wchar_t *url, bool require_https,
				 const wchar_t **out_host, size_t *out_len);

/*
 * win_resolve_public_https_redirects - 逐跳安全跟随最多 max_hops 次公网 HTTPS 重定向
 * 每一跳均用 curl --max-redirs 0 校验 Location 为公网 HTTPS，并按域隔离 Cookie。
 */
bool win_resolve_public_https_redirects(const wchar_t *url,
					const wchar_t *ua,
					const wchar_t *ref,
					const wchar_t *cookies,
					const wchar_t *cookie_domain,
					int max_hops, bool cancelable,
					wchar_t *out_url, size_t out_cap);

/* 安全 HTTPS 直接 GET（单次请求跟随 3xx 并逐跳校验证书/公网域/Cookie 隔离）参数 */
struct win_http_opts {
	const wchar_t	*ua;
	const wchar_t	*referer;
	const wchar_t	*cookies;
	const wchar_t	*cookie_domain;
	size_t		max_bytes;
	int		max_hops;
	int		timeout_sec;
	bool		cancelable;
	bool		show_progress;
	bool		compressed;
};

/*
 * win_is_safe_image_file - 校验文件头魔数是否为常见图片格式
 * 拒绝 HTML/JSON 跳转页或伪装非图片内容。
 */
bool win_is_safe_image_file(const wchar_t *path);

/*
 * win_is_valid_media_file - 校验已下载音视频文件的最小体积与容器魔数
 * 拒绝 0 字节文件、302 HTML 跳转页及 JSON/XML 错误正文。
 */
bool win_is_valid_media_file(const wchar_t *path);

/*
 * win_http_download_file - 直接通过 GET 逐跳安全跟随 HTTPS 重定向并下载到目标文件
 * 彻底规避 HEAD(200) 与 GET(302) 行为不一致导致的 HTML 误存，并在每跳强制校验公网域与 Cookie 隔离。
 */
bool win_http_download_file(const wchar_t *url, const wchar_t *dst_path,
			    const struct win_http_opts *opts,
			    win_line_fn on_line, void *cb_data);

/*
 * win_http_fetch_text - 直接通过 GET 安全抓取公网 HTTPS 文本响应（仅接受 HTTP 200）
 */
bool win_http_fetch_text(const wchar_t *url, const struct win_http_opts *opts,
			 char **out_text);

#endif /* LUMIGTK_WIN_COMMON_H */
