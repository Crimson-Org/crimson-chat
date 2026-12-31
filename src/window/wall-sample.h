#pragma once

#include <adwaita.h>

/* A small chat on a wall, which shows each change of the look at once */
GtkWidget *create_wall_sample(void);
/* Gives the emoji in it the skin color of the preferences */
void show_sample_emoji(GtkWidget *sample);
/* The group has the sample as its next row, from edge to edge */
void add_wall_sample(AdwPreferencesGroup *group, GtkWidget *sample);
