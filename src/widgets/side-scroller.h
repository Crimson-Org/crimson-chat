#pragma once

#include <gtk/gtk.h>

/* Shows a child that may be wider than its room. It takes the width that there is down to its least one, and scrolls
 * sideways from there on, with its bar on a line of its own below it. The place is how far it is scrolled, or NULL to start
 * at its first side */
GtkWidget *create_side_scroller(GtkWidget *child, GtkAdjustment *place);
/* The wheel over the widget scrolls the place along, for where nothing scrolls up and down */
void turn_wheel_sideways(GtkWidget *widget, GtkAdjustment *place);
