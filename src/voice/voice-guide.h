#pragma once

#include <adwaita.h>

#include "session/session.h"

/* Whether the user has to get their sound ready before they talk */
gboolean needs_voice_guide(void);
/* Opens the pages that get the sound and the way to talk ready for the voice chat of the room, in place of what the view
 * shows. `finished` runs once the user wants to join */
void open_voice_guide(AdwNavigationView *view, Session *session, CrimsonRoom *room, void (*finished)(gpointer data),
	gpointer data);
