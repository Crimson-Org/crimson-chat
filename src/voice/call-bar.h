#pragma once

#include "voice/voice-window.h"

/* The voice chat that the user is in as a bar, which mutes, leaves and opens its window, or the call that rings, which it
 * answers and declines. It slides away after them */
GtkWidget *create_call_bar(Session *session, VoiceWindow *voice);
/* session->call changed. A bar that is not wanted stays away */
void show_call_bar(GtkWidget *bar, gboolean is_wanted);
