#pragma once

#include <gtk/gtk.h>

/* Lays out the text of a message with its time in the corner: beside the last line when both fit, or else on a line of
 * its own below. The text is the widget's first child and ends with the given label, and the time is the last
 * child, which may be hidden */
GtkLayoutManager *create_meta_layout(GtkLabel *last);
/* Whether the time of the widget lies over the corner of its text instead, and takes no room of its own */
void lay_meta_over(GtkWidget *widget, gboolean is_over);
