#pragma once

#include <adwaita.h>

/* Gives the bar a title button that keeps its text in the middle of the bar. What lies beside the text in the button does
 * not count, and the text moves aside only when buttons are in its way */
void add_centred_title(AdwHeaderBar *header, GtkWidget *button, GtkWidget *text);
