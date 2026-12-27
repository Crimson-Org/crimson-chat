#pragma once

#include <gtk/gtk.h>

#include "conversation/message.h"

typedef void (*MessagePicked)(CrimsonMessage *message, gpointer data);

/* A scrolling list of messages that gives the one that the user picks, unless no row can be activated. The data goes to
 * create_row too */
GtkWidget *create_message_list(GListModel *messages, GtkListBoxCreateWidgetFunc create_row, MessagePicked picked,
	gpointer data);
/* A row with who wrote the message, what it says and when, or how many replies the thread under it has */
GtkWidget *create_summary_row(gpointer message, gpointer data);
