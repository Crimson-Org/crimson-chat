#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* Whether the user may delete the message */
gboolean can_delete_message(Session *session, CrimsonMessage *message);
/* Asks before it deletes these messages, of CrimsonMessage. Deleted runs, or not for NULL, when the user agreed */
void ask_to_delete(GtkWidget *parent, Session *session, GPtrArray *messages, void (*deleted)(gpointer data), gpointer data);
