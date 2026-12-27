#pragma once

#include <gtk/gtk.h>

/* What fills the card of a widget */
typedef struct {
	/* Asks for what the card tells, as soon as the pointer comes, so the answer is there before the card opens */
	void (*ask)(GtkWidget *widget, gpointer data);
	/* The content of the card, or NULL while there is nothing to tell */
	GtkWidget *(*create)(GtkWidget *widget, gpointer data);
} HoverCardEvents;

/* Opens a card beside a widget in a scrolled window once the pointer rests on it, as a tooltip does, which stays while
 * the pointer is on either, so its buttons can be clicked. A card without its answer waits until the answers change. The
 * widget owns the data */
void add_hover_card(GtkWidget *widget, const HoverCardEvents *events, GListModel *answers, gpointer data);
/* Closes the card that holds this widget */
void close_hover_card(GtkWidget *content);
/* Closes the card over this scrolled window, if one is open or about to open */
void close_card_over(GtkWidget *view);
