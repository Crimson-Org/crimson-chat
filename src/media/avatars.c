#include "common/widgets/avatar-picture.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "media/media-cache.h"
#include "media/viewer.h"
#include "session/engine.h"
#include "widgets/css-class.h"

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


/* The rule of Element, so everyone has the same color in both apps */
static guint pick_color(const char *id, guint count) {
	g_autofree gunichar2 *letters = g_utf8_to_utf16(id, -1, NULL, NULL, NULL);
	guint sum = 0;

	for (guint index = 0; letters && letters[index]; index++)
		sum += letters[index];
	return sum % count;
}


void color_by_id(GtkWidget *widget, const char *id) {
	const char *const COLORS[] = {"id-green", "id-cyan", "id-magenta", "id-purple", "id-pink", "id-orange"};
	const char *picked = id ? COLORS[pick_color(id, G_N_ELEMENTS(COLORS))] : NULL;

	for (guint index = 0; index < G_N_ELEMENTS(COLORS); index++)
		set_css_class(widget, COLORS[index], COLORS[index] == picked);
}


void show_avatar(AdwAvatar *avatar, const char *id, const char *name, const char *request) {
	Face *face = g_object_get_data(G_OBJECT(avatar), "face");

	if (!face)
		face = create_face(GTK_WIDGET(avatar));
	if (g_set_str(&face->still, request)) {
		g_free(face->whole);
		face->whole = picture_find_whole(request);
	}
	name_avatar(avatar, name);
	color_by_id(GTK_WIDGET(avatar), id);
	show_face(face);
}


void show_room_avatar(AdwAvatar *avatar, CrimsonRoom *room) {
	show_avatar(avatar, find_color_id(room), room->name, room->avatar);
}


static void open_avatar(GtkWidget *button, gpointer data) {
	view_picture(button, source, cache, g_object_get_data(G_OBJECT(button), "name"),
		g_object_get_data(G_OBJECT(button), "whole"));
}


GtkWidget *create_avatar_button(int size) {
	GtkWidget *button = gtk_button_new();

	gtk_button_set_child(GTK_BUTTON(button), adw_avatar_new(size, NULL, TRUE));
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, TEXT_SHOW_PICTURE, -1);
	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, "circular");
	gtk_widget_add_css_class(button, "avatar-button");
	g_signal_connect(button, "clicked", G_CALLBACK(open_avatar), NULL);
	return button;
}


void show_avatar_button(GtkWidget *button, const char *id, const char *name, const char *request) {
	GtkWidget *avatar = gtk_button_get_child(GTK_BUTTON(button));
	gboolean has_picture = request[0] != '\0';
	char *whole = picture_find_whole(request);

	g_object_set_data_full(G_OBJECT(button), "name", g_strdup(name), g_free);
	g_object_set_data_full(G_OBJECT(button), "whole", whole, g_free);
	gtk_widget_set_can_target(button, has_picture);
	gtk_widget_set_focusable(button, has_picture);
	name_avatar(ADW_AVATAR(avatar), name);
	color_by_id(avatar, id);
	show_media_over(cache, avatar, whole, request);
}


void show_avatar_over(GtkWidget *button, GdkPaintable *picture) {
	show_avatar_picture(ADW_AVATAR(gtk_button_get_child(GTK_BUTTON(button))), picture);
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
