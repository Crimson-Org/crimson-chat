#pragma once

#include <gtk/gtk.h>

/* Centred text on as many lines as it needs */
GtkWidget *create_wrapped_label(const char *text);
