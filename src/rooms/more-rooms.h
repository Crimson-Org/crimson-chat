#pragma once

#include "rooms/chat-list.h"

typedef void (*MoreRoomsFolded)(gboolean is_folded, gpointer data);

/* The rooms of a space that the user is not in, one short line each, below the chats. Their title is a bar at the bottom,
 * and a click on it slides them up as far as they need, or slides them away, and runs folded */
GtkWidget *create_more_rooms_bar(Session *session, GListModel *rooms, ChatChosen chosen, MoreRoomsFolded folded,
	gpointer data);
/* Shows the bar as the user left it in the space, without a slide */
void show_more_rooms_bar(GtkWidget *bar, gboolean is_shown, gboolean is_folded);
/* Marks the room open beside the list, or none for NULL */
void select_more_room(GtkWidget *bar, const char *room_id);
