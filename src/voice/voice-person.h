#pragma once

#include "session/session.h"

/* One person in the voice chat, as a row that unfolds to how loud they are. The user's own only shows how they are */
GtkWidget *create_voice_person(Session *session, const Talker *talker);
/* The same person as a small round picture with the name below it, for where a row takes too much place. A click on it
 * tells how loud they are. It belongs beside the others, and goes when the row goes */
GtkWidget *find_voice_face(GtkWidget *row);
/* The same person as they are now, in both */
void show_voice_person(GtkWidget *row, const Talker *talker);
