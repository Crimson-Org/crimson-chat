#pragma once

#include <glib.h>

#define SOUND_DEFAULT_MESSAGE "knock"
#define SOUND_DEFAULT_MENTION "pluck"
#define SOUND_DEFAULT_CALL "telephone"

/* Loads what plays them beside the window. On a new system that looks through every plugin, which takes seconds */
void prepare_sounds(void);
/* Plays a sound of the app by its name or a file by its path from the start, at the chosen volume, or nothing for an
 * empty name */
void play_sound(const char *sound);
/* Plays the sound over and over, with a pause between, until stop_ringing */
void start_ringing(const char *sound);
void stop_ringing(void);
