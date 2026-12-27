#pragma once

#include <gtk/gtk.h>

/* Puts the label in a frame that covers its hidden words, which are those with an alpha of 1, as the engine writes them in
 * markup. The frame takes the place of the label */
GtkWidget *create_covered_label(GtkWidget *label);
/* Gives a label whose words changed the name that a screen reader says, with this in place of its hidden words */
void name_covered_label(GtkLabel *label, const char *cover);
/* Shows a line of the engine, in which a mark stands on both sides of each part to hide */
void show_covered_line(GtkLabel *label, const char *line);
