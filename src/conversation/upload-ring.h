#pragma once

#include <gtk/gtk.h>

/* A round button that stops a file on its way and shows how much of it went up, from 0 to 1. Its cross shows while the
 * pointer is on what the CSS class upload-area is on, or the keyboard on the button */
GtkWidget *create_upload_ring(int size, GCallback clicked, gpointer data);
void set_upload_progress(GtkWidget *button, double progress);
