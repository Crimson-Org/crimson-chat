#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* Writes a new poll for the open chat */
void open_poll_editor(GtkWidget *parent, Session *session, void (*sent)(gpointer data), gpointer data);
