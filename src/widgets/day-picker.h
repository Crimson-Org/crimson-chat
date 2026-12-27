#pragma once

#include <gtk/gtk.h>

/* A calendar that opens at the day of this time in milliseconds, or today for 0. The day that the user picks goes to
 * "win.go-to-day", as the time when it starts */
GtkWidget *create_day_popover(gint64 time);
