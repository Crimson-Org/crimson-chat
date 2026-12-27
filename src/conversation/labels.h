#pragma once

#include <gtk/gtk.h>

/* A label with this CSS class that starts at the left and wraps, also inside a long word */
GtkWidget *create_label(const char *css_class);
/* The same, in the middle of its line */
GtkWidget *create_centered_label(const char *css_class);
/* Whether a word is so long that breaking it as a word takes Pango seconds, such as a file that was pasted as text. Its time
 * grows with the square of the length, but not when the lines break at any letter */
gboolean has_endless_word(const char *text);
/* A length of time in milliseconds, such as 1:05 */
char *describe_length(gint64 milliseconds);
