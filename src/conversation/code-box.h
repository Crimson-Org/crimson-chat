#pragma once

#include <gtk/gtk.h>

/* A block of code in a frame from create_pictured_label, below the name of its language and a button that copies it. The
 * language is what the sender calls it, or empty */
GtkWidget *create_code_box(GtkWidget *frame, GtkLabel *code, const char *language);
/* Copies code that a message shows, and tells that it did */
void copy_code(GtkWidget *widget, const char *code);
