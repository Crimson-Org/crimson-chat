#pragma once

#include <adwaita.h>

#include "rooms/folded-text.h"
#include "rooms/room.h"

/* A chat, space or person on a page of its own: its picture, its name, what it is and how many are in it, and a
 * few lines about it */
typedef struct {
	/* The picture opens large when clicked */
	GtkWidget *box, *facts, *picture_button, *lock;
	AdwAvatar *avatar;
	GtkLabel *title, *server, *kind, *members, *encryption;
	CrimsonFoldedText *about;
} RoomCard;

/* The box is the card's widget, which callers may add their own buttons to */
void create_room_card(RoomCard *card, gboolean is_compact);
/* A compact card leaves room for the rows below it */
void set_card_compact(RoomCard *card, gboolean is_compact);
/* The note, as markup, takes the place of the topic, such as who sent an invite */
void show_room_card(RoomCard *card, CrimsonRoom *room, const char *note);
