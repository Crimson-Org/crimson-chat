#pragma once

#include "conversation/message.h"
#include "media/media-cache.h"
#include "session/session.h"

/* A small map of the place that a message shares, which opens a large one */
typedef struct PlaceCard PlaceCard;

/* All cards share the live maps, one for each ID of a message, so a map goes on in whichever row shows its message. Ended
 * runs when the time of the shown one is up */
PlaceCard *create_place_card(Session *session, MediaCache *media, GHashTable *live_maps, void (*ended)(gpointer data),
	gpointer data);
GtkWidget *get_place_widget(PlaceCard *card);
/* Hides the card for a message without a place */
void show_place_card(PlaceCard *card, CrimsonMessage *message);
