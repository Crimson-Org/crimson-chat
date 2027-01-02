#pragma once

#include "session/session.h"

/* The people of the voice chat over a game or another window that covers its whole screen. Clicks go through it */
typedef struct Overlay Overlay;

/* Whether the desktop lets an app draw there, and tells when such a window is in use */
gboolean has_overlay(void);
Overlay *create_overlay(Session *session);
/* The voice chat changed, or whether the user wants an overlay */
void show_overlay(Overlay *overlay);
