#include <fcntl.h>
#include <gtk/gtk.h>
#include <math.h>
#include <string.h>
#include <sys/file.h>

#define BLUEZ "org.bluez"
#define DEVICE_IFACE "org.bluez.Device1"
#define ADAPTER_IFACE "org.bluez.Adapter1"
#define AGENT_PATH "/org/tinyhat/autobluetooth"

enum { Mouse, Keyboard, Gamepad, Headset, Kinds };
enum { Waiting, Pairing, Connected };

typedef struct {
	char *path, *name;
	int state;
	double flash;
} Slot;

typedef struct {
	double a, r, speed, life, twinkle;
	int warm;
} Spark;

static const char *kindname[Kinds] = { "Mouse", "Keyboard", "Gamepad", "Headset" };
static Slot slots[Kinds];
static Spark sparks[140];
static GHashTable *seen;
static GDBusConnection *bus;
static GtkWidget *win, *area;
static char *adapter;
static char code[16], message[200];
static guint agent_id;
static gboolean finished, preview;
static double now, burst, fitw;

static double frand(void)
{
	return g_random_double();
}

static void spark_reset(Spark *s, gboolean anywhere)
{
	s->a = frand() * 2 * G_PI;
	s->r = anywhere ? 0.2 + frand() * 1.0 : 1.05 + frand() * 0.25;
	s->speed = 0.06 + frand() * 0.12;
	s->life = frand();
	s->twinkle = frand() * 6;
	s->warm = frand() < 0.25;
}

static gboolean have_input(gboolean keyboards)
{
	char *text = NULL;
	gboolean found = FALSE;
	if (!g_file_get_contents("/proc/bus/input/devices", &text, NULL, NULL))
		return FALSE;
	char **lines = g_strsplit(text, "\n", -1);
	for (char **l = lines; *l && !found; l++) {
		if (g_str_has_prefix(*l, "H: Handlers=") && strstr(*l, "mouse"))
			found = TRUE;
		else if (keyboards && g_str_has_prefix(*l, "B: KEY=")) {
			const char *last = strrchr(*l, ' ');
			unsigned long long bits = g_ascii_strtoull(last ? last + 1 : *l + 7, NULL, 16);
			found = (bits & 0xfffffffeULL) == 0xfffffffeULL;
		}
	}
	g_strfreev(lines);
	g_free(text);
	return found;
}

static gboolean already_running(void)
{
	char *path = g_build_filename(g_get_user_runtime_dir(), "tinyhat-autobluetooth.lock", NULL);
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	g_free(path);
	return fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) != 0;
}

static gboolean have_mouse(void)
{
	return have_input(FALSE);
}

static gboolean have_adapter(void)
{
	for (int i = 0; i < 10; i++) {
		GDir *dir = g_dir_open("/sys/class/bluetooth", 0, NULL);
		gboolean found = FALSE;
		const char *name;
		if (dir) {
			while (!found && (name = g_dir_read_name(dir)))
				found = g_str_has_prefix(name, "hci") && !strchr(name, ':');
			g_dir_close(dir);
		}
		if (found)
			return TRUE;
		g_usleep(500000);
	}
	return FALSE;
}

static gboolean have_mouse_or_keyboard(void)
{
	return have_input(TRUE);
}

static int kind_of(const char *icon)
{
	if (!icon)
		return -1;
	if (!strcmp(icon, "input-mouse") || !strcmp(icon, "input-tablet"))
		return Mouse;
	if (!strcmp(icon, "input-keyboard"))
		return Keyboard;
	if (!strcmp(icon, "input-gaming"))
		return Gamepad;
	if (!strcmp(icon, "audio-headset") || !strcmp(icon, "audio-headphones"))
		return Headset;
	return -1;
}

static int slot_of(const char *path)
{
	for (int k = 0; k < Kinds; k++)
		if (slots[k].path && !strcmp(slots[k].path, path))
			return k;
	return -1;
}

static void say(const char *text)
{
	g_strlcpy(message, text, sizeof message);
}

static gboolean close_window(gpointer data)
{
	if (win)
		gtk_window_destroy(GTK_WINDOW(win));
	return G_SOURCE_REMOVE;
}

