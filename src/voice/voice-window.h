#pragma once

#include "session/session.h"

typedef struct VoiceWindow VoiceWindow;

/* The window of the voice chat that the user is in, which goes on when they close it. Its sound runs as long as the voice
 * chat does */
VoiceWindow *create_voice_window(Session *session, GtkApplication *application);
/* Joins the voice chat of the room, once the sound is ready, or only shows the one that the user is in there */
void open_voice_chat(VoiceWindow *voice, CrimsonRoom *room);
void present_voice_window(VoiceWindow *voice);
gboolean is_voice_window_shown(VoiceWindow *voice);
/* session->call changed */
void show_call(VoiceWindow *voice);
/* Ends the voice chat and its sound too */
void withdraw_voice_window(VoiceWindow *voice);
