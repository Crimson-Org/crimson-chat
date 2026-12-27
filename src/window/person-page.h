#pragma once

#include <adwaita.h>

#include "session/session.h"

/* Who a person is and what the user may do about them: write to them, block or report them, and in a chat change what
 * they may do or take them out. The room is empty outside a chat */
AdwNavigationPage *create_person_page(Session *session, const char *room_id, CrimsonRoom *person);
/* The page in a dialog of its own */
AdwDialog *open_person(GtkWidget *parent, Session *session, const char *room_id, CrimsonRoom *person);
