#pragma once

#include "session/session.h"

/* The other person of a direct chat in the middle of the window, and the user below them */
GtkWidget *create_voice_pair(Session *session);
void show_voice_pair(GtkWidget *pair);
