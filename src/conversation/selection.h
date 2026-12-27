#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* The messages the user picked in the open chat, to copy, forward or delete at once. Dragging from one message to
 * another starts it, as does the action selection.select with the ID of one, and then each click picks a message or
 * leaves it out. It ends with the last one left out */
typedef struct MessageSelection MessageSelection;

/* The view is the list of messages in its scroller. Changed runs each time other messages are selected */
MessageSelection *create_message_selection(Session *session, GtkWidget *view, void (*changed)(gpointer data), gpointer data);
void free_message_selection(MessageSelection *selection);
/* The bar with what to do with the messages, for the top of the window */
GtkWidget *get_selection_bar(MessageSelection *selection);
/* Opens the same choices as a menu, for a click on a selected message */
void open_selection_menu(MessageSelection *selection, GtkWidget *widget, double x, double y);
/* The IDs of the selected messages, as a set */
GHashTable *get_selected_messages(MessageSelection *selection);
void clear_selection(MessageSelection *selection);
/* Leaves out the messages that are gone, after the chat changed */
void refresh_selection(MessageSelection *selection);
