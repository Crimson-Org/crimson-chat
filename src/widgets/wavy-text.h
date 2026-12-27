#pragma once

#include <gtk/gtk.h>

/* A text field that draws a red wave below parts of its text. The wave of GTK itself is a row of dots as thin as the
 * font's underline, which is hard to see */
#define CRIMSON_TYPE_WAVY_TEXT (crimson_wavy_text_get_type())
G_DECLARE_FINAL_TYPE(CrimsonWavyText, crimson_wavy_text, CRIMSON, WAVY_TEXT, GtkTextView)

/* Moves the start and the end around the next text before the limit that gets a wave, or says that there is none */
typedef gboolean (*WaveFinder)(GtkTextIter *start, GtkTextIter *end, const GtkTextIter *limit, gpointer data);

GtkWidget *create_wavy_text(void);
/* It is asked at each drawing, and only for the text that shows */
void set_wave_finder(CrimsonWavyText *text, WaveFinder find, gpointer data);
/* The part of the text that shows, with nothing cut that has no space in it */
void get_shown_text(CrimsonWavyText *text, GtkTextIter *start, GtkTextIter *end);
