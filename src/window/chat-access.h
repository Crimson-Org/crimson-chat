#pragma once

#include <adwaita.h>

#include "session/session.h"

/* The page of a chat or space on which its admins set who can join, find and write in it */
typedef struct AccessEditor AccessEditor;

/* The editor lives as long as its page, whose tag is "access" */
AdwNavigationPage *create_access_page(Session *session, const char *room_id, gboolean is_space, AccessEditor **editor);
void show_access(AccessEditor *editor, const ChatAccess *access);
/* Whether everyone who finds the chat can join it, or ask to */
gboolean is_open_to_anyone(const ChatAccess *access);
