/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_WIN_SYNC_H
#define LUMIGTK_WIN_SYNC_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "win_common.h"

/*
 * struct win_sync_server_info - 局域网同步服务端运行状态快照
 */
struct win_sync_server_info {
	bool		running;
	uint16_t	port;
	wchar_t		ip[64];
	wchar_t		pin[16];
	wchar_t		endpoint[128];
};

/*
 * struct win_sync_done_res - 客户端局域网增量同步完成载荷（主线程释放）
 */
struct win_sync_done_res {
	bool	ok;
	int	audio_added;
	int	covers_added;
	int	lyrics_added;
	wchar_t	message[256];
};

/*
 * win_sync_server_start - 启动本机局域网 LumiSync HTTP/1.1 + 6 位 PIN 同步服务
 * @out_info: 可选输出服务端 IP、端口、配对 PIN 与完整地址
 */
bool win_sync_server_start(struct win_sync_server_info *out_info);

/*
 * win_sync_server_stop - 立即停止本机局域网同步服务并释放监听端口
 */
void win_sync_server_stop(void);

/*
 * win_sync_server_status - 查询局域网同步服务当前状态
 */
void win_sync_server_status(struct win_sync_server_info *out_info);

#define WIN_SYNC_MAX_PEERS	8

/*
 * struct win_sync_peer - 局域网 UDP 自动发现到的在线 LumiSync 设备
 */
struct win_sync_peer {
	wchar_t		name[64];
	wchar_t		endpoint[128];
	uint16_t	port;
};

/*
 * win_sync_discover_peers - 发送局域网 UDP 广播探测并收集响应的在线 LumiSync 设备
 * @out_peers: 输出设备数组
 * @max_peers: 数组容量（<= WIN_SYNC_MAX_PEERS）
 * @wait_ms:   等待探测回复毫秒数（建议 450..800）
 *
 * 返回值: 实际发现的局域网设备数量。
 */
int win_sync_discover_peers(struct win_sync_peer *out_peers, int max_peers,
			    int wait_ms);

/*
 * win_sync_pull_async - 后台连接目标局域网设备并增量拉取缺失曲目、封面、歌词与标签
 * @hwnd:      接收 WM_APP_LAN_SYNC_DONE 的主窗口句柄
 * @host_port: 目标设备地址（如 "192.168.1.10:38512" 或 "http://..."）
 * @pin:       对方显示的 6 位配对 PIN
 */
bool win_sync_pull_async(HWND hwnd, const wchar_t *host_port,
			 const wchar_t *pin);

#endif /* LUMIGTK_WIN_SYNC_H */
