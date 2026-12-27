#pragma once

#include "conversation/message.h"
#include "media/player.h"

/* A sound in a message: its play button, how it sounds along the way and its time */
typedef struct SoundRow SoundRow;

/* The widget owns the row */
SoundRow *create_sound_row(Player *player, GCallback stop_upload, gpointer data);
GtkWidget *get_sound_widget(SoundRow *row);
void show_sound(SoundRow *row, CrimsonMessage *message);
/* The sound is on its way to the server, so what stops it stands in the place of the play button */
void show_sound_upload(SoundRow *row, gboolean is_uploading);
/* Follows the player, when the row shows the sound that plays or played */
void refresh_sound(SoundRow *row);
