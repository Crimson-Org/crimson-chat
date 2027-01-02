#pragma once

#include "session/session.h"

/* Bars that always show how good the connection to the voice chat is, and open what it measures */
GtkWidget *create_connection_button(Session *session);
/* The same after something changed */
void show_connection(GtkWidget *button);
