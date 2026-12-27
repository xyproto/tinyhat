#include <gtk/gtk.h>
#include <fcntl.h>
#include <linux/rfkill.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define VERSION "1.0.1"
#define BLUEZ "org.bluez"
#define ADAPTER_IFACE "org.bluez.Adapter1"
#define DEVICE_IFACE "org.bluez.Device1"
#define BATTERY_IFACE "org.bluez.Battery1"
#define AGENT_PATH "/org/tinyhat/tinytooth/agent"

static GtkApplication *app;
static GtkWidget *win, *stack, *power, *mine, *others, *mine_title, *others_box, *spinner, *scan_label, *off_label;
static GDBusObjectManager *om;
static GDBusConnection *bus;
static char *adapter_path;
static GHashTable *busy, *cancelled;
static guint agent_id, rebuild_id, status_id, watch_id;
static gboolean scanning, powered_off_by_user;
static int pending_power = -1;

static void rebuild(void);
static void register_agent(void);

static void refresh_status(void)
{
	char *argv[] = { "tinyhat-status", "--refresh", NULL };
	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

static gboolean status_later(gpointer data)
{
	status_id = 0;
	refresh_status();
	return G_SOURCE_REMOVE;
}

static void queue_status(void)
{
	if (!status_id)
		status_id = g_timeout_add(300, status_later, NULL);
}

static gboolean rfkill_unblock(void)
{
	struct rfkill_event ev = { 0 };
	int fd = open("/dev/rfkill", O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return FALSE;
	ev.op = RFKILL_OP_CHANGE_ALL;
	ev.type = RFKILL_TYPE_BLUETOOTH;
	ev.soft = 0;
	gboolean ok = write(fd, &ev, sizeof ev) == (ssize_t)sizeof ev;
	close(fd);
	return ok;
}

static gboolean has_hardware(void)
{
	GDir *d = g_dir_open("/sys/class/bluetooth", 0, NULL);
	const char *n;
	gboolean found = FALSE;
	while (d && (n = g_dir_read_name(d)))
		if (g_str_has_prefix(n, "hci") && !strchr(n, ':'))
			found = TRUE;
	if (d)
		g_dir_close(d);
	return found;
}

static GDBusProxy *iface_of(GDBusObject *o, const char *iface)
{
	return o ? G_DBUS_PROXY(g_dbus_object_get_interface(o, iface)) : NULL;
}

static GVariant *prop(GDBusProxy *p, const char *name)
{
	return p ? g_dbus_proxy_get_cached_property(p, name) : NULL;
}

static gboolean prop_bool(GDBusProxy *p, const char *name)
{
	GVariant *v = prop(p, name);
	gboolean b = v && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(v);
	if (v)
		g_variant_unref(v);
	return b;
}

static char *prop_str(GDBusProxy *p, const char *name)
{
	GVariant *v = prop(p, name);
	char *s = v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) ? g_variant_dup_string(v, NULL) : NULL;
	if (v)
		g_variant_unref(v);
	return s;
}

static int prop_int(GDBusProxy *p, const char *name, int fallback)
{
	GVariant *v = prop(p, name);
	int n = fallback;
	if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_INT16))
		n = g_variant_get_int16(v);
	else if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_BYTE))
		n = g_variant_get_byte(v);
	if (v)
		g_variant_unref(v);
	return n;
}

static GDBusProxy *adapter(void)
{
	if (!om || !adapter_path)
		return NULL;
	GDBusObject *o = g_dbus_object_manager_get_object(om, adapter_path);
	GDBusProxy *p = iface_of(o, ADAPTER_IFACE);
	if (o)
		g_object_unref(o);
	return p;
}

static void find_adapter(void)
{
	g_clear_pointer(&adapter_path, g_free);
	if (!om)
		return;
	GList *objs = g_dbus_object_manager_get_objects(om);
	for (GList *l = objs; l; l = l->next) {
		GDBusProxy *p = iface_of(l->data, ADAPTER_IFACE);
		if (p) {
			const char *path = g_dbus_object_get_object_path(l->data);
			if (!adapter_path || strcmp(path, adapter_path) < 0) {
				g_free(adapter_path);
				adapter_path = g_strdup(path);
			}
			g_object_unref(p);
		}
	}
	g_list_free_full(objs, g_object_unref);
}

static const char *friendly_error(const GError *err)
{
	char *remote = err ? g_dbus_error_get_remote_error(err) : NULL;
	const char *msg = err ? err->message : "Unknown error";
	static char buf[256];
	if (remote) {
		if (strstr(remote, "AuthenticationFailed") || strstr(remote, "AuthenticationRejected"))
			msg = "Pairing failed. Put the device in pairing mode and try again.";
		else if (strstr(remote, "AuthenticationCanceled"))
			msg = "Pairing was canceled.";
		else if (strstr(remote, "AuthenticationTimeout") || strstr(remote, "ConnectionAttemptFailed") || strstr(remote, "Failed"))
			msg = "The device did not answer. Make sure it is turned on, close by and not connected to another computer.";
		else if (strstr(remote, "AlreadyExists"))
			msg = "The device is already paired.";
		else if (strstr(remote, "Blocked") || strstr(remote, "NotReady"))
			msg = "Bluetooth is turned off or blocked.";
		else if (strstr(remote, "InProgress"))
			msg = "Already working on it, please wait.";
		else if (strstr(remote, "NoReply") || strstr(remote, "Timeout"))
			msg = "The device did not answer in time. Try again.";
		g_free(remote);
	} else if (err && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
		msg = "The device did not answer in time. Try again.";
	}
	g_strlcpy(buf, msg, sizeof buf);
	return buf;
}

