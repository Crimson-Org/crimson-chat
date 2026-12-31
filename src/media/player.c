#include "lang/en.h"
#include "media/media-stream.h"
#include "media/player.h"

#define NO_PLACE -1

/* The one whose sound plays, or NULL, since one thing plays at a time */
static Player *playing;

struct Player {
	Session *session;
	MediaCache *media;
	void (*changed)(gpointer data);
	gpointer data;
	/* The sound that plays, paused or loads, or NULL. It has no stream while it loads */
	char *request;
	GtkMediaStream *stream;
	/* Where to go once the sound can, from 0 at its start to 1 at its end, or NO_PLACE */
	double awaited_place;
};


Player *create_player(Session *session, MediaCache *media, void (*changed)(gpointer data), gpointer data) {
	Player *player = g_new0(Player, 1);

	*player = (Player){session, media, changed, data, NULL, NULL, NO_PLACE};
	return player;
}


static void forget_sound(Player *player) {
	cancel_bytes(player->media, player);
	if (player->stream) {
		g_signal_handlers_disconnect_by_data(player->stream, player);
		gtk_media_stream_pause(player->stream);
	}
	g_clear_object(&player->stream);
	g_clear_pointer(&player->request, g_free);
	player->awaited_place = NO_PLACE;
	if (playing == player)
		playing = NULL;
}


void stop_playing(Player *player) {
	if (!player->request)
		return;
	forget_sound(player);
	player->changed(player->data);
}


static void give_up(Player *player) {
	send_notice(player->session, TEXT_CANNOT_PLAY_SOUND);
	stop_playing(player);
}


static void reach_place(Player *player) {
	double place = player->awaited_place;

	if (place == NO_PLACE || !player->stream || !gtk_media_stream_is_seekable(player->stream))
		return;
	player->awaited_place = NO_PLACE;
	gtk_media_stream_seek(player->stream, (gint64)(place * (double)gtk_media_stream_get_duration(player->stream)));
}


static void follow_stream(GtkMediaStream *stream, GParamSpec *spec, Player *player) {
	const GError *error = gtk_media_stream_get_error(stream);

	if (error) {
		g_message("a sound could not play: %s", error->message);
		give_up(player);
		return;
	}
	reach_place(player);
	player->changed(player->data);
}


void stop_sound(void) {
	if (playing)
		stop_playing(playing);
}


void free_player(Player *player) {
	forget_sound(player);
	g_free(player);
}


static void play_bytes(GBytes *bytes, gpointer data) {
	Player *player = data;

	player->stream = bytes ? open_media_stream(bytes) : NULL;
	if (!player->stream) {
		give_up(player);
		return;
	}
	g_signal_connect(player->stream, "notify", G_CALLBACK(follow_stream), player);
	gtk_media_stream_play(player->stream);
}


void toggle_playing(Player *player, const char *request) {
	if (g_strcmp0(player->request, request) != 0) {
		forget_sound(player);
		stop_sound();
		playing = player;
		player->request = g_strdup(request);
		load_bytes(player->media, request, play_bytes, player);
		player->changed(player->data);
		return;
	}
	if (!player->stream)
		return;
	if (gtk_media_stream_get_ended(player->stream))
		gtk_media_stream_seek(player->stream, 0);
	gtk_media_stream_set_playing(player->stream, !gtk_media_stream_get_playing(player->stream));
}


void seek_playing(Player *player, const char *request, double place) {
	if (g_strcmp0(player->request, request) != 0)
		toggle_playing(player, request);
	player->awaited_place = place;
	reach_place(player);
}


PlayState get_play_state(Player *player, const char *request) {
	const gint64 MILLISECOND = 1000;
	PlayState state = {0};

	if (g_strcmp0(player->request, request) != 0)
		return state;
	state.is_loading = !player->stream;
	if (!player->stream)
		return state;
	state.is_playing = gtk_media_stream_get_playing(player->stream);
	state.duration = gtk_media_stream_get_duration(player->stream) / MILLISECOND;
	/* A sound that ended is ready to start over */
	if (!gtk_media_stream_get_ended(player->stream))
		state.position = gtk_media_stream_get_timestamp(player->stream) / MILLISECOND;
	return state;
}
