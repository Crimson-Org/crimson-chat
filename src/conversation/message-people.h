#pragma once

#include <gtk/gtk.h>

#include "conversation/message.h"
#include "session/session.h"

/* Asks who read the message, for its card */
void ask_readers(Session *session, CrimsonMessage *message);
/* What a hover card tells: when a message was sent and who read it, or who gave it this reaction. Each names the first
 * few, whose pages a click opens, with a button that lists all of them. NULL until the answer is there */
GtkWidget *create_readers_card(Session *session, CrimsonMessage *message);
GtkWidget *create_reactors_card(Session *session, const char *event_id, const char *reaction);
/* Lists who gave the message this reaction, or for NULL everyone who reacted, and with what */
void present_reactors(GtkWidget *parent, Session *session, const char *event_id, const char *reaction);
