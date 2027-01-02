#include <gdk/wayland/gdkwayland.h>
#include <glib/gstdio.h>

#include "app/preferences.h"
#include "lang/en.h"
#include "session/engine.h"
#include "voice/computer-sound.h"
#include "voice/film.h"
#include "voice/portal.h"
#include "voice/screen.h"

/* Where the pictures of a screen come from, which needs the PipeWire plugin of GStreamer */
#define SOURCE "pipewiresrc"

static struct {
	Session *session;
	Portal *portal;
	gboolean is_asking;
	/* Each question has a number, so what comes of one that was given up is told apart */
	guint number;
	/* What the question is over, as the desktop knows it, or NULL for both */
	GdkToplevel *window;
	char *handle;
	/* What the desktop calls the session that may see the screen, or NULL */
	char *path;
	/* What the user picked */
	GVariant *picked;
	Film *film;
	gboolean is_seen;
	/* NULL while the others do not hear it */
	ComputerSound *sound;
} screen;


static gboolean is_given_up(gpointer number) {
	return GPOINTER_TO_UINT(number) != screen.number;
}


static void release_window(void) {
	if (screen.handle)
		gdk_wayland_toplevel_drop_exported_handle(screen.window, screen.handle);
	g_clear_pointer(&screen.handle, g_free);
	g_clear_object(&screen.window);
}


static void tell_user(const char *notice) {
	const Session *session = screen.session;

	if (session->events->notice)
		session->events->notice(screen.session, notice, NULL, session->data);
}


static void tell_engine(const char *scene, gboolean is_on) {
	engine_send(screen.session->engine, g_variant_new_parsed("{'command': <'show'>, 'scene': <%s>, 'is-on': <%b>}", scene,
		is_on));
}


static void set_heard(gboolean is_heard) {
	if (is_heard == is_screen_heard())
		return;
	if (is_heard && !(screen.sound = open_computer_sound(screen.session->engine))) {
		tell_user(TEXT_SOUND_NOT_SHARED);
		return;
	}
	if (!is_heard)
		g_clear_pointer(&screen.sound, close_computer_sound);
	tell_engine("screen-sound", is_heard);
}


static void set_seen(gboolean is_seen) {
	screen.is_seen = is_seen;
	tell_engine("screen", is_seen);
	set_heard(is_seen && get_preferences()->shares_sound);
}


void share_screen_sound(gboolean is_shared) {
	get_preferences()->shares_sound = is_shared;
	save_preferences();
	set_heard(is_shared && screen.is_seen);
	report_call(screen.session);
}


void stop_screen_sound(void) {
	set_heard(FALSE);
}


gboolean is_screen_heard(void) {
	return screen.sound != NULL;
}


void stop_screen(void) {
	if (!is_sharing_screen())
		return;
	screen.number++;
	screen.is_asking = FALSE;
	if (screen.is_seen)
		set_seen(FALSE);
	g_clear_pointer(&screen.film, close_film);
	g_clear_pointer(&screen.picked, g_variant_unref);
	if (screen.path)
		close_portal_session(screen.portal, screen.path);
	g_clear_pointer(&screen.path, g_free);
	release_window();
	report_call(screen.session);
}


static void follow_first_picture(gpointer data) {
	set_seen(TRUE);
	report_call(screen.session);
}


static void stop_with(const char *notice) {
	tell_user(notice);
	stop_screen();
}


static void follow_end(gpointer data) {
	stop_with(screen.is_seen ? TEXT_SHARING_ENDED : TEXT_SCREEN_NOT_SHARED);
}


/* The user closed the window that they shared, which may be the one of the voice chat, or stopped it in the desktop's own
 * menu */
static void follow_loss(void) {
	g_clear_pointer(&screen.path, g_free);
	if (screen.is_seen)
		stop_with(TEXT_SHARING_ENDED);
	else
		stop_screen();
}


static void close_file(gpointer file) {
	g_close(GPOINTER_TO_INT(file), NULL);
}


/* The source opens the file again for itself, while it starts */
static GstElement *create_source(int file) {
	const guint LONGEST_STILL_MILLISECONDS = 500;
	guint32 node;
	guint64 serial;
	g_autoptr(GVariant) details = NULL;
	GstElement *source = gst_element_factory_make(SOURCE, NULL);

	g_object_set_data_full(G_OBJECT(source), "file", GINT_TO_POINTER(file), close_file);
	/* A screen where nothing moves gives no pictures, and then whoever joins would not see it. Its own clock starts over when
	 * a window changes its size, and then it would hold every picture back */
	g_object_set(source, "fd", file, "do-timestamp", TRUE, "keepalive-time", LONGEST_STILL_MILLISECONDS,
		"provide-clock", FALSE, NULL);
	g_variant_get(screen.picked, "(u@a{sv})", &node, &details);
	/* An older desktop only tells the number of the node */
	if (g_variant_lookup(details, "pipewire-serial", "t", &serial)) {
		g_autofree char *name = g_strdup_printf("%" G_GUINT64_FORMAT, serial);
		g_object_set(source, "target-object", name, NULL);
	} else {
		g_autofree char *name = g_strdup_printf("%u", node);
		g_object_set(source, "path", name, NULL);
	}
	return source;
}


