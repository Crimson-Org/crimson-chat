#pragma once

#include <adwaita.h>

#define SLIDER_WIDTH 240

/* The parts that rows of settings are made of. Each button is ready to be the suffix of a row */
GtkWidget *create_suffix_button(const char *label, GCallback clicked, gpointer data);
GtkWidget *create_icon_button(const char *icon, const char *tooltip, GCallback clicked, gpointer data);
/* A row to click, whose icon shows what kind of place it opens */
GtkWidget *create_opening_row(const char *title, const char *icon);
/* The subtitle is NULL where the title says it all */
GtkWidget *create_switch_row(const char *title, const char *subtitle, gboolean is_on);
GtkWidget *create_combo_row(const char *title, const char *const *choices, guint selected);
/* One whose choices are too long for the end of the row, so the chosen one is below the title */
GtkWidget *create_long_combo_row(const char *title, const char *const *choices, guint selected);
/* Each of these changes a choice in the preferences and saves it, and then calls `apply` when there is one */
GtkWidget *create_kept_switch_row(const char *title, const char *subtitle, gboolean *choice, void (*apply)(void));
/* The number of one of the choices, also of an enum */
GtkWidget *create_kept_combo_row(const char *title, const char *const *choices, int *choice, void (*apply)(void));
/* A number to type or step, for the few that are counted */
GtkWidget *create_kept_number_row(const char *title, int least, int most, int *choice, void (*apply)(void));
/* Only the slider, which the scroll wheel passes by */
GtkWidget *create_slider(const char *title, int least, int most, int value);
/* It tells its number as a percentage beside it */
void show_percent(GtkWidget *slider);
/* A kept one, as above. `scale` gets the slider itself */
GtkWidget *create_slider_row(const char *title, int least, int most, int *choice, void (*apply)(void), GtkWidget **scale);
/* The same with show_percent */
GtkWidget *create_percent_row(const char *title, int least, int most, int *choice, void (*apply)(void));
