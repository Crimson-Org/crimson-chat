#pragma once

#include <gtk/gtk.h>

/* A search field for the top of a dialog. A search field keeps Escape for itself, so this one goes back a page with it,
 * or closes the dialog */
GtkWidget *create_dialog_search(const char *placeholder);
