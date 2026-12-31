#pragma once

#include "media/media-cache.h"

/* Plays the sounds of messages, one at a time, each named by the request of its file */
typedef struct Player Player;

typedef struct {
	gboolean is_loading, is_playing;
	/* In milliseconds, where the duration is 0 until it is known */
	gint64 position, duration;
} PlayState;

/* The callback hears each change of what plays and how far it is */
Player *create_player(Session *session, MediaCache *media, void (*changed)(gpointer data), gpointer data);
void free_player(Player *player);
/* Plays the sound in place of the one before, or pauses it, or goes on */
void toggle_playing(Player *player, const char *request);
/* Goes to a place in the sound, from 0 at its start to 1 at its end, and plays it from there unless it is paused */
void seek_playing(Player *player, const char *request, double place);
PlayState get_play_state(Player *player, const char *request);
void stop_playing(Player *player);
/* Ends the sound that plays, whoever started it, such as for a video */
void stop_sound(void);
