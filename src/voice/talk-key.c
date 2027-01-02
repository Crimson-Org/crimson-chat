#include "app/preferences.h"
#include "lang/en.h"
#include "session/engine.h"
#include "voice/portal.h"
#include "voice/talk-key.h"

/* What the desktop remembers the key by */
#define KEY_ID "talk"
/* The first one where an app can open the desktop's settings of its keys */
#define VERSION_WITH_SETTINGS 2

typedef struct {
	Session *session;
	Portal *portal;
	/* How many rows show it */
	guint rows;
	/* What the desktop calls the session that has the key, or NULL, and whether the app waits for one */
	char *path;
	gboolean is_starting;
	/* The desktop has a place for the key in its settings, also when the user picked none */
	gboolean is_known;
	/* The user or the desktop said no, so only the user asks again */
	gboolean is_refused;
	char *name;
	gboolean is_down;
} TalkKey;

static TalkKey key;

static void start(void);


static gboolean has_call(void) {
	return key.session->call.state != CALL_NONE;
}


static gboolean is_wanted(void) {
	return get_preferences()->talk_way != TALK_WITH_VOICE && (key.rows > 0 || has_call());
}


static void set_down(gboolean is_down) {
	if (key.is_down == is_down)
		return;
	key.is_down = is_down;
	voice_set_key(key.session->engine, is_down);
	if (is_down && get_preferences()->talk_way == TALK_WHEN_SWITCHED && has_call())
		mute_call(key.session, !key.session->call.is_muted);
}


static void show_name(const char *name) {
	if (g_set_str(&key.name, name))
		report_call(key.session);
}


static void learn_key(GVariant *shortcuts) {
	GVariantIter iter;
	const char *id;
	GVariant *details;

	if (!shortcuts)
		return;
	g_variant_iter_init(&iter, shortcuts);
	while (g_variant_iter_loop(&iter, "(&s@a{sv})", &id, &details)) {
		const char *name = "";
		if (!g_str_equal(id, KEY_ID))
			continue;
		g_variant_lookup(details, "trigger_description", "&s", &name);
		key.is_known = TRUE;
		show_name(name[0] ? name : NULL);
	}
}


static void stop(void) {
	set_down(FALSE);
	if (key.path)
		close_portal_session(key.portal, key.path);
	g_clear_pointer(&key.path, g_free);
}


static GVariant *find_shortcuts(GVariantDict *results) {
	return g_variant_dict_lookup_value(results, "shortcuts", G_VARIANT_TYPE("a(sa{sv})"));
}


static void follow_bound(GVariantDict *results, gpointer data) {
	g_autoptr(GVariant) shortcuts = results ? find_shortcuts(results) : NULL;

	learn_key(shortcuts);
	/* A session takes a key only once, so the next try needs a new one */
	if (!results && key.path) {
		key.is_refused = TRUE;
		stop();
		start();
	}
}


/* Asks the user, unless the desktop knows the key already */
static void bind(void) {
	g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(NULL);
	GVariantBuilder shortcuts;
	GVariantDict details = G_VARIANT_DICT_INIT(NULL);

	g_variant_dict_insert(&details, "description", "s", TEXT_KEY_PURPOSE);
	g_variant_builder_init(&shortcuts, G_VARIANT_TYPE("a(sa{sv})"));
	g_variant_builder_add(&shortcuts, "(s@a{sv})", KEY_ID, g_variant_dict_end(&details));
	GVariant *const values[] = {
		g_variant_new_object_path(key.path), g_variant_builder_end(&shortcuts), g_variant_new_string(""),
	};
	ask_portal(key.portal, "BindShortcuts", values, G_N_ELEMENTS(values), &options, follow_bound, NULL);
}


static void follow_listed(GVariantDict *results, gpointer data) {
	g_autoptr(GVariant) shortcuts = results ? find_shortcuts(results) : NULL;

	learn_key(shortcuts);
	if (key.path && key.is_known && !key.is_refused)
		bind();
}


static void follow_started(GVariantDict *results, gpointer data) {
	g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(NULL);

	key.is_starting = FALSE;
	if (!results || !g_variant_dict_lookup(results, "session_handle", "s", &key.path))
		return;
	if (!is_wanted()) {
		stop();
		return;
	}
	GVariant *const values[] = {g_variant_new_object_path(key.path)};
	ask_portal(key.portal, "ListShortcuts", values, G_N_ELEMENTS(values), &options, follow_listed, NULL);
}


