#pragma once

#include "rooms/room.h"

/* A rail beside the chat list with the chats in no space, the low priority chats for those who want them there, and one
 * picture for each space the user is in, in the order that the user drags them to. It stays hidden while it has only the first row. Picking a
 * row names its space, LOW_PRIORITY_LIST, or NULL for the chats in no space, and a space the user leaves goes back to
 * those by itself */
typedef void (*SpaceChosen)(const char *space_id, gpointer data);
/* The user dragged the space to another place among the spaces, which now stand in the order, up to a NULL */
typedef void (*SpaceMoved)(const char *space_id, const char *const *order, gpointer data);

/* The badges are SpaceBadge by space ID, with "" for the chats in no space, and stay the caller's */
GtkWidget *create_space_rail(GListModel *spaces, GHashTable *badges, SpaceChosen chosen, SpaceMoved moved,
	RoomMenuAsked menu_asked, gpointer data);
/* Shows the badges again after they changed */
void show_space_badges(GtkWidget *widget);
/* Lists the low priority chats in the rail, or leaves them out */
void show_low_priority_row(GtkWidget *widget, gboolean is_shown);
/* Marks the row of the space the list shows, or the chats in no space for NULL, without choosing it again */
void pick_space(GtkWidget *widget, const char *space_id);
/* Marks no row, while the list shows a search through all chats, so a click on any row chooses it */
void unpick_space(GtkWidget *widget);
