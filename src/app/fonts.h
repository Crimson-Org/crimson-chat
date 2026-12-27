#pragma once

#include <gtk/gtk.h>

/* Loads the font that comes with the app, for this program alone */
void load_app_font(void);

/* Every window uses the font and its size of the preferences from now on, and the one of the app in place of a font that
 * is gone */
void apply_font_choice(void);

/* The size of the font in the preferences, which follows each change of this */
GtkAdjustment *get_font_size(void);

/* The family that FONT_OF_COMPUTER stands for */
char *read_computer_font(void);
