#pragma once

#include <adwaita.h>

#include "rooms/room.h"

/* A row with the picture and the name of a chat, space or person, which callers add their own parts to */
GtkWidget *create_picture_row(CrimsonRoom *room);
/* The same for a person, with their user ID below the name */
GtkWidget *create_person_row(CrimsonRoom *person);
/* The row of a CrimsonRoom that a click opens, for gtk_list_box_bind_model */
GtkWidget *create_room_row(gpointer room, gpointer data);
