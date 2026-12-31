#pragma once

#include <gtk/gtk.h>

#include "conversation/message.h"
#include "session/session.h"

/* Lies under a message: small pictures of the people who read up to it, or else how far the user's own has come. It takes
 * no room while it has nothing to show, and hovering it tells who read the message */
#define CRIMSON_TYPE_SEEN_LINE (crimson_seen_line_get_type())
G_DECLARE_FINAL_TYPE(CrimsonSeenLine, crimson_seen_line, CRIMSON, SEEN_LINE, GtkWidget)

GtkWidget *crimson_seen_line_new(Session *session);
/* Adds where in the view the picture of each person here is now, by their ID, also while it moves */
void crimson_seen_line_note(CrimsonSeenLine *line, GtkWidget *view, GHashTable *places);
/* Under the last message of the chat the pictures lie in the strip that ends the view, and take no room of their own */
void crimson_seen_line_set_last(CrimsonSeenLine *line, gboolean is_last);
/* Shows what the session knows about the message. The pictures glide here from the places in the view that were noted, or
 * all is there at once for NULL */
void crimson_seen_line_show(CrimsonSeenLine *line, CrimsonMessage *message, GtkWidget *view, GHashTable *places);
