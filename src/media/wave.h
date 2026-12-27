#pragma once

#include <gtk/gtk.h>

/* The loudness of a sound along the way, as bars. The part that played is strong and the rest faint */
GtkWidget *create_wave(void);
/* The loudness from 0 to 1 at even steps, or none for bars of one height */
void set_wave_loudness(GtkWidget *wave, const double *loudness, guint count);
/* How much of it is strong, from 0 to 1 */
void set_wave_progress(GtkWidget *wave, double progress);
