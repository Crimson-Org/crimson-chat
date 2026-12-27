#include "media/avatars.h"
#include "media/media-cache.h"
#include "media/viewer.h"
#include "session/engine.h"

/* The picture of an avatar, which moves only while the pointer rests on it */
typedef struct {
	GtkWidget *avatar;
	char *still, *whole;
	/* Waits for the pointer to rest, so one that only passes loads nothing */
	guint resting;
	gboolean is_playing;
} Face;

static Session *source;
static MediaCache *cache;


void start_avatars(Session *session) {
	source = session;
	cache = create_media_cache(session);
}


static void show_face(Face *face) {
	if (face->is_playing)
		show_media_over(cache, face->avatar, face->whole, face->still);
	else
		show_cached_media(cache, face->avatar, face->still);
}


static void play_face(gpointer data) {
	Face *face = data;

	face->resting = 0;
	face->is_playing = TRUE;
	show_face(face);
}


static void enter_avatar(Face *face) {
	const guint REST_MILLISECONDS = 100;

	if (!face->resting && !face->is_playing)
		face->resting = g_timeout_add_once(REST_MILLISECONDS, play_face, face);
}


static void leave_avatar(Face *face) {
	g_clear_handle_id(&face->resting, g_source_remove);
	if (!face->is_playing)
		return;
	face->is_playing = FALSE;
	show_face(face);
}


static void free_face(gpointer data) {
	Face *face = data;

	g_clear_handle_id(&face->resting, g_source_remove);
	g_free(face->still);
	g_free(face->whole);
	g_free(face);
}


static Face *create_face(GtkWidget *avatar) {
	GtkEventController *motion = gtk_event_controller_motion_new();
	Face *face = g_new0(Face, 1);

	face->avatar = avatar;
	g_signal_connect_swapped(motion, "enter", G_CALLBACK(enter_avatar), face);
	g_signal_connect_swapped(motion, "leave", G_CALLBACK(leave_avatar), face);
	gtk_widget_add_controller(avatar, motion);
	g_object_set_data_full(G_OBJECT(avatar), "face", face, free_face);
	return face;
}


/* An avatar shows how the first and the last word start, so each starts with a letter or a digit here. A name without any
 * stays whole */
static void name_avatar(AdwAvatar *avatar, const char *name) {
	g_auto(GStrv) words = g_strsplit(name, " ", -1);
	g_autoptr(GString) letters = g_string_new(NULL);

	for (guint index = 0; words[index]; index++) {
		const char *start = words[index];
		while (*start && !g_unichar_isalnum(g_utf8_get_char(start)))
			start = g_utf8_next_char(start);
		if (*start)
			g_string_append_printf(letters, letters->len > 0 ? " %s" : "%s", start);
	}
	adw_avatar_set_text(avatar, letters->len > 0 ? letters->str : name);
}


void show_avatar(AdwAvatar *avatar, const char *name, const char *request) {
	Face *face = g_object_get_data(G_OBJECT(avatar), "face");

	if (!face)
		face = create_face(GTK_WIDGET(avatar));
	if (g_set_str(&face->still, request)) {
		g_free(face->whole);
		face->whole = picture_find_whole(request);
	}
	name_avatar(avatar, name);
	show_face(face);
}


void show_large_avatar(AdwAvatar *avatar, CrimsonRoom *room) {
	name_avatar(avatar, room->name);
	show_media_over(cache, GTK_WIDGET(avatar), room->whole_avatar, room->avatar);
}


void open_avatar(GtkWidget *parent, const char *name, const char *request) {
	view_picture(parent, source, cache, name, request);
}


void load_failed_avatars(void) {
	load_failed_pictures(cache);
}


void clear_avatars(void) {
	clear_media_cache(cache);
}


void receive_avatar(const char *request, GBytes *bytes) {
	receive_media(cache, request, bytes);
}