static void alert(const char *title, const char *detail)
{
	GtkAlertDialog *d = gtk_alert_dialog_new("%s", title);
	if (detail)
		gtk_alert_dialog_set_detail(d, detail);
	gtk_alert_dialog_show(d, win ? GTK_WINDOW(win) : NULL);
	g_object_unref(d);
}

static void set_busy(const char *path, const char *what)
{
	if (what)
		g_hash_table_replace(busy, g_strdup(path), g_strdup(what));
	else
		g_hash_table_remove(busy, path);
	rebuild();
}

static void set_property(const char *path, const char *iface, const char *name, GVariant *value, GAsyncReadyCallback cb, gpointer data)
{
	g_dbus_connection_call(bus, BLUEZ, path, "org.freedesktop.DBus.Properties", "Set",
		g_variant_new("(ssv)", iface, name, value), NULL, G_DBUS_CALL_FLAGS_NONE, 10000, NULL, cb, data);
}

static void power_done(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	gboolean on = GPOINTER_TO_INT(data);
	if (r)
		g_variant_unref(r);
	if (pending_power == on)
		pending_power = -1;
	if (err) {
		alert(on ? "Could not turn Bluetooth on" : "Could not turn Bluetooth off", friendly_error(err));
		g_error_free(err);
	}
	queue_status();
	rebuild();
}

static void discovery_done(GObject *src, GAsyncResult *res, gpointer data);
static void stop_scan(void);

static void cancel_busy(gpointer key, gpointer value, gpointer data)
{
	const char *method = !g_strcmp0(value, "Pairing…") ? "CancelPairing" : "Disconnect";
	g_dbus_connection_call(bus, BLUEZ, key, DEVICE_IFACE, method, NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL,
		discovery_done, NULL);
}

static void cancel_clicked(GtkButton *b, gpointer data)
{
	const char *path = data;
	const char *doing = g_hash_table_lookup(busy, path);
	if (!doing)
		return;
	g_hash_table_add(cancelled, g_strdup(path));
	cancel_busy((gpointer)path, (gpointer)doing, NULL);
	set_busy(path, NULL);
}

static gboolean was_cancelled(const char *path)
{
	return g_hash_table_remove(cancelled, path);
}

static void set_power(gboolean on)
{
	if (!adapter_path)
		return;
	pending_power = on;
	powered_off_by_user = !on;
	if (on)
		rfkill_unblock();
	else {
		stop_scan();
		g_hash_table_foreach(busy, cancel_busy, NULL);
		g_hash_table_remove_all(busy);
	}
	rebuild();
	set_property(adapter_path, ADAPTER_IFACE, "Powered", g_variant_new_boolean(on), power_done, GINT_TO_POINTER(on));
}

static gboolean power_flipped(GtkSwitch *sw, gboolean state, gpointer data)
{
	GDBusProxy *a = adapter();
	gboolean now = prop_bool(a, "Powered");
	if (a)
		g_object_unref(a);
	if (now != state)
		set_power(state);
	return FALSE;
}

static void discovery_done(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r)
		g_variant_unref(r);
	if (err)
		g_error_free(err);
}

static void start_scan(void)
{
	GDBusProxy *a = adapter();
	gboolean powered = prop_bool(a, "Powered"), discovering = prop_bool(a, "Discovering");
	if (a)
		g_object_unref(a);
	if (!powered || pending_power == 0 || scanning || !win || !gtk_widget_get_visible(win))
		return;
	scanning = TRUE;
	if (!discovering)
		g_dbus_connection_call(bus, BLUEZ, adapter_path, ADAPTER_IFACE, "StartDiscovery", NULL, NULL,
			G_DBUS_CALL_FLAGS_NONE, 10000, NULL, discovery_done, NULL);
}

static void stop_scan(void)
{
	if (!scanning || !bus || !adapter_path)
		return;
	scanning = FALSE;
	g_dbus_connection_call(bus, BLUEZ, adapter_path, ADAPTER_IFACE, "StopDiscovery", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, 5000, NULL, discovery_done, NULL);
}

static void free_path(gpointer data, GClosure *c)
{
	g_free(data);
}

static void connect_done(GObject *src, GAsyncResult *res, gpointer data)
{
	char *path = data;
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r)
		g_variant_unref(r);
	set_busy(path, NULL);
	if (err) {
		if (!was_cancelled(path) && !powered_off_by_user)
			alert("Could not connect", friendly_error(err));
		g_error_free(err);
	}
	queue_status();
	g_free(path);
}

static void device_call(const char *path, const char *method, const char *busy_text, GAsyncReadyCallback cb, int timeout)
{
	set_busy(path, busy_text);
	g_dbus_connection_call(bus, BLUEZ, path, DEVICE_IFACE, method, NULL, NULL, G_DBUS_CALL_FLAGS_NONE, timeout, NULL, cb, g_strdup(path));
}

static void trust_done(GObject *src, GAsyncResult *res, gpointer data)
{
	char *path = data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	if (r)
		g_variant_unref(r);
	device_call(path, "Connect", "Connecting…", connect_done, 30000);
	g_free(path);
}

static void pair_done(GObject *src, GAsyncResult *res, gpointer data)
{
	char *path = data;
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r)
		g_variant_unref(r);
	if (err && !strstr(err->message, "AlreadyExists")) {
		set_busy(path, NULL);
		if (!was_cancelled(path) && !powered_off_by_user)
			alert("Could not pair", friendly_error(err));
		g_error_free(err);
		g_free(path);
		return;
	}
	if (err)
		g_error_free(err);
	set_busy(path, "Connecting…");
	set_property(path, DEVICE_IFACE, "Trusted", g_variant_new_boolean(TRUE), trust_done, path);
}

static void disconnect_done(GObject *src, GAsyncResult *res, gpointer data)
{
	char *path = data;
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r)
		g_variant_unref(r);
	set_busy(path, NULL);
	if (err) {
		if (!was_cancelled(path) && !powered_off_by_user)
			alert("Could not disconnect", friendly_error(err));
		g_error_free(err);
	}
	queue_status();
	g_free(path);
}