static void start(void) {
	g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(NULL);
	g_autofree char *token = make_portal_token();

	if (key.path || key.is_starting || get_portal_state(key.portal) != PORTAL_READY)
		return;
	key.is_starting = TRUE;
	g_variant_dict_insert(&options, "session_handle_token", "s", token);
	ask_portal(key.portal, "CreateSession", NULL, 0, &options, follow_started, NULL);
}


/* The desktop forgot the key, and nobody knows whether the user still holds it */
static void follow_portal(gpointer data) {
	gboolean was_muted_by_key = key.is_down && get_preferences()->talk_way == TALK_UNLESS_HELD && has_call();

	g_clear_pointer(&key.path, g_free);
	key.is_starting = FALSE;
	set_down(FALSE);
	if (was_muted_by_key)
		mute_call(key.session, TRUE);
	follow_talk_key(key.session);
	report_call(key.session);
}


static void follow_closed(const char *path, gpointer data) {
	if (g_strcmp0(path, key.path) == 0)
		follow_portal(data);
}


static void follow_heard(const char *signal, GVariant *values, gpointer data) {
	g_autoptr(GVariant) path = g_variant_get_child_value(values, 0);

	/* One of a session that ended just now */
	if (!key.path || !g_str_equal(g_variant_get_string(path, NULL), key.path))
		return;
	if (g_str_equal(signal, "ShortcutsChanged")) {
		g_autoptr(GVariant) shortcuts = g_variant_get_child_value(values, 1);
		learn_key(shortcuts);
	} else if (g_str_equal(signal, "Activated") || g_str_equal(signal, "Deactivated")) {
		set_down(g_str_equal(signal, "Activated"));
	}
}


void follow_talk_key(Session *session) {
	const PortalEvents EVENTS = {.changed = follow_portal, .heard = follow_heard, .closed = follow_closed};

	key.session = session;
	if (!is_wanted()) {
		if (key.path)
			stop();
		return;
	}
	if (!key.portal)
		key.portal = open_portal("GlobalShortcuts", &EVENTS, NULL);
	start();
}


void hold_talk_key(Session *session) {
	key.rows++;
	follow_talk_key(session);
}


void release_talk_key(Session *session) {
	key.rows--;
	follow_talk_key(session);
}


const char *get_talk_key(void) {
	return key.name;
}


gboolean is_talk_key_down(void) {
	return key.is_down;
}


static const char *find_refusal(void) {
	PortalState state = key.portal ? get_portal_state(key.portal) : PORTAL_STARTING;

	return state == PORTAL_MISSING ? TEXT_KEY_NOT_OFFERED : state == PORTAL_UNKNOWN_APP ? TEXT_KEY_NEEDS_INSTALL : NULL;
}


const char *find_key_hurdle(void) {
	const char *refusal = find_refusal();

	if (refusal)
		return refusal;
	if (key.is_known && get_portal_number(key.portal, "version") < VERSION_WITH_SETTINGS)
		return TEXT_KEY_IN_SYSTEM;
	return NULL;
}


gboolean can_choose_talk_key(void) {
	return key.path && !find_key_hurdle();
}


void choose_talk_key(GtkWidget *widget) {
	g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(NULL);
	g_autoptr(GdkAppLaunchContext) context = gdk_display_get_app_launch_context(gtk_widget_get_display(widget));
	g_autofree char *token = g_app_launch_context_get_startup_notify_id(G_APP_LAUNCH_CONTEXT(context), NULL, NULL);

	if (!key.is_known || key.is_refused) {
		key.is_refused = FALSE;
		bind();
		return;
	}
	if (token)
		g_variant_dict_insert(&options, "activation_token", "s", token);
	tell_portal(key.portal, "ConfigureShortcuts", g_variant_new("(os@a{sv})", key.path, "", g_variant_dict_end(&options)));
}


char *describe_talk_key(const Session *session) {
	TalkWay way = get_preferences()->talk_way;

	if (way == TALK_WITH_VOICE)
		return NULL;
	if (find_refusal())
		return g_strdup(find_refusal());
	if (!key.name)
		return g_strdup(TEXT_NO_KEY);
	return g_strdup_printf(way == TALK_WHILE_HELD ? TEXT_HOLD_TO_TALK : way == TALK_UNLESS_HELD ? TEXT_HOLD_TO_MUTE
		: session->call.is_muted ? TEXT_PRESS_TO_TALK : TEXT_PRESS_TO_MUTE, key.name);
}
