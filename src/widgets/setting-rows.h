#pragma once

#include <adwaita.h>

/* The parts that rows of settings are made of. Each button is ready to be the suffix of a row */
GtkWidget *create_suffix_button(const char *label, GCallback clicked, gpointer data);
GtkWidget *create_icon_button(const char *icon, const char *tooltip, GCallback clicked, gpointer data);
/* A row to click, whose icon shows what kind of place it opens */
GtkWidget *create_opening_row(const char *title, const char *icon);
/* The subtitle is NULL where the title says it all */
GtkWidget *create_switch_row(const char *title, const char *subtitle, gboolean is_on);
GtkWidget *create_combo_row(const char *title, const char *const *choices, guint selected);
/* A slider that changes the number in the preferences and saves it, and then calls `apply` when there is one */
GtkWidget *create_percent_row(const char *title, int least, int most, int *choice, void (*apply)(void));
