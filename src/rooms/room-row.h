#pragma once

#include <adwaita.h>

/* A row with a picture and a name, which callers add their own parts to */
GtkWidget *create_picture_row(const char *name, const char *picture);
/* The row of a CrimsonRoom that a click opens, for gtk_list_box_bind_model */
GtkWidget *create_room_row(gpointer room, gpointer data);
