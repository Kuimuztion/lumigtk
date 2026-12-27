/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * GStreamer playbin 音频后端（支持音量、拖拽静音隔离、scaletempo 保音高倍速与断点定位）。
 */
#include <gst/gst.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "player.h"

static GstElement *playbin;
static GstElement *eq_elem;
static guint bus_watch_id;
static player_eos_fn eos_fn;
static void *eos_data;
static bool want_play;
static bool user_muted;
static bool drag_muted;
static double cur_volume = 1.0;
static double gain_linear = 1.0;
static double fade_factor = 1.0;
static double cur_speed = 1.0;

static double effective_volume(void)
{
	double eff = cur_volume * gain_linear * fade_factor;

	if (eff < 0.0)
		eff = 0.0;
	if (eff > 1.0)
		eff = 1.0;
	return eff;
}
static int64_t pending_start_ns = -1;
static bool pending_apply_speed;

static void sync_mute(void)
{
	if (playbin)
		g_object_set(playbin, "mute", user_muted || drag_muted, NULL);
}

static void apply_rate_seek(int64_t pos_ns)
{
	gint64 cur = pos_ns;

	if (!playbin)
		return;
	if (cur < 0) {
		if (!gst_element_query_position(playbin, GST_FORMAT_TIME, &cur))
			cur = 0;
	}
	if (cur < 0)
		cur = 0;
	gst_element_seek(playbin, cur_speed, GST_FORMAT_TIME,
			 GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
			 GST_SEEK_TYPE_SET, cur,
			 GST_SEEK_TYPE_NONE, GST_CLOCK_TIME_NONE);
}

static gboolean bus_cb(GstBus *bus, GstMessage *msg, gpointer unused)
{
	GError *err = NULL;
	gchar *dbg = NULL;

	switch (GST_MESSAGE_TYPE(msg)) {
	case GST_MESSAGE_ASYNC_DONE:
		if (pending_start_ns > 0 || pending_apply_speed) {
			int64_t target = pending_start_ns > 0
					 ? pending_start_ns : -1;

			pending_start_ns = -1;
			pending_apply_speed = false;
			if (target > 0 || fabs(cur_speed - 1.0) > 0.01)
				apply_rate_seek(target);
		}
		break;
	case GST_MESSAGE_EOS:
		if (eos_fn)
			eos_fn(eos_data);
		break;
	case GST_MESSAGE_ERROR:
		gst_message_parse_error(msg, &err, &dbg);
		g_warning("播放错误: %s", err->message);
		want_play = false;
		g_clear_error(&err);
		g_free(dbg);
		break;
	default:
		break;
	}
	return G_SOURCE_CONTINUE;
}

void player_preinit(int *argc, char ***argv)
{
	/* 避免 PulseAudio / PipeWire 的 module-role-ducking 在其他应用发声时自动压低音量 */
	g_setenv("PULSE_PROP_media.role", "production", FALSE);
	gst_init(argc, argv);
}

bool player_init(player_eos_fn on_eos, void *data)
{
	GstBus *bus;
	GstElement *tempo;
	GstElement *vsink;

	eos_fn = on_eos;
	eos_data = data;
	playbin = gst_element_factory_make("playbin", "player");
	if (!playbin)
		return false;

	/* 禁用内嵌封面触发的视频渲染管线，避免多余显存占用与弹出视频窗口 */
	vsink = gst_element_factory_make("fakesink", "null-video-sink");
	if (vsink)
		g_object_set(playbin, "video-sink", vsink, NULL);

	/* 尝试构建 scaletempo ! equalizer-10bands 音频滤镜链（缺插件时自动降级） */
	{
		GstElement *eq = gst_element_factory_make(
			"equalizer-10bands", "eq10");

		tempo = gst_element_factory_make("scaletempo", "tempo");
		if (tempo && eq) {
			GstElement *bin = gst_bin_new("audio-fx-bin");
			GstPad *sink_pad;
			GstPad *src_pad;

			gst_bin_add_many(GST_BIN(bin), tempo, eq, NULL);
			if (gst_element_link(tempo, eq)) {
				sink_pad = gst_element_get_static_pad(
					tempo, "sink");
				src_pad = gst_element_get_static_pad(eq, "src");
				gst_element_add_pad(
					bin, gst_ghost_pad_new("sink",
							       sink_pad));
				gst_element_add_pad(
					bin, gst_ghost_pad_new("src", src_pad));
				gst_object_unref(sink_pad);
				gst_object_unref(src_pad);
				g_object_set(playbin, "audio-filter", bin,
					     NULL);
				eq_elem = eq;
			} else {
				gst_object_unref(bin);
				eq_elem = NULL;
			}
		} else if (eq) {
			g_object_set(playbin, "audio-filter", eq, NULL);
			eq_elem = eq;
			if (tempo)
				gst_object_unref(tempo);
		} else if (tempo) {
			g_object_set(playbin, "audio-filter", tempo, NULL);
			eq_elem = NULL;
		}
	}

	g_object_set(playbin, "volume", effective_volume(), NULL);
	sync_mute();

	bus = gst_element_get_bus(playbin);
	bus_watch_id = gst_bus_add_watch(bus, bus_cb, NULL);
	gst_object_unref(bus);
	return true;
}

