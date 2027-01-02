#pragma once

#include "session/session.h"

/* The people of the voice chat over other windows, also over a game that fills the screen. Clicks go through it */
typedef struct Overlay Overlay;

/* Whether the desktop lets an app draw there */
gboolean has_overlay(void);
/* It stays away while the other window is in front, which shows the same people */
Overlay *create_overlay(Session *session, GtkWindow *other);
/* The voice chat changed, or whether the user wants an overlay */
void show_overlay(Overlay *overlay);
