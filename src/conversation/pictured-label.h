#pragma once

#include <gtk/gtk.h>

#include "media/media-cache.h"

/* Puts the label in a frame that covers its hidden words, and shows pictures among the others, each as large as an emoji
 * there but never larger than its own size. The frame takes the place of the label */
GtkWidget *create_pictured_label(GtkWidget *label);
/* Lays each picture that is narrower than its room at its left with 0, in the middle with 0.5, or at its right with 1 */
void align_pictures(GtkWidget *frame, double align);
/* The request of the picture at this point among the words in the widget, or NULL */
const char *find_picture_at(GtkWidget *widget, double x, double y);
/* Shows markup in which an object replacement character stands for each picture, whose requests are an av of s */
void show_pictured_markup(GtkWidget *frame, const char *markup, GVariant *pictures, MediaCache *media);