void player_shutdown(void)
{
	if (bus_watch_id) {
		g_source_remove(bus_watch_id);
		bus_watch_id = 0;
	}
	if (!playbin)
		return;
	gst_element_set_state(playbin, GST_STATE_NULL);
	gst_object_unref(playbin);
	playbin = NULL;
	eq_elem = NULL;
	want_play = false;
}

bool player_open_at(const char *path, int64_t start_ns, bool start_paused)
{
	char *uri;
	GstStateChangeReturn ret;

	if (!playbin || !path || !*path)
		return false;
	uri = g_filename_to_uri(path, NULL, NULL);
	if (!uri)
		return false;
	gst_element_set_state(playbin, GST_STATE_NULL);
	g_object_set(playbin, "uri", uri, "volume", effective_volume(), NULL);
	sync_mute();
	g_free(uri);

	pending_start_ns = start_ns > 0 ? start_ns : -1;
	pending_apply_speed = fabs(cur_speed - 1.0) > 0.01;

	ret = gst_element_set_state(
		playbin, start_paused ? GST_STATE_PAUSED : GST_STATE_PLAYING);
	if (ret == GST_STATE_CHANGE_FAILURE) {
		want_play = false;
		return false;
	}
	want_play = !start_paused;
	return true;
}

bool player_open(const char *path)
{
	return player_open_at(path, 0, false);
}

void player_toggle(void)
{
	if (!playbin)
		return;
	want_play = !want_play;
	gst_element_set_state(playbin,
			      want_play ? GST_STATE_PLAYING : GST_STATE_PAUSED);
}

void player_play(void)
{
	if (!playbin)
		return;
	want_play = true;
	gst_element_set_state(playbin, GST_STATE_PLAYING);
}

void player_pause(void)
{
	if (!playbin)
		return;
	want_play = false;
	gst_element_set_state(playbin, GST_STATE_PAUSED);
}

void player_stop(void)
{
	want_play = false;
	pending_start_ns = -1;
	pending_apply_speed = false;
	if (playbin)
		gst_element_set_state(playbin, GST_STATE_NULL);
}

bool player_is_playing(void)
{
	return want_play;
}

int64_t player_position(void)
{
	gint64 pos = -1;

	if (!playbin || !gst_element_query_position(playbin, GST_FORMAT_TIME,
						    &pos))
		return -1;
	return pos;
}

int64_t player_duration(void)
{
	gint64 dur = -1;

	if (!playbin || !gst_element_query_duration(playbin, GST_FORMAT_TIME,
						    &dur))
		return -1;
	return dur;
}

void player_seek(int64_t ns)
{
	if (!playbin)
		return;
	if (ns < 0)
		ns = 0;
	apply_rate_seek(ns);
}

void player_set_volume(double vol)
{
	if (vol < 0.0)
		vol = 0.0;
	if (vol > 1.0)
		vol = 1.0;
	cur_volume = vol;
	if (playbin)
		g_object_set(playbin, "volume", effective_volume(), NULL);
}

double player_get_volume(void)
{
	return cur_volume;
}

void player_set_mute(bool mute)
{
	user_muted = mute;
	sync_mute();
}

bool player_is_muted(void)
{
	return user_muted;
}

void player_set_drag_mute(bool drag_mute)
{
	drag_muted = drag_mute;
	sync_mute();
}

void player_set_speed(double speed)
{
	if (speed < 0.5)
		speed = 0.5;
	if (speed > 2.0)
		speed = 2.0;
	cur_speed = speed;
	if (!playbin)
		return;
	if (player_duration() > 0)
		apply_rate_seek(-1);
	else
		pending_apply_speed = true;
}

double player_get_speed(void)
{
	return cur_speed;
}

void player_set_gain_linear(double gain)
{
	if (gain < 0.15)
		gain = 0.15;
	if (gain > 2.0)
		gain = 2.0;
	gain_linear = gain;
	if (playbin)
		g_object_set(playbin, "volume", effective_volume(), NULL);
}

void player_set_fade_factor(double factor)
{
	if (factor < 0.0)
		factor = 0.0;
	if (factor > 1.0)
		factor = 1.0;
	fade_factor = factor;
	if (playbin)
		g_object_set(playbin, "volume", effective_volume(), NULL);
}

void player_set_eq(bool enabled, const int bands[5])
{
	/* 将 5 段 (60/230/910/3600/14000 Hz) 平滑映射到 GStreamer 10 段均衡器 */
	static const char *const props[10] = {
		"band0", "band1", "band2", "band3", "band4",
		"band5", "band6", "band7", "band8", "band9",
	};
	double g[10];
	int i;

	if (!eq_elem)
		return;
	if (!enabled || !bands) {
		for (i = 0; i < 10; ++i)
			g_object_set(eq_elem, props[i], 0.0, NULL);
		return;
	}
	g[0] = (double)bands[0];
	g[1] = (double)bands[0];
	g[2] = (double)(bands[0] + bands[1]) * 0.5;
	g[3] = (double)bands[1];
	g[4] = (double)(bands[1] + bands[2]) * 0.5;
	g[5] = (double)bands[2];
	g[6] = (double)(bands[2] + bands[3]) * 0.5;
	g[7] = (double)bands[3];
	g[8] = (double)(bands[3] + bands[4]) * 0.5;
	g[9] = (double)bands[4];
	for (i = 0; i < 10; ++i) {
		if (g[i] < -12.0)
			g[i] = -12.0;
		if (g[i] > 12.0)
			g[i] = 12.0;
		g_object_set(eq_elem, props[i], g[i], NULL);
	}
}