static void remove_done(GObject *src, GAsyncResult *res, gpointer data)
{
	char *path = data;
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r)
		g_variant_unref(r);
	set_busy(path, NULL);
	if (err) {
		alert("Could not forget the device", friendly_error(err));
		g_error_free(err);
	}
	queue_status();
	g_free(path);
}

static GDBusProxy *device(const char *path)
{
	GDBusObject *o = om ? g_dbus_object_manager_get_object(om, path) : NULL;
	GDBusProxy *p = iface_of(o, DEVICE_IFACE);
	if (o)
		g_object_unref(o);
	return p;
}

static void main_clicked(GtkButton *b, gpointer data)
{
	const char *path = data;
	GDBusProxy *d = device(path);
	if (!d)
		return;
	if (g_hash_table_contains(busy, path)) {
		g_object_unref(d);
		return;
	}
	if (prop_bool(d, "Connected"))
		device_call(path, "Disconnect", "Disconnecting…", disconnect_done, 15000);
	else if (prop_bool(d, "Paired")) {
		if (!prop_bool(d, "Trusted"))
			set_property(path, DEVICE_IFACE, "Trusted", g_variant_new_boolean(TRUE), discovery_done, NULL);
		device_call(path, "Connect", "Connecting…", connect_done, 30000);
	} else {
		register_agent();
		device_call(path, "Pair", "Pairing…", pair_done, 60000);
	}
	g_object_unref(d);
}

static void forget_answer(GObject *src, GAsyncResult *res, gpointer data)
{
	char *path = data;
	int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL);
	if (choice == 1 && adapter_path) {
		set_busy(path, "Forgetting…");
		g_dbus_connection_call(bus, BLUEZ, adapter_path, ADAPTER_IFACE, "RemoveDevice", g_variant_new("(o)", path), NULL,
			G_DBUS_CALL_FLAGS_NONE, 15000, NULL, remove_done, g_strdup(path));
	}
	g_free(path);
}

static void forget_clicked(GtkButton *b, gpointer data)
{
	const char *path = data;
	GDBusProxy *d = device(path);
	char *name = prop_str(d, "Alias");
	GtkAlertDialog *a = gtk_alert_dialog_new("Forget %s?", name ? name : "this device");
	gtk_alert_dialog_set_detail(a, "To use it again, put it in pairing mode and pair it here.");
	const char *buttons[] = { "Cancel", "Forget", NULL };
	gtk_alert_dialog_set_buttons(a, buttons);
	gtk_alert_dialog_set_cancel_button(a, 0);
	gtk_alert_dialog_set_default_button(a, 0);
	gtk_alert_dialog_choose(a, GTK_WINDOW(win), NULL, forget_answer, g_strdup(path));
	g_object_unref(a);
	g_free(name);
	if (d)
		g_object_unref(d);
}

static const char *themed(const char *name)
{
	static char plain[128];
	GtkIconTheme *t = gtk_icon_theme_get_for_display(gdk_display_get_default());
	if (!g_str_has_suffix(name, "-symbolic") || gtk_icon_theme_has_icon(t, name))
		return name;
	g_snprintf(plain, sizeof plain, "%.*s", (int)(strlen(name) - 9), name);
	if (gtk_icon_theme_has_icon(t, plain))
		return plain;
	if (g_str_has_prefix(name, "bluetooth") && gtk_icon_theme_has_icon(t, "bluetooth"))
		return "bluetooth";
	return name;
}

static const char *device_icon(const char *icon)
{
	if (!icon)
		return "bluetooth-active-symbolic";
	if (g_str_has_prefix(icon, "audio-headset") || g_str_has_prefix(icon, "audio-headphones"))
		return "audio-headphones-symbolic";
	if (g_str_has_prefix(icon, "audio"))
		return "audio-speakers-symbolic";
	if (g_str_has_prefix(icon, "input-gaming"))
		return "input-gaming-symbolic";
	if (g_str_has_prefix(icon, "input-keyboard"))
		return "input-keyboard-symbolic";
	if (g_str_has_prefix(icon, "input-mouse") || g_str_has_prefix(icon, "input-tablet"))
		return "input-mouse-symbolic";
	if (g_str_has_prefix(icon, "phone"))
		return "phone-symbolic";
	if (g_str_has_prefix(icon, "computer"))
		return "computer-symbolic";
	return "bluetooth-active-symbolic";
}

static GtkWidget *label(const char *text, const char *css)
{
	GtkWidget *l = gtk_label_new(text);
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
	if (css)
		gtk_widget_add_css_class(l, css);
	return l;
}

