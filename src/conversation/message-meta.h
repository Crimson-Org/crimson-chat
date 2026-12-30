#pragma once

#include <gtk/gtk.h>

#include "conversation/message.h"
#include "session/session.h"

/* The time in the corner of a message, with the state of the user's own. Hovering it says why it is not sent, or when it
 * was sent and who read it */
GtkWidget *create_message_meta(Session *session);
void show_message_meta(GtkWidget *meta, Session *session, CrimsonMessage *message);
/* Hovering the widget says why its message is not sent, or when it was sent and who read it */
void add_sent_card(GtkWidget *widget, Session *session);
/* Names the message that the card of the widget is about */
void show_sent_card(GtkWidget *widget, CrimsonMessage *message);
/* Why a message is not sent yet */
char *describe_unsent(Session *session, CrimsonMessage *message);
/* The clock alone for today, and with its day before that */
char *describe_moment(gint64 milliseconds);
