#pragma once

#include <adwaita.h>

/* A row that picks one color of the user's own look of the chats, from where it lies there */
GtkWidget *create_color_row(const char *title, char **color);
void name_color_row(GtkWidget *row, const char *title);
/* Has the button show another color, which picks nothing */
void show_row_color(GtkWidget *row, const GdkRGBA *color);
