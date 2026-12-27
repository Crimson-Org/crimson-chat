#pragma once

#include <adwaita.h>

/* Shows where the keyboard is only while the user moves it with Tab or the arrow keys, until the next click, as a web
 * browser does */
void tidy_focus_ring(GtkWindow *window);
/* As tidy_focus_ring, and nothing keeps the keyboard that has no use for it. A button that was clicked, or that got it from
 * something on its way out, gives it to rest, which moves it to where the user writes. In a dialog, where Escape would
 * reach the window behind without it, it goes to the dialog instead */
void keep_focus_at_rest(AdwApplicationWindow *window, void (*rest)(gpointer data), gpointer data);
