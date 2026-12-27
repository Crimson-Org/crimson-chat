#pragma once

#include <adwaita.h>

/* Adds a list to an AdwPreferencesGroup with a row for each item */
GtkWidget *list_in_group(GtkWidget *group, GListStore *items, GtkListBoxCreateWidgetFunc create_row, gpointer data);
void hide_while_empty(GtkWidget *widget, GListStore *items);
