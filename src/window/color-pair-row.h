#pragma once

#include <adwaita.h>

/* The two colors that something on the walls runs between, where they lie in the preferences and what each is called */
typedef struct {
	const char *title, *detail, *start_name, *end_name;
	char **start, **end;
} ColorPair;

/* A row that picks both colors. While they are the user's own it also has the way back, since the colors of the app are
 * hard to pick again */
GtkWidget *create_color_pair_row(const ColorPair *pair);
/* A button that picks one color, for a row of its own */
GtkWidget *create_color_button(const char *tooltip);