static GtkWidget *device_row(GDBusObject *o, GDBusProxy *d)
{
	const char *path = g_dbus_object_get_object_path(o);
	char *name = prop_str(d, "Alias"), *icon = prop_str(d, "Icon");
	gboolean paired = prop_bool(d, "Paired"), connected = prop_bool(d, "Connected");
	const char *doing = g_hash_table_lookup(busy, path);
	GDBusProxy *bat = iface_of(o, BATTERY_IFACE);
	int pct = prop_int(bat, "Percentage", -1);
	GString *sub = g_string_new(NULL);

	if (doing)
		g_string_append(sub, doing);
	else if (connected)
		g_string_append(sub, "Connected");
	else if (paired)
		g_string_append(sub, "Not connected");
	else
		g_string_append(sub, "Ready to pair");
	if (pct >= 0)
		g_string_append_printf(sub, " · Battery %d%%", pct);

	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	gtk_widget_set_margin_start(row, 12);
	gtk_widget_set_margin_end(row, 8);
	gtk_widget_set_margin_top(row, 8);
	gtk_widget_set_margin_bottom(row, 8);
	GtkWidget *img = gtk_image_new_from_icon_name(themed(device_icon(icon)));
	gtk_image_set_pixel_size(GTK_IMAGE(img), 24);
	gtk_box_append(GTK_BOX(row), img);
	GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	gtk_widget_set_hexpand(text, TRUE);
	gtk_box_append(GTK_BOX(text), label(name ? name : path, "heading"));
	gtk_box_append(GTK_BOX(text), label(sub->str, "dim-label"));
	gtk_box_append(GTK_BOX(row), text);
	if (doing) {
		GtkWidget *c = gtk_button_new_with_label("Cancel");
		gtk_widget_set_valign(c, GTK_ALIGN_CENTER);
		g_signal_connect_data(c, "clicked", G_CALLBACK(cancel_clicked), g_strdup(path), free_path, 0);
		gtk_box_append(GTK_BOX(row), c);
	} else {
		GtkWidget *b = gtk_button_new_with_label(connected ? "Disconnect" : paired ? "Connect" : "Pair");
		gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
		if (!connected)
			gtk_widget_add_css_class(b, "suggested-action");
		g_signal_connect_data(b, "clicked", G_CALLBACK(main_clicked), g_strdup(path), free_path, 0);
		gtk_box_append(GTK_BOX(row), b);
		if (paired) {
			GtkWidget *f = gtk_button_new_from_icon_name(themed("user-trash-symbolic"));
			gtk_widget_set_tooltip_text(f, "Forget this device");
			gtk_widget_set_valign(f, GTK_ALIGN_CENTER);
			gtk_widget_add_css_class(f, "flat");
			g_signal_connect_data(f, "clicked", G_CALLBACK(forget_clicked), g_strdup(path), free_path, 0);
			gtk_box_append(GTK_BOX(row), f);
		}
	}
	g_string_free(sub, TRUE);
	g_free(name);
	g_free(icon);
	if (bat)
		g_object_unref(bat);
	return row;
}

typedef struct {
	GDBusObject *o;
	GDBusProxy *d;
	gboolean connected;
	int rssi;
	gboolean random;
	char *name, *icon;
} Entry;

static gint by_entry(gconstpointer a, gconstpointer b)
{
	const Entry *x = *(Entry *const *)a, *y = *(Entry *const *)b;
	if (x->connected != y->connected)
		return x->connected ? -1 : 1;
	if (x->rssi != y->rssi)
		return y->rssi - x->rssi;
	return g_utf8_collate(x->name ? x->name : "", y->name ? y->name : "");
}

static void entry_free(gpointer p)
{
	Entry *e = p;
	g_object_unref(e->d);
	g_object_unref(e->o);
	g_free(e->name);
	g_free(e->icon);
	g_free(e);
}

static gboolean same_device(const Entry *a, const Entry *b)
{
	return a->name && *a->name && !g_strcmp0(a->name, b->name) && !g_strcmp0(a->icon, b->icon);
}

static void drop_duplicates(GPtrArray *list, GPtrArray *before)
{
	for (guint i = 0; i < list->len;) {
		Entry *e = g_ptr_array_index(list, i);
		gboolean dup = FALSE;
		for (guint j = 0; e->random && before && !dup && j < before->len; j++)
			dup = same_device(e, g_ptr_array_index(before, j));
		for (guint j = 0; e->random && !dup && j < i; j++)
			dup = same_device(e, g_ptr_array_index(list, j));
		if (dup)
			g_ptr_array_remove_index(list, i);
		else
			i++;
	}
}

static void clear_list(GtkWidget *list)
{
	GtkWidget *c;
	while ((c = gtk_widget_get_first_child(list)))
		gtk_list_box_remove(GTK_LIST_BOX(list), c);
}

