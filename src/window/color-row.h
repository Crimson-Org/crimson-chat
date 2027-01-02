#pragma once

#include <adwaita.h>

/* A row that picks a color in the preferences and saves it after `apply` */
GtkWidget *create_color_row(const char *title, char **color, void (*apply)(void));
void name_color_row(GtkWidget *row, const char *title);
/* Has the button show another color, which picks nothing */
void show_row_color(GtkWidget *row, const GdkRGBA *color);
