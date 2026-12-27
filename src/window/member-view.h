#pragma once

#include <adwaita.h>

#include "rooms/people-list.h"
#include "session/member-list.h"

/* The people of a member list, or a sign that they are on their way or that a search found nobody. It loads further
 * people as the user scrolls towards the end */
GtkWidget *create_member_view(MemberList *list, const PeopleKind *kind, gpointer data);
void scroll_members_to_top(GtkWidget *view);