static void film_screen(int file, gpointer number) {
	const int MOST_WIDTH = 1920, MOST_HEIGHT = 1080, PICTURES_PER_SECOND = 30;

	if (is_given_up(number)) {
		if (file >= 0)
			g_close(file, NULL);
		return;
	}
	if (file >= 0) {
		g_autoptr(GstCaps) format =
			gst_caps_new_simple("video/x-raw", "max-framerate", GST_TYPE_FRACTION, PICTURES_PER_SECOND, 1, NULL);
		g_autofree char *step = g_strdup_printf("videorate drop-only=true max-rate=%d", PICTURES_PER_SECOND);
		screen.film = open_film(screen.session->engine, &(FilmPlan){
			.source = create_source(file),
			.format = format,
			.step = step,
			.most_width = MOST_WIDTH,
			.most_height = MOST_HEIGHT,
			.is_screen = TRUE,
			.started = follow_first_picture,
			.ended = follow_end,
		});
	}
	if (screen.film)
		screen.is_asking = FALSE;
	else
		stop_screen();
}


static void follow_picked(GVariantDict *results, gpointer number) {
	g_autoptr(GVariant) streams = results
		? g_variant_dict_lookup_value(results, "streams", G_VARIANT_TYPE("a(ua{sv})")) : NULL;

	if (is_given_up(number))
		return;
	release_window();
	if (!streams || g_variant_n_children(streams) == 0) {
		stop_screen();
		return;
	}
	screen.picked = g_variant_get_child_value(streams, 0);
	ask_portal_file(screen.portal, "OpenPipeWireRemote", g_variant_new("(oa{sv})", screen.path, NULL), film_screen, number);
}


static void follow_prepared(GVariantDict *results, gpointer number) {
	g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(NULL);

	if (is_given_up(number))
		return;
	if (!results) {
		stop_screen();
		return;
	}
	g_autofree char *parent = screen.handle ? g_strconcat("wayland:", screen.handle, NULL) : g_strdup("");
	GVariant *const values[] = {g_variant_new_object_path(screen.path), g_variant_new_string(parent)};
	ask_portal(screen.portal, "Start", values, G_N_ELEMENTS(values), &options, follow_picked, number);
}


static void follow_session(GVariantDict *results, gpointer number) {
	enum {SCREENS = 1, WINDOWS = 2};
	enum {POINTER_HIDDEN = 1, POINTER_SEEN = 2};
	g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(NULL);
	g_autofree char *path = NULL;

	if (results)
		g_variant_dict_lookup(results, "session_handle", "s", &path);
	if (is_given_up(number)) {
		if (path)
			close_portal_session(screen.portal, path);
		return;
	}
	if (!path) {
		stop_screen();
		return;
	}
	screen.path = g_steal_pointer(&path);
	/* The desktop refuses what it does not offer */
	guint32 types = get_portal_number(screen.portal, "AvailableSourceTypes") & (SCREENS | WINDOWS);
	guint32 pointer = get_portal_number(screen.portal, "AvailableCursorModes") & POINTER_SEEN ? POINTER_SEEN : POINTER_HIDDEN;
	g_variant_dict_insert(&options, "types", "u", types);
	g_variant_dict_insert(&options, "cursor_mode", "u", pointer);
	GVariant *const values[] = {g_variant_new_object_path(screen.path)};
	ask_portal(screen.portal, "SelectSources", values, G_N_ELEMENTS(values), &options, follow_prepared, number);
}


static void start_session(void) {
	g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(NULL);
	g_autofree char *token = make_portal_token();

	g_variant_dict_insert(&options, "session_handle_token", "s", token);
	ask_portal(screen.portal, "CreateSession", NULL, 0, &options, follow_session, GUINT_TO_POINTER(screen.number));
}


static void follow_handle(GdkToplevel *window, const char *handle, gpointer number) {
	if (is_given_up(number)) {
		gdk_wayland_toplevel_drop_exported_handle(window, handle);
		return;
	}
	screen.window = g_object_ref(window);
	screen.handle = g_strdup(handle);
	start_session();
}


void share_screen(GtkWindow *window) {
	GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));

	if (is_sharing_screen() || !can_share_screen(screen.session))
		return;
	screen.is_asking = TRUE;
	report_call(screen.session);
	/* Anywhere else, the question comes up on its own */
	if (!GDK_IS_WAYLAND_TOPLEVEL(surface)
		|| !gdk_wayland_toplevel_export_handle(GDK_TOPLEVEL(surface), follow_handle, GUINT_TO_POINTER(screen.number), NULL))
		start_session();
}


gboolean is_sharing_screen(void) {
	return screen.is_asking || screen.film;
}


gboolean is_screen_seen(void) {
	return screen.is_seen;
}


/* The desktop forgot everything that it was asked before */
static void follow_portal(gpointer data) {
	follow_loss();
	report_call(screen.session);
}


static void follow_closed(const char *path, gpointer data) {
	if (g_strcmp0(path, screen.path) == 0)
		follow_loss();
}


gboolean can_share_screen(Session *session) {
	const PortalEvents EVENTS = {.changed = follow_portal, .closed = follow_closed};

	screen.session = session;
	if (!screen.portal)
		screen.portal = open_portal("ScreenCast", &EVENTS, NULL);
	PortalState state = get_portal_state(screen.portal);
	g_autoptr(GstElementFactory) source = gst_element_factory_find(SOURCE);
	return (state == PORTAL_READY || state == PORTAL_UNKNOWN_APP) && source;
}