static gboolean rebuild_now(gpointer data)
{
	rebuild_id = 0;
	if (!win)
		return G_SOURCE_REMOVE;
	if (!om || !g_dbus_object_manager_client_get_name_owner(G_DBUS_OBJECT_MANAGER_CLIENT(om))) {
		gtk_stack_set_visible_child_name(GTK_STACK(stack), has_hardware() ? "noservice" : "noadapter");
		gtk_widget_set_sensitive(power, FALSE);
		return G_SOURCE_REMOVE;
	}
	find_adapter();
	GDBusProxy *a = adapter();
	if (!a) {
		gtk_stack_set_visible_child_name(GTK_STACK(stack), "noadapter");
		gtk_widget_set_sensitive(power, FALSE);
		return G_SOURCE_REMOVE;
	}
	gboolean powered = pending_power >= 0 ? pending_power : prop_bool(a, "Powered");
	gtk_widget_set_sensitive(power, TRUE);
	if (gtk_switch_get_active(GTK_SWITCH(power)) != powered) {
		g_signal_handlers_block_by_func(power, power_flipped, NULL);
		gtk_switch_set_active(GTK_SWITCH(power), powered);
		gtk_switch_set_state(GTK_SWITCH(power), powered);
		g_signal_handlers_unblock_by_func(power, power_flipped, NULL);
	}
	g_object_unref(a);
	if (!powered) {
		scanning = FALSE;
		gtk_stack_set_visible_child_name(GTK_STACK(stack), "off");
		return G_SOURCE_REMOVE;
	}
	gtk_stack_set_visible_child_name(GTK_STACK(stack), "devices");
	start_scan();

	GPtrArray *known = g_ptr_array_new_with_free_func(entry_free), *nearby = g_ptr_array_new_with_free_func(entry_free);
	GList *objs = g_dbus_object_manager_get_objects(om);
	for (GList *l = objs; l; l = l->next) {
		GDBusProxy *d = iface_of(l->data, DEVICE_IFACE);
		if (!d)
			continue;
		GVariant *v = prop(d, "Adapter");
		const char *ad = v ? g_variant_get_string(v, NULL) : NULL;
		gboolean ours = ad && !g_strcmp0(ad, adapter_path);
		if (v)
			g_variant_unref(v);
		GVariant *nm = prop(d, "Name");
		gboolean paired = prop_bool(d, "Paired");
		if (!ours || (!paired && !nm)) {
			if (nm)
				g_variant_unref(nm);
			g_object_unref(d);
			continue;
		}
		if (nm)
			g_variant_unref(nm);
		Entry *e = g_new0(Entry, 1);
		e->o = g_object_ref(l->data);
		e->d = d;
		e->connected = prop_bool(d, "Connected");
		e->rssi = prop_int(d, "RSSI", -200);
		e->name = prop_str(d, "Alias");
		e->icon = prop_str(d, "Icon");
		char *at = prop_str(d, "AddressType");
		e->random = !g_strcmp0(at, "random");
		g_free(at);
		g_ptr_array_add(paired ? known : nearby, e);
	}
	g_list_free_full(objs, g_object_unref);
	g_ptr_array_sort(known, by_entry);
	g_ptr_array_sort(nearby, by_entry);
	drop_duplicates(known, NULL);
	drop_duplicates(nearby, known);

	clear_list(mine);
	clear_list(others);
	for (guint i = 0; i < known->len; i++) {
		Entry *e = g_ptr_array_index(known, i);
		gtk_list_box_append(GTK_LIST_BOX(mine), device_row(e->o, e->d));
	}
	for (guint i = 0; i < nearby->len; i++) {
		Entry *e = g_ptr_array_index(nearby, i);
		gtk_list_box_append(GTK_LIST_BOX(others), device_row(e->o, e->d));
	}
	gtk_widget_set_visible(mine_title, known->len > 0);
	gtk_widget_set_visible(mine, known->len > 0);
	gtk_widget_set_visible(others, nearby->len > 0);
	gtk_label_set_text(GTK_LABEL(scan_label), nearby->len ? "Put a device in pairing mode to see it here. "
		"For most gamepads, hold the pairing button until the light blinks fast."
		: "Looking for devices… Put a device in pairing mode. For most gamepads, hold the pairing button until the light blinks fast.");
	g_ptr_array_free(known, TRUE);
	g_ptr_array_free(nearby, TRUE);
	return G_SOURCE_REMOVE;
}

static gint64 rebuild_at;

static void rebuild_in(int ms)
{
	gint64 at = g_get_monotonic_time() + (gint64)ms * 1000;
	if (rebuild_id && at >= rebuild_at)
		return;
	if (rebuild_id)
		g_source_remove(rebuild_id);
	rebuild_at = at;
	rebuild_id = g_timeout_add(ms, rebuild_now, NULL);
}

static void rebuild(void)
{
	rebuild_in(120);
}

static gboolean only_noise(GVariant *changed, GStrv inv)
{
	static const char *noise[] = { "RSSI", "TxPower", "ManufacturerData", "ServiceData", "AdvertisingFlags",
		"AdvertisingData", NULL };
	GVariantIter it;
	const char *key;
	gboolean quiet = TRUE;
	g_variant_iter_init(&it, changed);
	while (quiet && g_variant_iter_next(&it, "{&sv}", &key, NULL))
		quiet = g_strv_contains(noise, key);
	for (int i = 0; quiet && inv && inv[i]; i++)
		quiet = g_strv_contains(noise, inv[i]);
	return quiet;
}

static void props_changed(GDBusObjectManagerClient *m, GDBusObjectProxy *o, GDBusProxy *p, GVariant *changed, GStrv inv, gpointer data)
{
	const char *iface = g_dbus_proxy_get_interface_name(p);
	if (g_variant_lookup_value(changed, "Connected", NULL) || g_variant_lookup_value(changed, "Powered", NULL))
		queue_status();
	if (!strcmp(iface, DEVICE_IFACE) && only_noise(changed, inv))
		rebuild_in(2000);
	else if (!strcmp(iface, DEVICE_IFACE) || !strcmp(iface, ADAPTER_IFACE) || !strcmp(iface, BATTERY_IFACE))
		rebuild();
}

static void objects_changed(GDBusObjectManager *m, GDBusObject *o, gpointer data)
{
	rebuild();
}

static void owner_changed(GObject *o, GParamSpec *ps, gpointer data)
{
	scanning = FALSE;
	rebuild();
}

typedef struct {
	GDBusMethodInvocation *inv;
	GtkWidget *entry, *dialog;
	gboolean passkey;
} Ask;

static char *device_name(const char *path)
{
	GDBusProxy *d = device(path);
	char *n = prop_str(d, "Alias");
	if (d)
		g_object_unref(d);
	return n ? n : g_strdup("The device");
}

static void confirm_answer(GObject *src, GAsyncResult *res, gpointer data)
{
	GDBusMethodInvocation *inv = data;
	int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL);
	if (choice == 1)
		g_dbus_method_invocation_return_value(inv, NULL);
	else
		g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Rejected", "Rejected by the user");
}

static void ask_confirm(GDBusMethodInvocation *inv, const char *title, const char *detail, const char *yes)
{
	GtkAlertDialog *a = gtk_alert_dialog_new("%s", title);
	gtk_alert_dialog_set_detail(a, detail);
	const char *buttons[] = { "Cancel", yes, NULL };
	gtk_alert_dialog_set_buttons(a, buttons);
	gtk_alert_dialog_set_cancel_button(a, 0);
	gtk_alert_dialog_set_default_button(a, 1);
	gtk_alert_dialog_choose(a, win ? GTK_WINDOW(win) : NULL, NULL, confirm_answer, inv);
	g_object_unref(a);
}

