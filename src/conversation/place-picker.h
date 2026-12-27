#pragma once

#include "media/media-cache.h"
#include "session/session.h"

/* Sends a place that the user picks on a map to the open chat. Sent runs when that chat is still open then */
void open_place_picker(GtkWidget *parent, Session *session, MediaCache *media, void (*sent)(gpointer data), gpointer data);
