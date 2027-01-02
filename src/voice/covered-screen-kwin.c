#include <gio/gio.h>

#include "common/app/data-files.h"
#include "voice/covered-screen.h"

/* KWin runs small scripts for other programs, and this one calls back with what it sees */
#define SCRIPT "scripts/kwin-covered-screen.js"
#define SCRIPT_NAME "crimson-chat-covered-screen"


static GDBusConnection *get_bus(void) {
	return g_application_get_dbus_connection(g_application_get_default());
}


static void call_kwin(const char *path, const char *interface, const char *method, GVariant *values, GAsyncReadyCallback next) {
	g_dbus_connection_call(get_bus(), "org.kde.KWin", path, interface, method, values, NULL, G_DBUS_CALL_FLAGS_NONE, -1,
		NULL, next, NULL);
}


static GVariant *finish_call(GObject *bus, GAsyncResult *result) {
	g_autoptr(GError) error = NULL;
	GVariant *answer = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), result, &error);

	if (!answer)
		g_message("KWin does not tell which window covers the screen: %s", error->message);
	return answer;
}


static void follow_run(GObject *bus, GAsyncResult *result, gpointer data) {
	g_autoptr(GVariant) answer = finish_call(bus, result);
}


static void run_script(GObject *bus, GAsyncResult *result, gpointer data) {
	g_autoptr(GVariant) answer = finish_call(bus, result);
	gint32 number;

	if (!answer)
		return;
	g_variant_get(answer, "(i)", &number);
	g_autofree char *path = g_strdup_printf("/Scripting/Script%d", number);
	call_kwin(path, "org.kde.kwin.Script", "run", NULL, follow_run);
}


static void load_script(GObject *bus, GAsyncResult *result, gpointer data) {
	g_autoptr(GVariant) answer = finish_call(bus, result);
	g_autofree char *file = find_data_file(SCRIPT), *path = file ? g_canonicalize_filename(file, NULL) : NULL;

	if (answer && path)
		call_kwin("/Scripting", "org.kde.kwin.Scripting", "loadScript", g_variant_new("(ss)", path, SCRIPT_NAME), run_script);
}


static void unload_script(GAsyncReadyCallback next) {
	call_kwin("/Scripting", "org.kde.kwin.Scripting", "unloadScript", g_variant_new("(s)", SCRIPT_NAME), next);
}


static void follow_quit(GApplication *application, gpointer data) {
	unload_script(NULL);
}


static GdkMonitor *find_screen(const char *connector) {
	GListModel *screens = gdk_display_get_monitors(gdk_display_get_default());

	for (guint index = 0; index < g_list_model_get_n_items(screens); index++) {
		g_autoptr(GdkMonitor) screen = g_list_model_get_item(screens, index);
		if (g_strcmp0(gdk_monitor_get_connector(screen), connector) == 0)
			return screen;
	}
	return NULL;
}


static void follow_call(GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *method,
	GVariant *values, GDBusMethodInvocation *invocation, gpointer data) {
	const char *connector;

	g_variant_get(values, "(&s)", &connector);
	report_covered_screen(find_screen(connector));
	g_dbus_method_invocation_return_value(invocation, NULL);
}


static void watch_kwin(void) {
	static const char INTERFACE[] = "<node><interface name='io.github.CrimsonOrg.CrimsonChat.CoveredScreen'>"
		"<method name='Tell'><arg type='s' name='screen' direction='in'/></method></interface></node>";
	static const GDBusInterfaceVTable CALLS = {.method_call = follow_call};
	g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(INTERFACE, NULL);

	if (!get_bus())
		return;
	g_dbus_connection_register_object(get_bus(), "/CoveredScreen", node->interfaces[0], &CALLS, NULL, NULL, NULL);
	g_signal_connect(g_application_get_default(), "shutdown", G_CALLBACK(follow_quit), NULL);
	/* One from before is still there when the app crashed */
	unload_script(load_script);
}


const WindowSource KWIN_WINDOWS = {.sign = "org_kde_plasma_shell", .watch = watch_kwin};
