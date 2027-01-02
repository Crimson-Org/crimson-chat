#pragma once

#include <gtk/gtk.h>

/* Those who talk, as the overlay shows them by the choices in the preferences. The settings show a sample with the same
 * list */

/* `changed` runs each time it may show something else. The list is hidden while it shows nobody, and a sample is smaller */
GtkWidget *create_overlay_list(gboolean is_sample, void (*changed)(GtkWidget *list, gpointer data), gpointer data);
/* Of Talker, in the order that they show, and called again when one of them starts or stops */
void show_overlay_people(GtkWidget *list, GPtrArray *talkers);
/* The choices changed, for every list */
void apply_overlay_look(void);
/* Where on the screen it lies, or where the middle is */
GtkAlign get_overlay_column(void);
GtkAlign get_overlay_line(void);
/* From the edge, in pixels */
int get_overlay_distance(void);
