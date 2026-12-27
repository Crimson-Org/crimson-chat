#pragma once

#include <gtk/gtk.h>

/* A list view keeps the rows in sight where they are, so a heading or a row that appears above them hides above its
 * top. This keeps a list that is at its very top there, until the user scrolls, which moves it smoothly */
typedef struct ListTop ListTop;

/* It lasts as long as the scroller around the view */
ListTop *hold_list_top(GtkScrolledWindow *scroller, GtkListView *view);
void go_to_list_top(ListTop *top);
void leave_list_top(ListTop *top);
