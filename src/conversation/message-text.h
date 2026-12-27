#pragma once

#include <gtk/gtk.h>

#include "conversation/message.h"
#include "media/media-cache.h"
#include "session/session.h"

/* The words of a message, with each quote in a frame of its own and the time over the end of the last line,
 * unless something stands below them */
typedef struct MessageText MessageText;

/* How the user left the text of each message, by its ID: whether its spoilers show, and how far its tables are scrolled */
GHashTable *create_text_states(void);
/* The text lives as long as its widget. Without a session it has no time. Texts that share their states, which may be
 * NULL, show a message as another of them left it */
MessageText *create_message_text(Session *session, MediaCache *media, GHashTable *states);
GtkWidget *get_text_widget(MessageText *text);
void show_message_text(MessageText *text, CrimsonMessage *message);
