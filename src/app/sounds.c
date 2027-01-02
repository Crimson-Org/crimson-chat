#include <gst/gst.h>

#include "app/preferences.h"
#include "app/sounds.h"
#include "common/app/identity.h"
#include "lang/en.h"

/* Plays each sound in turn. GTK has a player too, which first makes a screen for the picture that no sound has */
static GstElement *player;
/* The sound that plays over and over, or NULL, and the timer of the pause before it plays again, or 0 */
static char *ringing;
static guint ring_timer;


static gpointer load_plugins(gpointer data) {
	g_autoptr(GError) error = NULL;

	if (!gst_init_check(NULL, NULL, &error))
		g_warning("sounds are not available: %s", error->message);
	return NULL;
}


void prepare_sounds(void) {
	g_thread_unref(g_thread_new("sounds", load_plugins, NULL));
}


/* The user's own file may be gone by now, and then the app's own sound plays. The caller frees the address */
static char *find_sound(const char *sound, const char *own) {
	if (g_path_is_absolute(sound))
		return g_file_test(sound, G_FILE_TEST_IS_REGULAR) ? g_filename_to_uri(sound, NULL, NULL) : find_sound(own, own);
	g_autofree char *name = g_strdup_printf("sounds/%s.ogg", sound);
	g_autofree char *path = get_resource_path(name);
	return g_strconcat("resource://", path, NULL);
}


static void play(const char *sound, const char *own) {
	g_autofree char *address = find_sound(sound, own);

	/* A sound that still plays gives way to the new one */
	gst_element_set_state(player, GST_STATE_NULL);
	g_object_set(player, "uri", address, "volume", get_preferences()->volume / 100.0, NULL);
	gst_element_set_state(player, GST_STATE_PLAYING);
}


static gboolean ring_again(gpointer data) {
	ring_timer = 0;
	play(ringing, SOUND_DEFAULT_CALL);
	return G_SOURCE_REMOVE;
}


/* The speakers are free again once the sound ended */
static gboolean follow_player(GstBus *bus, GstMessage *message, gpointer data) {
	const guint PAUSE = 1000;

	if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
		g_autoptr(GError) error = NULL;
		gst_message_parse_error(message, &error, NULL);
		g_warning("a sound could not play: %s", error->message);
	}
	if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR || GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS)
		gst_element_set_state(player, GST_STATE_NULL);
	if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && ringing && !ring_timer)
		ring_timer = g_timeout_add(PAUSE, ring_again, NULL);
	return G_SOURCE_CONTINUE;
}


static gboolean open_player(void) {
	if (player)
		return TRUE;
	if (!gst_init_check(NULL, NULL, NULL) || !(player = gst_element_factory_make("playbin", NULL)))
		return FALSE;
	g_autoptr(GstBus) bus = gst_element_get_bus(player);
	gst_util_set_object_arg(G_OBJECT(player), "flags", "audio+soft-volume");
	gst_bus_add_watch(bus, follow_player, NULL);
	return TRUE;
}


void play_sound(const char *sound) {
	if (sound[0] && open_player())
		play(sound, SOUND_DEFAULT_MESSAGE);
}


void start_ringing(const char *sound) {
	stop_ringing();
	if (!sound[0] || !open_player())
		return;
	g_set_str(&ringing, sound);
	play(ringing, SOUND_DEFAULT_CALL);
}


void stop_ringing(void) {
	g_clear_handle_id(&ring_timer, g_source_remove);
	if (ringing && player)
		gst_element_set_state(player, GST_STATE_NULL);
	g_clear_pointer(&ringing, g_free);
}
