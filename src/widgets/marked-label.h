#pragma once

#include <gtk/gtk.h>

/* Puts the label in a frame that covers its hidden words, lays a pill around each person and chat, and draws a line under any
 * other link. The engine marks these words in markup by an alpha. The frame takes the place of the label */
GtkWidget *create_marked_label(GtkWidget *label);
/* Spaces the letters beside each pill, so it has room among the words. Returns whether the label has any. The label is in a
 * window, since GTK may keep the font that a label has outside one */
gboolean add_pill_room(PangoAttrList *attributes, GtkLabel *label);
/* Gives a label whose words changed the name that a screen reader says, with this in place of its hidden words.
 * The label is in a window here too */
void name_covered_label(GtkLabel *label, const char *cover);
/* Shows a line of the engine, in which a mark stands on both sides of each part to hide */
void show_covered_line(GtkLabel *label, const char *line);
