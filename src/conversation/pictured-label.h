#pragma once

#include <gtk/gtk.h>

#include "media/media-cache.h"

/* Puts the label in a frame that covers its hidden words, and shows pictures among the others, each as large as an emoji
 * there but never larger than its own size. The frame takes the place of the label */
GtkWidget *create_pictured_label(GtkWidget *label);
/* Shows markup in which an object replacement character stands for each picture, whose requests are an av of s */
void show_pictured_markup(GtkWidget *frame, const char *markup, GVariant *pictures, MediaCache *media);
