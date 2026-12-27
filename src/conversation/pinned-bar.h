#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* The pinned messages of the open chat as a bar over it, newest first. A click goes to the one it shows, and then
 * shows the next older one */
typedef void (*PinnedChosen)(CrimsonMessage *message, gpointer data);

GtkWidget *create_pinned_bar(Session *session, PinnedChosen chosen, gpointer data);
