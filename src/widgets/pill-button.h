#pragma once

#include <gtk/gtk.h>

/* `style` is a class of the theme, such as suggested-action, or NULL for a plain button */
GtkWidget *create_pill_button(const char *text, const char *style);

/* One for work that takes a while. It keeps its size and place, and a spinner takes the place of its words once the
 * work has lasted a moment */
GtkWidget *create_busy_button(const char *text, const char *style);
void set_button_busy(GtkWidget *button, gboolean is_busy);
