/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_COMMON_H
#define LUMIGTK_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APP_NAME	"lumigtk"
#define APP_VERSION	"1.4.4"

/*
 * config_dir - 获取并确保创建应用配置目录（~/.config/lumigtk）
 *
 * 返回值: 新分配的 UTF-8 路径字符串，调用者须 g_free()。
 */
char *config_dir(void);

/*
 * audio_dir - 获取并确保创建本地音频目录（<config_dir>/audio）
 */
char *audio_dir(void);

/*
 * covers_dir - 获取并确保创建封面缓存目录（<config_dir>/covers）
 */
char *covers_dir(void);

/*
 * lyrics_dir - 获取并确保创建同步歌词目录（<config_dir>/lyrics）
 */
char *lyrics_dir(void);

/*
 * playlists_dir - 获取并确保创建歌单与首页封面目录（<config_dir>/playlists）
 */
char *playlists_dir(void);

/*
 * tmp_root_dir - 获取并确保创建应用临时缓存根目录（<tmp>/lumigtk）
 */
char *tmp_root_dir(void);

/*
 * tmp_video_dir - 获取并确保创建临时视频下载目录（<tmp>/lumigtk/video）
 */
char *tmp_video_dir(void);

/*
 * tmp_work_dir - 获取并确保创建临时工作目录（<tmp>/lumigtk/work）
 */
char *tmp_work_dir(void);

/*
 * cookies_path - 查询可选的 Netscape 格式 cookies.txt 路径
 *
 * 返回值: 文件存在时返回新分配的 UTF-8 路径（须 g_free()），否则返回 NULL。
 */
char *cookies_path(void);

/*
 * cookies_target_path - 返回 cookies.txt 目标保存路径（不论是否存在）
 */
char *cookies_target_path(void);

/*
 * is_safe_basename - 校验名称为严格单段安全文件名（拒绝空串、. / ..、分隔符与控制字符）
 */
bool is_safe_basename(const char *name);

/*
 * read_file_bounded - 读取不超过 max_bytes 字节的常规文件（防大文件 OOM）
 */
bool read_file_bounded(const char *path, size_t max_bytes,
		       char **out_buf, size_t *out_len);

/*
 * move_or_copy_replace - 跨文件系统安全替换目标文件（同分区原子 rename，跨分区先拷至同目录临时文件再 rename）
 */
bool move_or_copy_replace(const char *src_path, const char *dst_path);

/*
 * is_supported_audio - 判断文件名扩展名是否为受支持的音频格式
 */
bool is_supported_audio(const char *name);

/*
 * sanitize_filename - 清理文件名中非法或危险字符
 */
char *sanitize_filename(const char *name);

/*
 * parse_trim_seconds - 解析起止裁剪时间文本（支持 mm:ss、hh:mm:ss 或秒数）
 *
 * 返回值: 解析出的非负秒数；空串或无效输入返回 -1.0。
 */
double parse_trim_seconds(const char *text);

/*
 * atomic_write_file - 通过临时文件原子写入目标文件内容
 */
bool atomic_write_file(const char *path, const char *data, size_t len);

/*
 * dir_total_bytes - 递归统计目录下全部普通文件字节总数
 */
uint64_t dir_total_bytes(const char *dir);

/*
 * temp_cache_bytes - 统计应用临时缓存目录占用字节数
 */
uint64_t temp_cache_bytes(void);

/*
 * clear_temp_cache - 清理应用临时缓存目录并返回释放的字节数
 */
uint64_t clear_temp_cache(void);

/*
 * format_size_bytes - 将字节数格式化为人类可读字符串（如 12.4 MB）
 */
void format_size_bytes(uint64_t bytes, char *buf, size_t cap);

/*
 * open_in_file_manager - 在系统文件管理器中打开指定目录或文件所在目录
 */
bool open_in_file_manager(const char *path);

/*
 * tail_text - 截取字符串末尾不超过 max 字节的 UTF-8 安全片段并去首尾空白
 */
char *tail_text(const char *s, size_t max);

