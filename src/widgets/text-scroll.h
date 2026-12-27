#pragma once

#include <gtk/gtk.h>

/* For texts that may be longer than the scroller: the keyboard scrolls through them rather than step from one to the next, and
 * a click in a text leaves it where it is rather than scroll to its start */
void scroll_text_with_keyboard(GtkWidget *scroller);
