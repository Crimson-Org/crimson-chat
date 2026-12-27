#pragma once

#include <gtk/gtk.h>

/* A round button for the lower right corner of the chat. Its revealer fades it, and lets the mouse through to the
 * messages while it is hidden */
GtkWidget *create_corner_button(const char *icon, const char *tooltip);
GtkWidget *create_corner_revealer(GtkWidget *child);
/* The same with a number on top, in its revealer. The callback gets only the data */
GtkWidget *create_counting_button(const char *icon, const char *tooltip, GCallback clicked, gpointer data);
/* A number of 0 is left out */
void show_counting_button(GtkWidget *revealer, gboolean is_shown, guint count);