static void ask_done(Ask *k, gboolean ok)
{
	if (!k->inv)
		return;
	const char *text = gtk_editable_get_text(GTK_EDITABLE(k->entry));
	if (!ok || !*text)
		g_dbus_method_invocation_return_dbus_error(k->inv, "org.bluez.Error.Canceled", "Canceled by the user");
	else if (k->passkey)
		g_dbus_method_invocation_return_value(k->inv, g_variant_new("(u)", (guint32)g_ascii_strtoull(text, NULL, 10)));
	else
		g_dbus_method_invocation_return_value(k->inv, g_variant_new("(s)", text));
	k->inv = NULL;
	gtk_window_destroy(GTK_WINDOW(k->dialog));
}

static void ask_ok(GtkWidget *w, gpointer data)
{
	ask_done(data, TRUE);
}

static gboolean ask_close(GtkWindow *w, gpointer data)
{
	Ask *k = data;
	if (k->inv) {
		g_dbus_method_invocation_return_dbus_error(k->inv, "org.bluez.Error.Canceled", "Canceled by the user");
		k->inv = NULL;
	}
	return FALSE;
}

static void ask_free(gpointer data, GObject *gone)
{
	g_free(data);
}

static void ask_code(GDBusMethodInvocation *inv, const char *path, gboolean passkey)
{
	Ask *k = g_new0(Ask, 1);
	char *name = device_name(path);
	char *msg = g_strdup_printf("%s asks for a %s. It is often shown on the device, or written in its manual (try 0000 or 1234).",
		name, passkey ? "passkey" : "PIN code");
	k->inv = inv;
	k->passkey = passkey;
	k->dialog = gtk_window_new();
	gtk_window_set_title(GTK_WINDOW(k->dialog), "Pairing");
	gtk_window_set_modal(GTK_WINDOW(k->dialog), TRUE);
	if (win)
		gtk_window_set_transient_for(GTK_WINDOW(k->dialog), GTK_WINDOW(win));
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_widget_set_margin_start(box, 18);
	gtk_widget_set_margin_end(box, 18);
	gtk_widget_set_margin_top(box, 18);
	gtk_widget_set_margin_bottom(box, 18);
	GtkWidget *l = gtk_label_new(msg);
	gtk_label_set_wrap(GTK_LABEL(l), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(l), 40);
	gtk_box_append(GTK_BOX(box), l);
	k->entry = gtk_entry_new();
	if (passkey)
		gtk_entry_set_input_purpose(GTK_ENTRY(k->entry), GTK_INPUT_PURPOSE_DIGITS);
	g_signal_connect(k->entry, "activate", G_CALLBACK(ask_ok), k);
	gtk_box_append(GTK_BOX(box), k->entry);
	GtkWidget *b = gtk_button_new_with_label("Pair");
	gtk_widget_add_css_class(b, "suggested-action");
	gtk_widget_set_halign(b, GTK_ALIGN_END);
	g_signal_connect(b, "clicked", G_CALLBACK(ask_ok), k);
	gtk_box_append(GTK_BOX(box), b);
	gtk_window_set_child(GTK_WINDOW(k->dialog), box);
	g_signal_connect(k->dialog, "close-request", G_CALLBACK(ask_close), k);
	g_object_weak_ref(G_OBJECT(k->dialog), ask_free, k);
	gtk_window_present(GTK_WINDOW(k->dialog));
	g_free(msg);
	g_free(name);
}

static GtkAlertDialog *shown_code;

static void show_code(const char *path, const char *code)
{
	char *name = device_name(path);
	char *detail = g_strdup_printf("Type %s on %s, then press Enter on it.", code, name);
	if (shown_code)
		g_object_unref(shown_code);
	shown_code = gtk_alert_dialog_new("Pairing code: %s", code);
	gtk_alert_dialog_set_detail(shown_code, detail);
	gtk_alert_dialog_show(shown_code, win ? GTK_WINDOW(win) : NULL);
	g_free(detail);
	g_free(name);
}

