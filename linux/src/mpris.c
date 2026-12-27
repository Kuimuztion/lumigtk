/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux 桌面原生 D-Bus MPRIS2 媒体控制服务（纯 GIO GDBus，零新增外部依赖）：
 * 支持 GNOME / KDE Plasma / Sway / Hyprland 顶栏控制、锁屏卡片与 playerctl 联动。
 */
#include <gio/gio.h>
#include <string.h>

#include "mpris.h"

#define MPRIS_BUS_NAME	"org.mpris.MediaPlayer2.lumigtk"
#define MPRIS_OBJ_PATH	"/org/mpris/MediaPlayer2"
#define MPRIS_IF_ROOT	"org.mpris.MediaPlayer2"
#define MPRIS_IF_PLAYER	"org.mpris.MediaPlayer2.Player"

static const char mpris_introspection_xml[] =
	"<node>"
	"  <interface name='org.mpris.MediaPlayer2'>"
	"    <method name='Raise'/>"
	"    <method name='Quit'/>"
	"    <property name='CanQuit' type='b' access='read'/>"
	"    <property name='CanRaise' type='b' access='read'/>"
	"    <property name='HasTrackList' type='b' access='read'/>"
	"    <property name='Identity' type='s' access='read'/>"
	"    <property name='DesktopEntry' type='s' access='read'/>"
	"    <property name='SupportedUriSchemes' type='as' access='read'/>"
	"    <property name='SupportedMimeTypes' type='as' access='read'/>"
	"  </interface>"
	"  <interface name='org.mpris.MediaPlayer2.Player'>"
	"    <method name='Next'/>"
	"    <method name='Previous'/>"
	"    <method name='Pause'/>"
	"    <method name='PlayPause'/>"
	"    <method name='Stop'/>"
	"    <method name='Play'/>"
	"    <method name='Seek'>"
	"      <arg name='Offset' type='x' direction='in'/>"
	"    </method>"
	"    <property name='PlaybackStatus' type='s' access='read'/>"
	"    <property name='Rate' type='d' access='read'/>"
	"    <property name='Metadata' type='a{sv}' access='read'/>"
	"    <property name='Volume' type='d' access='read'/>"
	"    <property name='Position' type='x' access='read'/>"
	"    <property name='MinimumRate' type='d' access='read'/>"
	"    <property name='MaximumRate' type='d' access='read'/>"
	"    <property name='CanGoNext' type='b' access='read'/>"
	"    <property name='CanGoPrevious' type='b' access='read'/>"
	"    <property name='CanPlay' type='b' access='read'/>"
	"    <property name='CanPause' type='b' access='read'/>"
	"    <property name='CanSeek' type='b' access='read'/>"
	"    <property name='CanControl' type='b' access='read'/>"
	"  </interface>"
	"</node>";

static struct mpris_callbacks g_cbs;
static void *g_user_data;
static GDBusConnection *g_conn;
static GDBusNodeInfo *g_node_info;
static guint g_name_owner_id;
static guint g_reg_root_id;
static guint g_reg_player_id;

static char g_status[16] = "Stopped";
static char *g_track_obj;
static char *g_title;
static char *g_art_uri;
static int64_t g_length_us;
static int64_t g_pos_us;
static double g_rate = 1.0;
static double g_volume = 1.0;

static GVariant *build_metadata_variant(void)
{
	GVariantBuilder b;

	g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(
		&b, "{sv}", "mpris:trackid",
		g_variant_new_object_path(
			(g_track_obj && *g_track_obj)
				? g_track_obj
				: "/org/mpris/MediaPlayer2/TrackList/NoTrack"));
	if (g_title && *g_title)
		g_variant_builder_add(&b, "{sv}", "xesam:title",
				      g_variant_new_string(g_title));
	if (g_art_uri && *g_art_uri)
		g_variant_builder_add(&b, "{sv}", "mpris:artUrl",
				      g_variant_new_string(g_art_uri));
	if (g_length_us > 0)
		g_variant_builder_add(&b, "{sv}", "mpris:length",
				      g_variant_new_int64(g_length_us));
	return g_variant_builder_end(&b);
}

static void emit_player_props(GVariantBuilder *changed)
{
	GVariantBuilder inv;

	if (!g_conn) {
		g_variant_builder_clear(changed);
		return;
	}
	g_variant_builder_init(&inv, G_VARIANT_TYPE("as"));
	g_dbus_connection_emit_signal(
		g_conn, NULL, MPRIS_OBJ_PATH,
		"org.freedesktop.DBus.Properties", "PropertiesChanged",
		g_variant_new("(sa{sv}as)", MPRIS_IF_PLAYER, changed, &inv),
		NULL);
}

