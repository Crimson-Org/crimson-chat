#pragma once

#include <adwaita.h>

/* A bar at the top of the window, tall enough for a name with a line of text under it */
GtkWidget *create_title_bar(void);

/* The button keeps its own size, where the bar would stretch it to its height */
void pack_title_button(GtkWidget *bar, GtkPackType side, GtkWidget *button);

/* Gives the bar a title button that keeps its text in the middle of the bar. What lies beside the text in the button does
 * not count, and the text moves aside only when buttons are in its way */
void add_centred_title(GtkWidget *bar, GtkWidget *button, GtkWidget *text);