static void quit_later(void)
{
	g_timeout_add_seconds(4, close_window, NULL);
}

static void finish(const char *text)
{
	if (finished)
		return;
	finished = TRUE;
	code[0] = '\0';
	say(text);
	burst = 1;
	if (bus && adapter)
		g_dbus_connection_call(bus, BLUEZ, adapter, ADAPTER_IFACE, "StopDiscovery", NULL, NULL,
			G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
	quit_later();
}

static gboolean switch_audio(gpointer data)
{
	char *mac = data, *out = NULL;
	static int tries;
	gboolean done = FALSE;
	if (g_spawn_command_line_sync("wpctl status -n", &out, NULL, NULL, NULL) && out) {
		char **lines = g_strsplit(out, "\n", -1);
		for (char **l = lines; *l && !done; l++) {
			if (!strstr(*l, "bluez_output.") || !strstr(*l, mac))
				continue;
			char *p = *l;
			while (*p && !g_ascii_isdigit(*p))
				p++;
			char *end;
			long id = strtol(p, &end, 10);
			if (end != p && *end == '.') {
				char *cmd = g_strdup_printf("wpctl set-default %ld", id);
				done = g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL);
				g_free(cmd);
			}
		}
		g_strfreev(lines);
	}
	g_free(out);
	if (done || ++tries > 20) {
		if (done)
			say("The sound now plays through the headset");
		tries = 0;
		g_free(mac);
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void connected(int k)
{
	slots[k].state = Connected;
	slots[k].flash = 1;
	burst = 1;
	char *text = g_strdup_printf("%s connected", slots[k].name);
	say(text);
	g_free(text);
	if (k == Headset && bus) {
		GVariant *r = g_dbus_connection_call_sync(bus, BLUEZ, slots[k].path, "org.freedesktop.DBus.Properties", "Get",
			g_variant_new("(ss)", DEVICE_IFACE, "Address"), G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
		if (r) {
			GVariant *v;
			g_variant_get(r, "(v)", &v);
			char *mac = g_strdup(g_variant_get_string(v, NULL));
			g_strdelimit(mac, ":", '_');
			g_timeout_add_seconds(1, switch_audio, mac);
			g_variant_unref(v);
			g_variant_unref(r);
		}
	}
	if (k == Mouse)
		finish("All set! Your mouse is connected");
}

static void give_up(int k, const char *why)
{
	char *text = g_strdup_printf("Could not connect %s: %s", slots[k].name, why);
	say(text);
	g_free(text);
	g_hash_table_add(seen, g_strdup(slots[k].path));
	g_clear_pointer(&slots[k].path, g_free);
	g_clear_pointer(&slots[k].name, g_free);
	slots[k].state = Waiting;
	code[0] = '\0';
}

static void connect_done(GObject *src, GAsyncResult *res, gpointer data)
{
	char *path = data;
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	int k = slot_of(path);
	if (k >= 0) {
		if (r)
			connected(k);
		else
			give_up(k, err->message);
	}
	if (r)
		g_variant_unref(r);
	g_clear_error(&err);
	g_free(path);
}

static void connect_device(const char *path)
{
	g_dbus_connection_call(bus, BLUEZ, path, "org.freedesktop.DBus.Properties", "Set",
		g_variant_new("(ssv)", DEVICE_IFACE, "Trusted", g_variant_new_boolean(TRUE)), NULL,
		G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
	g_dbus_connection_call(bus, BLUEZ, path, DEVICE_IFACE, "Connect", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 30000, NULL,
		connect_done, g_strdup(path));
}

static void pair_done(GObject *src, GAsyncResult *res, gpointer data)
{
	char *path = data;
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	int k = slot_of(path);
	code[0] = '\0';
	if (k >= 0) {
		if (r || (g_dbus_error_is_remote_error(err) && strstr(err->message, "AlreadyExists")))
			connect_device(path);
		else
			give_up(k, err->message);
	}
	if (r)
		g_variant_unref(r);
	g_clear_error(&err);
	g_free(path);
}

static void appeared(const char *path, GVariant *props)
{
	const char *icon = NULL, *alias = NULL;
	gboolean paired = FALSE;
	if (finished || g_hash_table_contains(seen, path) || slot_of(path) >= 0)
		return;
	g_variant_lookup(props, "Icon", "&s", &icon);
	g_variant_lookup(props, "Alias", "&s", &alias);
	g_variant_lookup(props, "Paired", "b", &paired);
	int k = kind_of(icon);
	if (k < 0 && icon)
		g_hash_table_add(seen, g_strdup(path));
	if (k < 0 || slots[k].path)
		return;
	slots[k].path = g_strdup(path);
	slots[k].name = g_strdup(alias && *alias ? alias : kindname[k]);
	slots[k].state = Pairing;
	slots[k].flash = 1;
	char *text = g_strdup_printf("Found %s, connecting...", slots[k].name);
	say(text);
	g_free(text);
	if (paired)
		connect_device(path);
	else
		g_dbus_connection_call(bus, BLUEZ, path, DEVICE_IFACE, "Pair", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 60000, NULL,
			pair_done, g_strdup(path));
}

static void on_added(GDBusConnection *c, const char *sender, const char *opath, const char *iface, const char *signal,
	GVariant *params, gpointer data)
{
	const char *path;
	GVariant *ifaces, *props;
	g_variant_get(params, "(&o@a{sa{sv}})", &path, &ifaces);
	if ((props = g_variant_lookup_value(ifaces, DEVICE_IFACE, G_VARIANT_TYPE("a{sv}")))) {
		gint16 rssi;
		if (g_variant_lookup(props, "RSSI", "n", &rssi))
			appeared(path, props);
		g_variant_unref(props);
	}
	g_variant_unref(ifaces);
}

static void on_changed(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
	GVariant *params, gpointer data)
{
	const char *which;
	GVariant *changed;
	g_variant_get(params, "(&s@a{sv}@as)", &which, &changed, NULL);
	gint16 rssi;
	if (!strcmp(which, DEVICE_IFACE) && g_variant_lookup(changed, "RSSI", "n", &rssi) && !g_hash_table_contains(seen, path)
		&& slot_of(path) < 0 && !finished) {
		GVariant *r = g_dbus_connection_call_sync(bus, BLUEZ, path, "org.freedesktop.DBus.Properties", "GetAll",
			g_variant_new("(s)", DEVICE_IFACE), G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
		if (r) {
			GVariant *props = g_variant_get_child_value(r, 0);
			appeared(path, props);
			g_variant_unref(props);
			g_variant_unref(r);
		}
	}
	g_variant_unref(changed);
}

static gboolean ours(const char *dev)
{
	return dev && slot_of(dev) >= 0;
}

static void agent_call(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
	GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
	const char *dev = NULL;
	if (!strcmp(method, "Release") || !strcmp(method, "Cancel")) {
		code[0] = '\0';
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "RequestPinCode")) {
		g_variant_get(params, "(&o)", &dev);
		g_snprintf(code, sizeof code, "%06u", g_random_int_range(0, 1000000));
		g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", code));
	} else if (!strcmp(method, "RequestPasskey")) {
		guint32 key = g_random_int_range(0, 1000000);
		g_snprintf(code, sizeof code, "%06u", key);
		g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", key));
	} else if (!strcmp(method, "DisplayPinCode")) {
		const char *pin;
		g_variant_get(params, "(&o&s)", &dev, &pin);
		g_strlcpy(code, pin, sizeof code);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "DisplayPasskey")) {
		guint32 key;
		guint16 typed;
		g_variant_get(params, "(&ouq)", &dev, &key, &typed);
		g_snprintf(code, sizeof code, "%06u", key);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "RequestConfirmation") || !strcmp(method, "RequestAuthorization")) {
		g_variant_get_child(params, 0, "&o", &dev);
		if (ours(dev))
			g_dbus_method_invocation_return_value(inv, NULL);
		else
			g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Rejected", "Not a device being set up");
	} else if (!strcmp(method, "AuthorizeService")) {
		g_variant_get_child(params, 0, "&o", &dev);
		if (ours(dev))
			g_dbus_method_invocation_return_value(inv, NULL);
		else
			g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Rejected", "Unknown device");
	} else {
		g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Rejected", "Not supported");
	}
}

static const char agent_xml[] =
	"<node><interface name='org.bluez.Agent1'>"
	"<method name='Release'/>"
	"<method name='RequestPinCode'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
	"<method name='DisplayPinCode'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='RequestPasskey'><arg type='o' direction='in'/><arg type='u' direction='out'/></method>"
	"<method name='DisplayPasskey'><arg type='o' direction='in'/><arg type='u' direction='in'/><arg type='q' direction='in'/></method>"
	"<method name='RequestConfirmation'><arg type='o' direction='in'/><arg type='u' direction='in'/></method>"
	"<method name='RequestAuthorization'><arg type='o' direction='in'/></method>"
	"<method name='AuthorizeService'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='Cancel'/>"
	"</interface></node>";

static gboolean start_bluetooth(void)
{
	static const GDBusInterfaceVTable vt = { agent_call, NULL, NULL, { 0 } };
	GVariant *r, *objs, *ifaces;
	const char *path;
	GVariantIter it;

	if (!(bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL)))
		return FALSE;
	r = g_dbus_connection_call_sync(bus, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL,
		G_VARIANT_TYPE("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
	if (!r)
		return FALSE;
	objs = g_variant_get_child_value(r, 0);
	g_variant_iter_init(&it, objs);
	while (g_variant_iter_next(&it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
		GVariant *dev = g_variant_lookup_value(ifaces, DEVICE_IFACE, G_VARIANT_TYPE("a{sv}"));
		GVariant *ad = g_variant_lookup_value(ifaces, ADAPTER_IFACE, G_VARIANT_TYPE("a{sv}"));
		if (ad && !adapter)
			adapter = g_strdup(path);
		gint16 rssi;
		if (dev && g_variant_lookup(dev, "RSSI", "n", &rssi))
			g_hash_table_add(seen, g_strdup(path));
		if (dev)
			g_variant_unref(dev);
		if (ad)
			g_variant_unref(ad);
		g_variant_unref(ifaces);
	}
	g_variant_unref(objs);
	g_variant_unref(r);
	if (!adapter)
		return FALSE;

	r = g_dbus_connection_call_sync(bus, BLUEZ, adapter, "org.freedesktop.DBus.Properties", "Set",
		g_variant_new("(ssv)", ADAPTER_IFACE, "Powered", g_variant_new_boolean(TRUE)), NULL, G_DBUS_CALL_FLAGS_NONE, 5000,
		NULL, NULL);
	if (r)
		g_variant_unref(r);

	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(agent_xml, NULL);
	agent_id = g_dbus_connection_register_object(bus, AGENT_PATH, info->interfaces[0], &vt, NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
	if (agent_id) {
		r = g_dbus_connection_call_sync(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
			g_variant_new("(os)", AGENT_PATH, "DisplayYesNo"), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
		if (r)
			g_variant_unref(r);
		r = g_dbus_connection_call_sync(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent",
			g_variant_new("(o)", AGENT_PATH), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
		if (r)
			g_variant_unref(r);
	}

	g_dbus_connection_signal_subscribe(bus, BLUEZ, "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", NULL, NULL,
		G_DBUS_SIGNAL_FLAGS_NONE, on_added, NULL, NULL);
	g_dbus_connection_signal_subscribe(bus, BLUEZ, "org.freedesktop.DBus.Properties", "PropertiesChanged", NULL,
		DEVICE_IFACE, G_DBUS_SIGNAL_FLAGS_NONE, on_changed, NULL, NULL);
	g_dbus_connection_call(bus, BLUEZ, adapter, ADAPTER_IFACE, "StartDiscovery", NULL, NULL, G_DBUS_CALL_FLAGS_NONE,
		5000, NULL, NULL, NULL);
	return TRUE;
}

static void stop_bluetooth(void)
{
	if (!bus)
		return;
	if (adapter && !finished)
		g_dbus_connection_call_sync(bus, BLUEZ, adapter, ADAPTER_IFACE, "StopDiscovery", NULL, NULL,
			G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
	if (agent_id) {
		g_dbus_connection_call_sync(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "UnregisterAgent",
			g_variant_new("(o)", AGENT_PATH), NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
		g_dbus_connection_unregister_object(bus, agent_id);
	}
}

static gboolean poll_mouse(gpointer data)
{
	if (!finished && !preview && have_mouse() && slots[Mouse].state != Pairing)
		finish("A mouse is connected. All set!");
	return finished ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}

static gboolean preview_step(gpointer data)
{
	static int step;
	switch (step++) {
	case 0:
		slots[Keyboard].path = g_strdup("/preview/keyboard");
		slots[Keyboard].name = g_strdup("Retro Keyboard");
		slots[Keyboard].state = Pairing;
		slots[Keyboard].flash = 1;
		g_strlcpy(code, "428517", sizeof code);
		say("Found Retro Keyboard, connecting...");
		break;
	case 1:
		code[0] = '\0';
		connected(Keyboard);
		break;
	case 2:
		slots[Headset].path = g_strdup("/preview/headset");
		slots[Headset].name = g_strdup("Pixel Buds");
		connected(Headset);
		break;
	case 3:
		slots[Mouse].path = g_strdup("/preview/mouse");
		slots[Mouse].name = g_strdup("Tiny Mouse");
		connected(Mouse);
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static gboolean reconnect_tick(gpointer data)
{
	static int waited;
	GMainLoop *loop = data;
	if (have_mouse_or_keyboard() || ++waited > 40) {
		g_main_loop_quit(loop);
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static gboolean reconnect_known_input(void)
{
	GDBusConnection *sys = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
	GVariant *r, *objs, *ifaces;
	GVariantIter it;
	const char *path;
	int found = 0;
	if (!sys)
		return FALSE;
	r = g_dbus_connection_call_sync(sys, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL,
		G_VARIANT_TYPE("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
	if (r) {
		objs = g_variant_get_child_value(r, 0);
		g_variant_iter_init(&it, objs);
		while (g_variant_iter_next(&it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
			GVariant *ad = g_variant_lookup_value(ifaces, ADAPTER_IFACE, G_VARIANT_TYPE("a{sv}"));
			GVariant *dev = g_variant_lookup_value(ifaces, DEVICE_IFACE, G_VARIANT_TYPE("a{sv}"));
			const char *icon = NULL;
			gboolean paired = FALSE;
			if (ad)
				g_dbus_connection_call(sys, BLUEZ, path, "org.freedesktop.DBus.Properties", "Set",
					g_variant_new("(ssv)", ADAPTER_IFACE, "Powered", g_variant_new_boolean(TRUE)), NULL,
					G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
			if (dev && g_variant_lookup(dev, "Icon", "&s", &icon) && (kind_of(icon) == Mouse || kind_of(icon) == Keyboard)
				&& g_variant_lookup(dev, "Paired", "b", &paired) && paired) {
				g_dbus_connection_call(sys, BLUEZ, path, DEVICE_IFACE, "Connect", NULL, NULL, G_DBUS_CALL_FLAGS_NONE,
					10000, NULL, NULL, NULL);
				found++;
			}
			if (ad)
				g_variant_unref(ad);
			if (dev)
				g_variant_unref(dev);
			g_variant_unref(ifaces);
		}
		g_variant_unref(objs);
		g_variant_unref(r);
	}
	if (found) {
		GMainLoop *loop = g_main_loop_new(NULL, FALSE);
		g_timeout_add(250, reconnect_tick, loop);
		g_main_loop_run(loop);
		g_main_loop_unref(loop);
	}
	g_object_unref(sys);
	return have_mouse_or_keyboard();
}

static void rgba(cairo_t *cr, guint32 rgb, double a)
{
	cairo_set_source_rgba(cr, (rgb >> 16 & 0xff) / 255.0, (rgb >> 8 & 0xff) / 255.0, (rgb & 0xff) / 255.0, a);
}

static void text_at(cairo_t *cr, const char *s, double size, double cx, double y, guint32 rgb, double a)
{
	cairo_text_extents_t e;
	cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, size);
	cairo_text_extents(cr, s, &e);
	if (fitw > 0 && e.width > fitw) {
		cairo_set_font_size(cr, size * fitw / e.width);
		cairo_text_extents(cr, s, &e);
	}
	rgba(cr, rgb, a);
	cairo_move_to(cr, round(cx - e.width / 2 - e.x_bearing), round(y));
	cairo_show_text(cr, s);
}

static void rune(cairo_t *cr, double cx, double cy, double s)
{
	cairo_set_line_width(cr, MAX(2, s / 7));
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_SQUARE);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
	cairo_move_to(cr, cx - s * 0.45, cy - s * 0.4);
	cairo_line_to(cr, cx + s * 0.45, cy + s * 0.35);
	cairo_line_to(cr, cx, cy + s * 0.8);
	cairo_line_to(cr, cx, cy - s * 0.8);
	cairo_line_to(cr, cx + s * 0.45, cy - s * 0.35);
	cairo_line_to(cr, cx - s * 0.45, cy + s * 0.4);
	cairo_stroke(cr);
}

static void draw(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer data)
{
	double cx = w / 2.0, cy = h * 0.4, R = MIN(w, h * 0.8) * 0.36, px = MAX(2, round(R / 60));
	rgba(cr, 0x1a1b26, 1);
	cairo_paint(cr);
	fitw = w * 0.94;

	for (int i = 0; i < 4; i++) {
		double p = fmod(now * 0.32 + i / 4.0, 1);
		cairo_set_line_width(cr, px);
		rgba(cr, 0x1a9e96, (1 - p) * 0.55);
		cairo_arc(cr, cx, cy, R * (0.15 + p * 0.95), 0, 2 * G_PI);
		cairo_stroke(cr);
	}
	if (!finished)
		for (int i = 0; i < 24; i++) {
			double ang = now * 1.6 - i * 0.035;
			cairo_set_line_width(cr, px * 1.5);
			rgba(cr, 0x7dcfff, 0.35 * (1 - i / 24.0));
			cairo_move_to(cr, cx, cy);
			cairo_line_to(cr, cx + cos(ang) * R * 1.05, cy + sin(ang) * R * 1.05);
			cairo_stroke(cr);
		}
	for (size_t i = 0; i < G_N_ELEMENTS(sparks); i++) {
		Spark *s = &sparks[i];
		double r = s->r * R, x = cx + cos(s->a) * r, y = cy + sin(s->a) * r;
		double tw = 0.5 + 0.5 * sin(now * 5 + s->twinkle), fade = MIN(1, s->r) * MIN(1, (s->r - 0.12) * 4);
		double size = px * (s->warm ? 2 : 1.5);
		rgba(cr, s->warm ? 0xe0af68 : 0xfdf6e3, MAX(0, fade) * (0.35 + 0.65 * tw));
		cairo_rectangle(cr, round(x / px) * px, round(y / px) * px, size, size);
		cairo_fill(cr);
	}

	double glow = 0.5 + 0.5 * sin(now * 3);
	rgba(cr, 0x1a9e96, 0.18 + 0.12 * glow + burst * 0.5);
	cairo_arc(cr, cx, cy, R * 0.24 + burst * R * 0.3, 0, 2 * G_PI);
	cairo_fill(cr);
	rgba(cr, finished ? 0x9ece6a : 0xfdf6e3, 1);
	rune(cr, cx, cy, R * 0.18);

	double sw = MIN(w / 4.4, 160), sh = h * 0.13, gap = (w - 4 * sw) / 5, sy = h * 0.78;
	for (int k = 0; k < Kinds; k++) {
		Slot *s = &slots[k];
		double x = gap + k * (sw + gap);
		guint32 edge = s->state == Connected ? 0x9ece6a : s->state == Pairing ? 0xe0af68 : 0x414868;
		double pulse = s->state == Pairing ? 0.5 + 0.5 * sin(now * 6) : 1;
		rgba(cr, edge, 0.15 + s->flash * 0.5);
		cairo_rectangle(cr, x, sy, sw, sh);
		cairo_fill(cr);
		cairo_set_line_width(cr, px);
		rgba(cr, edge, pulse);
		cairo_rectangle(cr, x + px / 2, sy + px / 2, sw - px, sh - px);
		cairo_stroke(cr);
		text_at(cr, kindname[k], sh * 0.28, x + sw / 2, sy + sh * 0.42, s->state == Waiting ? 0x7a82a8 : 0xfdf6e3, 1);
		const char *sub = s->state == Connected ? s->name : s->state == Pairing ? "connecting" : "waiting";
		char shortname[24];
		g_utf8_strncpy(shortname, sub, 14);
		text_at(cr, shortname, sh * 0.2, x + sw / 2, sy + sh * 0.78, s->state == Connected ? 0x9ece6a : 0x7a82a8, 1);
	}

	if (code[0]) {
		char line[64];
		g_snprintf(line, sizeof line, "Type %s on the keyboard, then Enter", code);
		text_at(cr, line, h * 0.05, cx, h * 0.72, 0xe0af68, 0.75 + 0.25 * glow);
	} else {
		text_at(cr, message, h * 0.04, cx, h * 0.72, 0xa9b1d6, 1);
	}
}

static gboolean tick(gpointer data)
{
	static gint64 last;
	gint64 t = g_get_monotonic_time();
	double dt = last ? (t - last) / 1e6 : 0;
	last = t;
	now += dt;
	burst = MAX(0, burst - dt * 0.8);
	for (int k = 0; k < Kinds; k++)
		slots[k].flash = MAX(0, slots[k].flash - dt * 0.7);
	for (size_t i = 0; i < G_N_ELEMENTS(sparks); i++) {
		Spark *s = &sparks[i];
		s->r -= s->speed * dt * (1 + burst * 6) * (finished ? -1.5 : 1);
		if (s->r < 0.12 || s->r > 1.4)
			spark_reset(s, FALSE);
	}
	if (area)
		gtk_widget_queue_draw(area);
	return G_SOURCE_CONTINUE;
}

static gboolean on_key(GtkEventControllerKey *c, guint key, guint code_, GdkModifierType mods, gpointer data)
{
	if (key == GDK_KEY_Escape) {
		gtk_window_destroy(GTK_WINDOW(win));
		return TRUE;
	}
	return FALSE;
}

static void activate(GtkApplication *app, gpointer data)
{
	if (win)
		return;
	if (!preview && !start_bluetooth())
		return;
	win = gtk_application_window_new(app);
	gtk_window_set_title(GTK_WINDOW(win), "Connect Bluetooth devices");
	gtk_window_set_default_size(GTK_WINDOW(win), 512, 384);
	area = gtk_drawing_area_new();
	g_object_add_weak_pointer(G_OBJECT(area), (gpointer *)&area);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw, NULL, NULL);
	g_timeout_add(80, tick, NULL);
	gtk_window_set_child(GTK_WINDOW(win), area);
	GtkEventController *keys = gtk_event_controller_key_new();
	g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), NULL);
	gtk_widget_add_controller(win, keys);
	for (size_t i = 0; i < G_N_ELEMENTS(sparks); i++)
		spark_reset(&sparks[i], TRUE);
	say("Looking for Bluetooth devices...");
	g_timeout_add_seconds(1, poll_mouse, NULL);
	if (preview)
		g_timeout_add(1800, preview_step, NULL);
	else
		g_timeout_add_seconds(600, close_window, NULL);
	gtk_window_present(GTK_WINDOW(win));
}

int main(int argc, char **argv)
{
	gboolean always = FALSE;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--preview"))
			preview = TRUE;
		else if (!strcmp(argv[i], "--always"))
			always = TRUE;
		else {
			g_printerr("usage: tinyhat-autobluetooth [--always | --preview]\n");
			return 2;
		}
	}
	if (!preview && already_running())
		return 0;
	if (!preview && !always && (have_mouse_or_keyboard() || !have_adapter() || reconnect_known_input()))
		return 0;
	seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	GtkApplication *app = gtk_application_new("org.tinyhat.AutoBluetooth", G_APPLICATION_NON_UNIQUE);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	int status = g_application_run(G_APPLICATION(app), 1, argv);
	stop_bluetooth();
	g_object_unref(app);
	return status;
}