static void agent_call(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
	GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
	const char *dev = NULL;
	if (!strcmp(method, "Release") || !strcmp(method, "Cancel")) {
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "RequestPinCode")) {
		g_variant_get(params, "(&o)", &dev);
		ask_code(inv, dev, FALSE);
	} else if (!strcmp(method, "RequestPasskey")) {
		g_variant_get(params, "(&o)", &dev);
		ask_code(inv, dev, TRUE);
	} else if (!strcmp(method, "DisplayPinCode")) {
		const char *pin;
		g_variant_get(params, "(&o&s)", &dev, &pin);
		show_code(dev, pin);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "DisplayPasskey")) {
		guint32 key;
		guint16 typed;
		g_variant_get(params, "(&ouq)", &dev, &key, &typed);
		if (typed == 0) {
			char code[16];
			g_snprintf(code, sizeof code, "%06u", key);
			show_code(dev, code);
		}
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "RequestConfirmation")) {
		guint32 key;
		g_variant_get(params, "(&ou)", &dev, &key);
		char *name = device_name(dev);
		char *detail = g_strdup_printf("Does %s show %06u?", name, key);
		ask_confirm(inv, "Confirm pairing", detail, "Pair");
		g_free(detail);
		g_free(name);
	} else if (!strcmp(method, "RequestAuthorization")) {
		g_variant_get(params, "(&o)", &dev);
		char *name = device_name(dev);
		char *detail = g_strdup_printf("%s wants to pair with this computer.", name);
		ask_confirm(inv, "Allow pairing?", detail, "Allow");
		g_free(detail);
		g_free(name);
	} else if (!strcmp(method, "AuthorizeService")) {
		g_variant_get(params, "(&o&s)", &dev, NULL);
		GDBusProxy *d = device(dev);
		gboolean known = prop_bool(d, "Paired") || prop_bool(d, "Trusted");
		if (d)
			g_object_unref(d);
		if (known)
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

static void agent_registered(GObject *src, GAsyncResult *res, gpointer data)
{
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	if (r)
		g_variant_unref(r);
	g_dbus_connection_call(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent",
		g_variant_new("(o)", AGENT_PATH), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, discovery_done, NULL);
}

static void register_agent(void)
{
	static const GDBusInterfaceVTable vt = { agent_call, NULL, NULL, { 0 } };
	GDBusNodeInfo *info;
	if (agent_id || !bus)
		return;
	info = g_dbus_node_info_new_for_xml(agent_xml, NULL);
	agent_id = g_dbus_connection_register_object(bus, AGENT_PATH, info->interfaces[0], &vt, NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
	if (!agent_id)
		return;
	g_dbus_connection_call(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
		g_variant_new("(os)", AGENT_PATH, "KeyboardDisplay"), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL,
		agent_registered, NULL);
}

static void bluez_appeared(GDBusConnection *c, const char *name, const char *owner, gpointer data)
{
	if (agent_id) {
		g_dbus_connection_unregister_object(bus, agent_id);
		agent_id = 0;
		register_agent();
	}
	rebuild();
}

static gboolean small_screen(void)
{
	GdkRectangle area = { 0 };
	GdkMonitor *m = g_list_model_get_item(gdk_display_get_monitors(gdk_display_get_default()), 0);
	if (!m)
		return FALSE;
	gdk_monitor_get_geometry(m, &area);
	g_object_unref(m);
	return area.width < 480 || area.height < 400;
}

static GtkWidget *message_page(const char *icon, const char *title, const char *text, GtkWidget *extra)
{
	gboolean small = small_screen();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, small ? 4 : 10);
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_start(box, small ? 8 : 24);
	gtk_widget_set_margin_end(box, small ? 8 : 24);
	GtkWidget *img = gtk_image_new_from_icon_name(themed(icon));
	gtk_image_set_pixel_size(GTK_IMAGE(img), small ? 32 : 64);
	gtk_widget_add_css_class(img, "dim-label");
	gtk_box_append(GTK_BOX(box), img);
	GtkWidget *t = gtk_label_new(title);
	gtk_label_set_wrap(GTK_LABEL(t), TRUE);
	gtk_label_set_justify(GTK_LABEL(t), GTK_JUSTIFY_CENTER);
	gtk_widget_add_css_class(t, small ? "heading" : "title-2");
	gtk_box_append(GTK_BOX(box), t);
	GtkWidget *l = gtk_label_new(text);
	gtk_label_set_wrap(GTK_LABEL(l), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(l), 40);
	gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
	gtk_widget_add_css_class(l, "dim-label");
	gtk_box_append(GTK_BOX(box), l);
	if (extra)
		gtk_box_append(GTK_BOX(box), extra);
	return box;
}

static void turn_on_clicked(GtkButton *b, gpointer data)
{
	set_power(TRUE);
}

static void service_started(GObject *process, GAsyncResult *res, gpointer button)
{
	gtk_widget_set_sensitive(GTK_WIDGET(button), TRUE);
	if (!g_subprocess_wait_check_finish(G_SUBPROCESS(process), res, NULL)) {
		char *argv[] = { "tinyhat-notice", "Bluetooth could not be started", "5", NULL };
		g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
	}
	g_object_unref(button);
}

static void start_clicked(GtkButton *b, gpointer data)
{
	const char *argv[] = { "doas", "-n", "systemctl", "start", "bluetooth.service", NULL };
	GSubprocess *p = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
	if (!p)
		return;
	gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
	g_subprocess_wait_check_async(p, NULL, service_started, g_object_ref(b));
	g_object_unref(p);
}

static GtkWidget *section_title(const char *text)
{
	GtkWidget *l = label(text, "heading");
	gtk_widget_set_margin_top(l, 12);
	gtk_widget_set_margin_bottom(l, 4);
	return l;
}

static GtkWidget *new_list(void)
{
	GtkWidget *l = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(l), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(l, "boxed-list");
	return l;
}

static gboolean window_closed(GtkWindow *w, gpointer data)
{
	stop_scan();
	return FALSE;
}

static void activate(GtkApplication *a, gpointer data)
{
	if (win) {
		gtk_window_present(GTK_WINDOW(win));
		return;
	}
	win = gtk_application_window_new(a);
	gtk_window_set_title(GTK_WINDOW(win), "Tiny Tooth");
	gtk_window_set_default_size(GTK_WINDOW(win), 440, 520);
	g_signal_connect(win, "close-request", G_CALLBACK(window_closed), NULL);

	GtkWidget *header = gtk_header_bar_new();
	GtkWidget *title = gtk_label_new("Bluetooth");
	gtk_widget_add_css_class(title, "title");
	gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), title);
	power = gtk_switch_new();
	gtk_widget_set_valign(power, GTK_ALIGN_CENTER);
	gtk_widget_set_tooltip_text(power, "Turn Bluetooth on or off");
	g_signal_connect(power, "state-set", G_CALLBACK(power_flipped), NULL);
	gtk_header_bar_pack_start(GTK_HEADER_BAR(header), power);
	gtk_window_set_titlebar(GTK_WINDOW(win), header);

	stack = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);

	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	gtk_widget_set_margin_start(content, 14);
	gtk_widget_set_margin_end(content, 14);
	gtk_widget_set_margin_bottom(content, 14);
	mine_title = section_title("My devices");
	gtk_box_append(GTK_BOX(content), mine_title);
	mine = new_list();
	gtk_box_append(GTK_BOX(content), mine);
	others_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_append(GTK_BOX(others_box), section_title("Other devices"));
	spinner = gtk_label_new("Searching…");
	gtk_widget_add_css_class(spinner, "dim-label");
	gtk_widget_set_margin_top(spinner, 8);
	gtk_box_append(GTK_BOX(others_box), spinner);
	gtk_box_append(GTK_BOX(content), others_box);
	scan_label = label("", "dim-label");
	gtk_label_set_wrap(GTK_LABEL(scan_label), TRUE);
	gtk_label_set_ellipsize(GTK_LABEL(scan_label), PANGO_ELLIPSIZE_NONE);
	gtk_widget_set_margin_bottom(scan_label, 6);
	gtk_box_append(GTK_BOX(content), scan_label);
	others = new_list();
	gtk_box_append(GTK_BOX(content), others);
	GtkWidget *scroll = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), content);
	gtk_stack_add_named(GTK_STACK(stack), scroll, "devices");

	GtkWidget *on = gtk_button_new_with_label("Turn on");
	gtk_widget_add_css_class(on, "suggested-action");
	gtk_widget_set_halign(on, GTK_ALIGN_CENTER);
	g_signal_connect(on, "clicked", G_CALLBACK(turn_on_clicked), NULL);
	off_label = message_page("bluetooth-disabled-symbolic", "Bluetooth is off", "Turn it on to use wireless gamepads, headphones, keyboards and mice.", on);
	gtk_stack_add_named(GTK_STACK(stack), off_label, "off");
	gtk_stack_add_named(GTK_STACK(stack), message_page("bluetooth-hardware-disabled-symbolic", "No Bluetooth adapter",
		has_hardware() ? "The adapter is there, but the Bluetooth service does not see it yet." :
		"This computer has no Bluetooth adapter. A small USB Bluetooth adapter works fine.", NULL), "noadapter");
	GtkWidget *start = gtk_button_new_with_label("Start Bluetooth");
	gtk_widget_add_css_class(start, "suggested-action");
	gtk_widget_set_halign(start, GTK_ALIGN_CENTER);
	g_signal_connect(start, "clicked", G_CALLBACK(start_clicked), NULL);
	gtk_stack_add_named(GTK_STACK(stack), message_page("bluetooth-disabled-symbolic", "Bluetooth is not running",
		"Start it to use wireless gamepads, headphones, keyboards and mice.", start), "noservice");
	gtk_window_set_child(GTK_WINDOW(win), stack);

	if (om) {
		g_signal_connect(om, "object-added", G_CALLBACK(objects_changed), NULL);
		g_signal_connect(om, "object-removed", G_CALLBACK(objects_changed), NULL);
		g_signal_connect(om, "interface-added", G_CALLBACK(objects_changed), NULL);
		g_signal_connect(om, "interface-removed", G_CALLBACK(objects_changed), NULL);
		g_signal_connect(om, "interface-proxy-properties-changed", G_CALLBACK(props_changed), NULL);
		g_signal_connect(om, "notify::name-owner", G_CALLBACK(owner_changed), NULL);
	}
	if (bus)
		watch_id = g_bus_watch_name_on_connection(bus, BLUEZ, G_BUS_NAME_WATCHER_FLAGS_NONE, bluez_appeared, NULL, NULL, NULL);
	rebuild_now(NULL);
	gtk_window_present(GTK_WINDOW(win));
}

