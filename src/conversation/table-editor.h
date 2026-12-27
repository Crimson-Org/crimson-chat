#pragma once

#include <gtk/gtk.h>

/* Shows the cells of the table at the selection to change them, or of a new one there */
void open_table_editor(GtkWidget *parent, GtkTextBuffer *buffer);
