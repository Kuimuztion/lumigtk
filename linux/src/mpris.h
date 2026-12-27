/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_MPRIS_H
#define LUMIGTK_MPRIS_H

#include <stdbool.h>
#include <stdint.h>

/*
 * struct mpris_callbacks - MPRIS2 D-Bus 外部媒体按键回调（在 GLib 主线程派发）
 */
struct mpris_callbacks {
	void (*on_play)(void *data);
	void (*on_pause)(void *data);
	void (*on_toggle)(void *data);
	void (*on_stop)(void *data);
	void (*on_next)(void *data);
	void (*on_prev)(void *data);
	void (*on_seek_delta_us)(int64_t offset_us, void *data);
	void (*on_raise)(void *data);
	void (*on_quit)(void *data);
};

/*
 * mpris_init - 在会话 D-Bus 注册 org.mpris.MediaPlayer2.lumigtk 服务
 */
void mpris_init(const struct mpris_callbacks *cbs, void *data);

/*
 * mpris_update_playback - 更新 MPRIS2 播放状态（Playing / Paused / Stopped）
 */
void mpris_update_playback(bool playing, bool stopped, int64_t pos_us,
			   double rate, double volume);

/*
 * mpris_update_metadata - 更新当前曲目标题、封面路径与时长（微秒）
 */
void mpris_update_metadata(const char *track_id_seed, const char *title,
			   const char *cover_path, int64_t length_us);

/*
 * mpris_shutdown - 注销 MPRIS2 D-Bus 对象与总线名称
 */
void mpris_shutdown(void);

#endif /* LUMIGTK_MPRIS_H */
