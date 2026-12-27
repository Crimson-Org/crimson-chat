#pragma once

#include <adwaita.h>

#include "media/media-cache.h"
#include "window/message-list.h"

/* The pictures and files of a chat, as a page with the tag "files" */
AdwNavigationPage *create_files_page(Session *session, MediaCache *media, const char *room_id, MessagePicked picked,
	gpointer data);
/* The threads of a chat, as a page with the tag "threads" */
AdwNavigationPage *create_threads_page(Session *session, const char *room_id, MessagePicked picked, gpointer data);