static void handle_root_method(GDBusConnection *conn, const gchar *sender,
			       const gchar *obj_path, const gchar *iface,
			       const gchar *method, GVariant *params,
			       GDBusMethodInvocation *inv, gpointer user)
{
	if (strcmp(method, "Raise") == 0) {
		if (g_cbs.on_raise)
			g_cbs.on_raise(g_user_data);
	} else if (strcmp(method, "Quit") == 0) {
		if (g_cbs.on_quit)
			g_cbs.on_quit(g_user_data);
	}
	g_dbus_method_invocation_return_value(inv, NULL);
}

static GVariant *handle_root_get(GDBusConnection *conn, const gchar *sender,
				 const gchar *obj_path, const gchar *iface,
				 const gchar *prop, GError **err,
				 gpointer user)
{
	static const char *const schemes[] = { "file", NULL };
	static const char *const mimes[] = {
		"audio/mpeg", "audio/mp4", "audio/flac", "audio/ogg",
		"audio/opus", "audio/wav", NULL,
	};

	if (strcmp(prop, "CanQuit") == 0)
		return g_variant_new_boolean(TRUE);
	if (strcmp(prop, "CanRaise") == 0)
		return g_variant_new_boolean(TRUE);
	if (strcmp(prop, "HasTrackList") == 0)
		return g_variant_new_boolean(FALSE);
	if (strcmp(prop, "Identity") == 0)
		return g_variant_new_string("LumiGTK");
	if (strcmp(prop, "DesktopEntry") == 0)
		return g_variant_new_string("dev.lumigtk.app");
	if (strcmp(prop, "SupportedUriSchemes") == 0)
		return g_variant_new_strv(schemes, -1);
	if (strcmp(prop, "SupportedMimeTypes") == 0)
		return g_variant_new_strv(mimes, -1);
	return NULL;
}

static void handle_player_method(GDBusConnection *conn, const gchar *sender,
				 const gchar *obj_path, const gchar *iface,
				 const gchar *method, GVariant *params,
				 GDBusMethodInvocation *inv, gpointer user)
{
	if (strcmp(method, "Play") == 0) {
		if (g_cbs.on_play)
			g_cbs.on_play(g_user_data);
	} else if (strcmp(method, "Pause") == 0) {
		if (g_cbs.on_pause)
			g_cbs.on_pause(g_user_data);
	} else if (strcmp(method, "PlayPause") == 0) {
		if (g_cbs.on_toggle)
			g_cbs.on_toggle(g_user_data);
	} else if (strcmp(method, "Stop") == 0) {
		if (g_cbs.on_stop)
			g_cbs.on_stop(g_user_data);
	} else if (strcmp(method, "Next") == 0) {
		if (g_cbs.on_next)
			g_cbs.on_next(g_user_data);
	} else if (strcmp(method, "Previous") == 0) {
		if (g_cbs.on_prev)
			g_cbs.on_prev(g_user_data);
	} else if (strcmp(method, "Seek") == 0) {
		gint64 off = 0;

		g_variant_get(params, "(x)", &off);
		if (g_cbs.on_seek_delta_us)
			g_cbs.on_seek_delta_us(off, g_user_data);
	}
	g_dbus_method_invocation_return_value(inv, NULL);
}

static GVariant *handle_player_get(GDBusConnection *conn, const gchar *sender,
				   const gchar *obj_path, const gchar *iface,
				   const gchar *prop, GError **err,
				   gpointer user)
{
	if (strcmp(prop, "PlaybackStatus") == 0)
		return g_variant_new_string(g_status);
	if (strcmp(prop, "Rate") == 0)
		return g_variant_new_double(g_rate);
	if (strcmp(prop, "Metadata") == 0)
		return build_metadata_variant();
	if (strcmp(prop, "Volume") == 0)
		return g_variant_new_double(g_volume);
	if (strcmp(prop, "Position") == 0)
		return g_variant_new_int64(g_pos_us);
	if (strcmp(prop, "MinimumRate") == 0)
		return g_variant_new_double(0.5);
	if (strcmp(prop, "MaximumRate") == 0)
		return g_variant_new_double(2.0);
	if (strcmp(prop, "CanGoNext") == 0 ||
	    strcmp(prop, "CanGoPrevious") == 0 ||
	    strcmp(prop, "CanPlay") == 0 ||
	    strcmp(prop, "CanPause") == 0 ||
	    strcmp(prop, "CanSeek") == 0 ||
	    strcmp(prop, "CanControl") == 0)
		return g_variant_new_boolean(TRUE);
	return NULL;
}

