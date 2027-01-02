#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* The key that opens or closes the microphone, which the desktop gives to the app. The app only has it while a voice chat
 * or a row of the settings needs it, so it is free for other apps the rest of the time */

/* A row that shows the key came or went */
void hold_talk_key(Session *session);
void release_talk_key(Session *session);
/* Something changed in the voice chat or in how the user talks */
void follow_talk_key(Session *session);

/* What the user calls it, such as "F9", or NULL when there is none */
const char *get_talk_key(void);
gboolean is_talk_key_down(void);
/* Why the user cannot choose a key here, or NULL */
const char *find_key_hurdle(void);
/* Opens the desktop's own window for it, once the desktop is ready */
gboolean can_choose_talk_key(void);
void choose_talk_key(GtkWidget *widget);
/* What the key does now, such as "Hold F9 to talk", or NULL while the voice opens the microphone */
char *describe_talk_key(const Session *session);
