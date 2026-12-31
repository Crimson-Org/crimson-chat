#pragma once

#include <adwaita.h>

/* The way to the page where the user makes parts of the theme in use their own. It names the theme and those parts */
GtkWidget *create_customize_row(void);
/* Shows the theme that is in use now, and closes the page, which is about how the theme was */
void update_customize_row(GtkWidget *row);
