#pragma once

#include "session/session.h"

/* The camera of someone in the voice chat as a button, with their name over the picture and a ring while they talk, or the
 * screen that they share. Their round picture is there until the first one comes */
GtkWidget *create_camera_tile(Session *session, const Talker *talker, gboolean is_screen);
gboolean is_screen_tile(GtkWidget *tile);
/* The name that it shows */
const char *get_tile_person(GtkWidget *tile);
/* The same person as they are now */
void show_camera_tile(GtkWidget *tile, const Talker *talker);
