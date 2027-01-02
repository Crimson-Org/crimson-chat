#include <gio/gunixfdlist.h>

#include "common/app/identity.h"
#include "voice/portal.h"

#define DESKTOP "org.freedesktop.portal.Desktop"
#define DESKTOP_PATH "/org/freedesktop/portal/desktop"
#define PORTALS "org.freedesktop.portal."
#define REQUEST PORTALS "Request"
#define SESSION PORTALS "Session"
#define REGISTRY "org.freedesktop.host.portal.Registry"

struct Portal {
	char *interface;
	PortalEvents events;
	gpointer data;
	PortalState state;
	/* What the desktop tells about it, by name. NULL until then */
	GVariant *numbers;
	gboolean is_known;
	/* Of its own, since the desktop takes the ID of the app only as the first thing on a connection, which GTK uses */
	GDBusConnection *connection;
	guint watch;
	/* Who waits for an answer, by the path that the desktop has for the question */
	GHashTable *waiting;
};

typedef struct {
	PortalAnswer answered;
	gpointer data;
} Waiting;

typedef struct {
	Portal *portal;
	char *path;
} Question;

typedef struct {
	PortalFile answered;
	gpointer data;
} FileQuestion;

static void watch_desktop(Portal *portal);


PortalState get_portal_state(const Portal *portal) {
	return portal->state;
}


guint get_portal_number(const Portal *portal, const char *name) {
	guint32 number = 0;

	if (portal->numbers)
		g_variant_lookup(portal->numbers, name, "u", &number);
	return number;
}


char *make_portal_token(void) {
	return g_strdup_printf("crimson%u", g_random_int());
}


static void set_state(Portal *portal, PortalState state) {
	if (portal->state == state)
		return;
	portal->state = state;
	portal->events.changed(portal->data);
}


static void answer_question(Portal *portal, const char *path, GVariant *results) {
	g_autofree Waiting *waiting = NULL;
	g_autofree char *known = NULL;
	g_auto(GVariantDict) dict = G_VARIANT_DICT_INIT(results);

	if (g_hash_table_steal_extended(portal->waiting, path, (gpointer *)&known, (gpointer *)&waiting))
		waiting->answered(results ? &dict : NULL, waiting->data);
}


/* The desktop sends its signals only to the connection that they are for */
static void follow_signal(GDBusConnection *connection, const char *sender, const char *path, const char *interface,
	const char *signal, GVariant *values, gpointer data) {
	const guint32 AGREED = 0;
	Portal *portal = data;
	guint32 response;

	if (g_str_equal(interface, portal->interface) && portal->events.heard) {
		portal->events.heard(signal, values, portal->data);
	} else if (g_str_equal(interface, REQUEST) && g_variant_is_of_type(values, G_VARIANT_TYPE("(ua{sv})"))) {
		g_autoptr(GVariant) results = NULL;
		g_variant_get(values, "(u@a{sv})", &response, &results);
		answer_question(portal, path, response == AGREED ? results : NULL);
	} else if (g_str_equal(interface, SESSION) && g_str_equal(signal, "Closed") && portal->events.closed) {
		portal->events.closed(path, portal->data);
	}
}


static void learn_numbers(GObject *object, GAsyncResult *result, gpointer data) {
	Portal *portal = data;
	g_autoptr(GVariant) answer = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, NULL);

	g_clear_pointer(&portal->numbers, g_variant_unref);
	if (answer)
		g_variant_get(answer, "(@a{sv})", &portal->numbers);
	set_state(portal, get_portal_number(portal, "version") == 0 ? PORTAL_MISSING
		: portal->is_known ? PORTAL_READY : PORTAL_UNKNOWN_APP);
}


static void follow_registration(GObject *object, GAsyncResult *result, gpointer data) {
	Portal *portal = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) answer = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, &error);
	g_autofree char *reason = error ? g_dbus_error_get_remote_error(error) : NULL;

	/* An older desktop has no such call, and finds the app by itself */
	portal->is_known = !reason || !g_str_has_prefix(reason, PORTALS "Error.");
	if (!portal->is_known)
		g_message("the desktop does not know the app: %s", error->message);
	g_dbus_connection_call(portal->connection, DESKTOP, DESKTOP_PATH, "org.freedesktop.DBus.Properties", "GetAll",
		g_variant_new("(s)", portal->interface), G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, -1, NULL,
		learn_numbers, portal);
}


static void follow_desktop(GDBusConnection *connection, const char *name, const char *owner, gpointer data) {
	g_dbus_connection_call(connection, DESKTOP, DESKTOP_PATH, REGISTRY, "Register",
		g_variant_new("(sa{sv})", get_application_identity()->id, NULL), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL,
		follow_registration, data);
}


