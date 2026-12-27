#pragma once

#include <gtk/gtk.h>

/* Asks for the words and the address of the link at the selection, or of a new one there */
void open_link_editor(GtkWidget *parent, GtkTextBuffer *buffer);
