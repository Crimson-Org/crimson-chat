#pragma once

#include "media/player.h"

/* A sound to play: the request of its file, its length in milliseconds, or 0 when unknown, and its loudness along the
 * way, from 0 to 1 */
typedef struct {
	const char *file;
	gint64 duration;
	const double *loudness;
	guint count;
} Sound;

/* What plays a sound: a button that plays and pauses it, how it sounds along the way, where a click goes to that place,
 * and its time. Whoever makes them lays them out */
typedef struct SoundControls SoundControls;

SoundControls *create_sound_controls(Player *player);
/* Its widgets must be gone, or out of reach of the user */
void free_sound_controls(SoundControls *controls);
GtkWidget *get_play_button(SoundControls *controls);
GtkWidget *get_sound_wave(SoundControls *controls);
GtkWidget *get_sound_time(SoundControls *controls);
void show_sound_controls(SoundControls *controls, const Sound *sound);
/* Follows the player, when the controls have the sound that plays or played */
void refresh_sound_controls(SoundControls *controls);