/* It is started again, unless it never ran */
static void follow_lost_desktop(GDBusConnection *connection, const char *name, gpointer data) {
	Portal *portal = data;
	gboolean has_run = portal->state != PORTAL_STARTING;

	g_hash_table_remove_all(portal->waiting);
	set_state(portal, has_run ? PORTAL_STARTING : PORTAL_MISSING);
	if (has_run)
		watch_desktop(portal);
}


static void watch_desktop(Portal *portal) {
	if (portal->watch)
		g_bus_unwatch_name(portal->watch);
	portal->watch = g_bus_watch_name_on_connection(portal->connection, DESKTOP, G_BUS_NAME_WATCHER_FLAGS_AUTO_START,
		follow_desktop, follow_lost_desktop, portal, NULL);
}


static void follow_connection(GObject *object, GAsyncResult *result, gpointer data) {
	Portal *portal = data;
	g_autoptr(GError) error = NULL;

	portal->connection = g_dbus_connection_new_for_address_finish(result, &error);
	if (!portal->connection) {
		g_message("no connection to the desktop: %s", error->message);
		set_state(portal, PORTAL_MISSING);
		return;
	}
	g_dbus_connection_signal_subscribe(portal->connection, DESKTOP, NULL, NULL, NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
		follow_signal, portal, NULL);
	watch_desktop(portal);
}


Portal *open_portal(const char *name, const PortalEvents *events, gpointer data) {
	g_autofree char *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	Portal *portal = g_new0(Portal, 1);

	portal->interface = g_strconcat(PORTALS, name, NULL);
	portal->events = *events;
	portal->data = data;
	portal->waiting = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	portal->state = address ? PORTAL_STARTING : PORTAL_MISSING;
	if (address)
		g_dbus_connection_new_for_address(address,
			G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL,
			follow_connection, portal);
	return portal;
}


static void free_question(gpointer data) {
	Question *question = data;

	g_free(question->path);
	g_free(question);
}


/* One that started is answered by a signal later */
static void follow_question(GObject *object, GAsyncResult *result, gpointer data) {
	Question *question = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) answer = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, &error);

	if (!answer) {
		g_message("the desktop refused: %s", error->message);
		answer_question(question->portal, question->path, NULL);
	}
	free_question(question);
}


void ask_portal(Portal *portal, const char *method, GVariant *const *values, gsize count, GVariantDict *options,
	PortalAnswer answered, gpointer data) {
	g_autofree char *token = make_portal_token();
	g_autofree char *sender = g_strdelimit(g_strdup(g_dbus_connection_get_unique_name(portal->connection) + 1), ".", '_');
	GVariantBuilder all;
	Question *question = g_new(Question, 1);
	Waiting *waiting = g_new(Waiting, 1);

	*question = (Question){portal, g_strdup_printf(DESKTOP_PATH "/request/%s/%s", sender, token)};
	*waiting = (Waiting){answered, data};
	g_hash_table_insert(portal->waiting, g_strdup(question->path), waiting);
	g_variant_dict_insert(options, "handle_token", "s", token);
	g_variant_builder_init(&all, G_VARIANT_TYPE_TUPLE);
	for (gsize index = 0; index < count; index++)
		g_variant_builder_add_value(&all, values[index]);
	g_variant_builder_add_value(&all, g_variant_dict_end(options));
	g_dbus_connection_call(portal->connection, DESKTOP, DESKTOP_PATH, portal->interface, method,
		g_variant_builder_end(&all), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, follow_question, question);
}


static void follow_file(GObject *object, GAsyncResult *result, gpointer data) {
	g_autofree FileQuestion *question = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GUnixFDList) files = NULL;
	g_autoptr(GVariant) answer =
		g_dbus_connection_call_with_unix_fd_list_finish(G_DBUS_CONNECTION(object), &files, result, &error);
	gint32 place;
	int file = -1;

	if (answer) {
		g_variant_get(answer, "(h)", &place);
		file = files ? g_unix_fd_list_get(files, place, &error) : -1;
	}
	if (error)
		g_message("the desktop refused: %s", error->message);
	question->answered(file, question->data);
}


void ask_portal_file(Portal *portal, const char *method, GVariant *values, PortalFile answered, gpointer data) {
	FileQuestion *question = g_new(FileQuestion, 1);

	*question = (FileQuestion){answered, data};
	g_dbus_connection_call_with_unix_fd_list(portal->connection, DESKTOP, DESKTOP_PATH, portal->interface, method, values,
		G_VARIANT_TYPE("(h)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, follow_file, question);
}


void tell_portal(Portal *portal, const char *method, GVariant *values) {
	g_dbus_connection_call(portal->connection, DESKTOP, DESKTOP_PATH, portal->interface, method, values, NULL,
		G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}


void close_portal_session(Portal *portal, const char *path) {
	g_dbus_connection_call(portal->connection, DESKTOP, path, SESSION, "Close", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}
