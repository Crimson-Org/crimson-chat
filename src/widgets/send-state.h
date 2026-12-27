#pragma once

#include <gtk/gtk.h>

/* Shows how far a message of the user has come: a spinner while it is on its way, one tick once it is sent, two once
 * someone read it and an error sign when it could not be sent */
GtkWidget *create_send_state(void);
void show_send_state(GtkWidget *state, gboolean is_sending, gboolean failed, gboolean is_read);