/*
 * error_message - 拼接面向用户的错误提示（附带末尾最多 300 字节详情）
 */
char *error_message(const char *prefix, const char *err);

/*
 * last_line - 提取多行文本中最后一行非空内容（去除首尾空白）
 */
char *last_line(const char *s);

/*
 * run_command - 同步执行外部命令并捕获 stdout 与 stderr
 */
bool run_command(const char **argv, char **out, char **err);

/*
 * run_command_cancelable - 支持被 run_cancel_active() 即时中止的同步命令执行
 */
bool run_command_cancelable(const char **argv, char **out, char **err);

/* 逐行读取子进程输出时的回调函数类型（在调用线程中同步执行） */
typedef void (*line_fn)(const char *line, void *data);

/*
 * run_streamed - 执行外部命令并逐行回调合并后的 stdout/stderr（支持取消）
 */
bool run_streamed(const char **argv, line_fn on_line, void *data, char **tail);

/*
 * run_cancel_reset - 复位 run_streamed() 取消标志（每次新导入前调用）
 */
void run_cancel_reset(void);

/*
 * run_is_cancelled - 查询当前是否已请求取消导入子进程
 */
bool run_is_cancelled(void);

/*
 * run_cancel_active - 强制中止当前正在运行的 run_streamed() 子进程
 */
void run_cancel_active(void);

/*
 * host_matches_domain - 去除尾点后按域名标签边界严格匹配主机后缀
 */
bool host_matches_domain(const char *host, const char *domain);

/*
 * is_public_hostname_syntax - 语法级公网域名校验（去尾点、拒绝内网/本地/纯 IP）
 */
bool is_public_hostname_syntax(const char *host);

/*
 * is_public_hostname_dns - 解析 DNS 并验证全部 A/AAAA 地址均为公网单播 IP
 */
bool is_public_hostname_dns(const char *host);

/*
 * is_public_https_url - 校验公网 HTTPS URL（防 user:pass@、尾点及内网 SSRF）
 */
bool is_public_https_url(const char *url, bool check_dns,
			 char *out_host, size_t host_cap);

/*
 * is_safe_image_file - 校验文件头魔数是否为常见图片格式（防御伪装播放列表/非图片）
 */
bool is_safe_image_file(const char *path);

/*
 * resolve_public_https_redirects - 逐跳安全跟随最多 max_hops 次公网 HTTPS 重定向
 */
bool resolve_public_https_redirects(const char *url, const char *ua,
				    const char *ref, const char *cookies,
				    const char *cookie_domain,
				    int max_hops, bool cancelable,
				    char *out_url, size_t out_cap);

/* 安全 HTTPS 直接 GET（逐跳跟随 3xx 并强制校验公网 DNS 与 Cookie 域隔离）参数 */
struct http_opts {
	const char	*ua;
	const char	*referer;
	const char	*cookies;
	const char	*cookie_domain;
	size_t		max_bytes;
	int		max_hops;
	int		timeout_sec;
	bool		cancelable;
	bool		show_progress;
	bool		compressed;
};

/*
 * is_valid_media_file - 校验已下载音视频文件的最小体积与容器魔数
 * 拒绝空文件、302 HTML 跳转页及 JSON/XML 错误正文。
 */
bool is_valid_media_file(const char *path);

/*
 * http_download_file - 直接通过 GET 逐跳安全跟随 HTTPS 重定向并下载到目标文件
 * 规避 HEAD(200) 与 GET(302) 行为不一致导致的 HTML 误存，每跳强制校验公网 DNS 与 Cookie 隔离。
 */
bool http_download_file(const char *url, const char *dst_path,
			const struct http_opts *opts,
			line_fn on_line, void *cb_data);

/*
 * http_fetch_text - 直接通过 GET 安全抓取公网 HTTPS 文本响应（仅接受 HTTP 200）
 */
bool http_fetch_text(const char *url, const struct http_opts *opts,
		     char **out_text);

#endif /* LUMIGTK_COMMON_H */
