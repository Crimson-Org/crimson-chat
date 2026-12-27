#pragma once

#include <adwaita.h>

#include "session/session.h"

typedef void (*MemberOpened)(CrimsonRoom *member, gpointer data);

/* The people in a chat, with a search over all of them */
AdwNavigationPage *create_members_page(MemberList *list, MemberOpened opened, gpointer data);
