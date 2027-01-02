#pragma once

#include "session/session.h"

/* A person in the voice chat as a round picture with the name below it. A click on anyone but the user tells how loud they
 * are. The user ID is NULL for the user's own. A large one also says what is wrong, or how the user talks */
GtkWidget *create_voice_face(Session *session, const char *user, gboolean is_large);
void show_voice_face(GtkWidget *face, const Talker *talker);
