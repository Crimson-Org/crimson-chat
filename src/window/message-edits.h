#pragma once

#include <gtk/gtk.h>

#include "media/media-cache.h"
#include "session/session.h"

/* Lists every version of an edited message of the open chat, the newest first */
void present_edits(GtkWidget *parent, Session *session, MediaCache *media, const char *event_id);