static const GDBusInterfaceVTable root_vtable = {
	handle_root_method, handle_root_get, NULL, { 0 },
};

static const GDBusInterfaceVTable player_vtable = {
	handle_player_method, handle_player_get, NULL, { 0 },
};

static void on_bus_acquired(GDBusConnection *conn, const gchar *name,
			    gpointer user)
{
	if (!g_node_info)
		return;
	g_conn = g_object_ref(conn);
	g_reg_root_id = g_dbus_connection_register_object(
		conn, MPRIS_OBJ_PATH, g_node_info->interfaces[0],
		&root_vtable, NULL, NULL, NULL);
	g_reg_player_id = g_dbus_connection_register_object(
		conn, MPRIS_OBJ_PATH, g_node_info->interfaces[1],
		&player_vtable, NULL, NULL, NULL);
}

void mpris_init(const struct mpris_callbacks *cbs, void *data)
{
	if (g_name_owner_id)
		return;
	if (cbs)
		g_cbs = *cbs;
	g_user_data = data;
	g_node_info = g_dbus_node_info_new_for_xml(mpris_introspection_xml,
						   NULL);
	if (!g_node_info)
		return;
	g_name_owner_id = g_bus_own_name(
		G_BUS_TYPE_SESSION, MPRIS_BUS_NAME, G_BUS_NAME_OWNER_FLAGS_NONE,
		on_bus_acquired, NULL, NULL, NULL, NULL);
}

void mpris_update_playback(bool playing, bool stopped, int64_t pos_us,
			   double rate, double volume)
{
	const char *next_st = stopped ? "Stopped"
				      : (playing ? "Playing" : "Paused");
	bool st_chg = strcmp(g_status, next_st) != 0;
	bool rt_chg = (rate > 0.1 && (rate - g_rate > 0.01 ||
				      g_rate - rate > 0.01));
	bool vol_chg = (volume - g_volume > 0.01 || g_volume - volume > 0.01);

	g_pos_us = pos_us > 0 ? pos_us : 0;
	if (!st_chg && !rt_chg && !vol_chg)
		return;
	g_strlcpy(g_status, next_st, sizeof(g_status));
	if (rate > 0.1)
		g_rate = rate;
	if (volume >= 0.0 && volume <= 1.0)
		g_volume = volume;
	if (g_conn) {
		GVariantBuilder b;

		g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
		if (st_chg)
			g_variant_builder_add(&b, "{sv}", "PlaybackStatus",
					      g_variant_new_string(g_status));
		if (rt_chg)
			g_variant_builder_add(&b, "{sv}", "Rate",
					      g_variant_new_double(g_rate));
		if (vol_chg)
			g_variant_builder_add(&b, "{sv}", "Volume",
					      g_variant_new_double(g_volume));
		emit_player_props(&b);
	}
}

void mpris_update_metadata(const char *track_id_seed, const char *title,
			   const char *cover_path, int64_t length_us)
{
	g_free(g_track_obj);
	g_free(g_title);
	g_free(g_art_uri);
	g_track_obj = NULL;
	g_title = g_strdup(title ? title : "");
	g_art_uri = (cover_path && *cover_path)
		    ? g_filename_to_uri(cover_path, NULL, NULL) : NULL;
	g_length_us = length_us > 0 ? length_us : 0;

	if (track_id_seed && *track_id_seed) {
		unsigned int h = g_str_hash(track_id_seed);

		g_track_obj = g_strdup_printf(
			"/org/mpris/MediaPlayer2/lumigtk/t%08x", h);
	}
	if (g_conn) {
		GVariantBuilder b;

		g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
		g_variant_builder_add(&b, "{sv}", "Metadata",
				      build_metadata_variant());
		emit_player_props(&b);
	}
}

void mpris_shutdown(void)
{
	if (g_conn) {
		if (g_reg_player_id) {
			g_dbus_connection_unregister_object(g_conn,
							    g_reg_player_id);
			g_reg_player_id = 0;
		}
		if (g_reg_root_id) {
			g_dbus_connection_unregister_object(g_conn,
							    g_reg_root_id);
			g_reg_root_id = 0;
		}
		g_object_unref(g_conn);
		g_conn = NULL;
	}
	if (g_name_owner_id) {
		g_bus_unown_name(g_name_owner_id);
		g_name_owner_id = 0;
	}
	if (g_node_info) {
		g_dbus_node_info_unref(g_node_info);
		g_node_info = NULL;
	}
	g_clear_pointer(&g_track_obj, g_free);
	g_clear_pointer(&g_title, g_free);
	g_clear_pointer(&g_art_uri, g_free);
}
