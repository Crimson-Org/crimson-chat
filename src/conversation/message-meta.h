#pragma once

#include <gtk/gtk.h>

#include "conversation/message.h"
#include "session/session.h"

/* The time in the corner of a message, with ticks on the user's own: a spinner while it is on its way, one tick once
 * it is sent, two once someone read it and an error sign when it could not be sent. Hovering it says why it is not sent,
 * or when it was sent and who read it */
GtkWidget *create_message_meta(Session *session);
void show_message_meta(GtkWidget *meta, Session *session, CrimsonMessage *message);
/* Why a message is not sent yet */
char *describe_unsent(Session *session, CrimsonMessage *message);
/* The clock alone for today, and with its day before that */
char *describe_moment(gint64 milliseconds);
