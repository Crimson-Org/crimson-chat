#pragma once

#include <gtk/gtk.h>

#include "conversation/message.h"
#include "session/session.h"

/* Reply and Edit write in the box of the open chat, so the conversation decides how */
typedef void (*ComposeAbout)(CrimsonMessage *message, gboolean is_edit, gpointer data);

/* Opens the menu of a message at a point of its row: reactions and what the user may do with it, or for a message that did not
 * go out the ways to resolve it */
void show_message_menu(GtkWidget *row, double x, double y, CrimsonMessage *message, Session *session, ComposeAbout compose,
	gpointer data);
