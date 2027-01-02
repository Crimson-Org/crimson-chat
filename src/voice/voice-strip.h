#pragma once

#include "session/session.h"

/* Who is in the voice chat of the open chat, as a bar over it with a way in. It activates win.voice-chat */
GtkWidget *create_voice_strip(Session *session);
/* What keeps the user out of the voice chat of the open chat, or NULL */
const char *find_talk_hurdle(const Session *session);
/* The room as it is now, or NULL for a chat without one */
void show_voice_strip(GtkWidget *strip, CrimsonRoom *room);
