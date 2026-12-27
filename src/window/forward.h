#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* Asks which chat these messages of the open chat go on to, and sends them there */
void ask_where_to_forward(GtkWidget *parent, Session *session, const char *const *event_ids);
/* Asks which chat gets the link of a person, a chat or a space, or copies it. The dialog that holds the parent closes
 * with the answer */
void ask_where_to_share(GtkWidget *parent, Session *session, CrimsonRoom *subject);
