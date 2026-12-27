#pragma once

#include <gtk/gtk.h>

#include "session/session.h"
#include "window/message-list.h"

/* Finds messages of the open chat by their words, and gives the one that the user picks */
void search_messages(GtkWidget *parent, Session *session, const char *chat_name, MessagePicked found, gpointer data);
/* Closes the search, since what it finds belongs to the chat it was opened in */
void close_message_search(void);