static gboolean connect_bus(GError **err)
{
	bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, err);
	if (!bus)
		return FALSE;
	om = g_dbus_object_manager_client_new_sync(bus, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_NONE, BLUEZ, "/", NULL, NULL, NULL, NULL, err);
	return om != NULL;
}

static int toggle(void)
{
	GError *err = NULL;
	if (!connect_bus(&err)) {
		fprintf(stderr, "tiny-tooth: %s\n", err ? err->message : "no system bus");
		return 1;
	}
	find_adapter();
	GDBusProxy *a = adapter();
	if (!a) {
		char *argv[] = { "tinyhat-notice", "No Bluetooth adapter was found", "4", NULL };
		g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
		return 1;
	}
	gboolean on = !prop_bool(a, "Powered");
	g_object_unref(a);
	if (on)
		rfkill_unblock();
	GVariant *r = g_dbus_connection_call_sync(bus, BLUEZ, adapter_path, "org.freedesktop.DBus.Properties", "Set",
		g_variant_new("(ssv)", ADAPTER_IFACE, "Powered", g_variant_new_boolean(on)), NULL, G_DBUS_CALL_FLAGS_NONE, 10000, NULL, &err);
	if (r)
		g_variant_unref(r);
	char *argv[] = { "tinyhat-notice", (char *)(err ? friendly_error(err) : on ? "Bluetooth is on" : "Bluetooth is off"), "3", NULL };
	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
	refresh_status();
	if (err) {
		fprintf(stderr, "tiny-tooth: %s\n", err->message);
		g_error_free(err);
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 2 && (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-v"))) {
		puts("tiny-tooth " VERSION);
		return 0;
	}
	if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
		puts("Usage: tiny-tooth [--toggle | --version | --help]\n"
			"Pair, connect and forget Bluetooth devices. --toggle turns Bluetooth on or off.");
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "--toggle"))
		return toggle();
	if (argc > 1) {
		fprintf(stderr, "tiny-tooth: unknown argument %s, see tiny-tooth --help\n", argv[1]);
		return 2;
	}
	GError *err = NULL;
	busy = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	cancelled = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	if (!connect_bus(&err)) {
		fprintf(stderr, "tiny-tooth: %s\n", err ? err->message : "no system bus");
		g_clear_error(&err);
	}
	app = gtk_application_new("org.tinyhat.TinyTooth", G_APPLICATION_DEFAULT_FLAGS);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	int status = g_application_run(G_APPLICATION(app), 1, argv);
	stop_scan();
	if (bus && agent_id) {
		GVariant *r = g_dbus_connection_call_sync(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "UnregisterAgent",
			g_variant_new("(o)", AGENT_PATH), NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
		if (r)
			g_variant_unref(r);
	}
	if (watch_id)
		g_bus_unwatch_name(watch_id);
	g_object_unref(app);
	return status;
}
