#pragma once

#include <adwaita.h>

#include "session/session.h"

/* The user's chats, each with a check mark when it is in the space, which puts it in or takes it out for everyone */
AdwNavigationPage *create_space_chats_page(Session *session, const char *space_id);
