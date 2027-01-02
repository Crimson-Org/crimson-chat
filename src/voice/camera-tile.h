#pragma once

#include "session/session.h"

/* The camera of someone in the voice chat as a button, with their name and the FPS over the picture and a ring while
 * they talk, or the screen that they share. Their round picture is there until the first one comes */
GtkWidget *create_camera_tile(Session *session, const Talker *talker, gboolean is_screen);
/* The screen of someone else is what the user looks at, while their own is only there to check it */
gboolean is_others_screen(GtkWidget *tile);
/* Who it is, and the FPS */
void set_tile_labels(GtkWidget *tile, gboolean shows_name, gboolean shows_rate);
/* The same person as they are now */
void show_camera_tile(GtkWidget *tile, const Talker *talker);
