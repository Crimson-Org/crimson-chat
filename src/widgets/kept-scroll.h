#pragma once

#include <gtk/gtk.h>

/* Shows the view from this value as soon as its content is long enough, and keeps it there until the user scrolls */
void keep_scroll(GtkAdjustment *scroll, double value);
