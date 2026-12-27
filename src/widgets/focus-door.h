#pragma once

#include <adwaita.h>

#define CRIMSON_TYPE_FOCUS_DOOR (crimson_focus_door_get_type())
G_DECLARE_FINAL_TYPE(CrimsonFocusDoor, crimson_focus_door, CRIMSON, FOCUS_DOOR, AdwBin)

/* Asks where the keyboard goes when Tab or an arrow key brings it into the child, such as the newest item of a list that
 * would give it to the first. The callback gives it to a widget, or returns FALSE when there is none */
GtkWidget *crimson_focus_door_new(GtkWidget *child, gboolean (*enter)(gpointer data), gpointer data);
