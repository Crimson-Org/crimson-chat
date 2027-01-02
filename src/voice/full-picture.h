#pragma once

#include "session/session.h"

/* The shared screen of the person, which fills the display until a click, Escape, or the tile that it belongs to is gone */
void open_full_picture(GtkWidget *tile, Session *session, const char *name, const char *person);
