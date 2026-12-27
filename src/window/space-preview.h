#pragma once

#include <gtk/gtk.h>

#include "rooms/chat-list.h"
#include "session/session.h"

/* What is in the space that preview_space last asked for, and nothing when there is nothing to see */
GtkWidget *create_space_preview(Session *session, ChatChosen chosen, gpointer data);
