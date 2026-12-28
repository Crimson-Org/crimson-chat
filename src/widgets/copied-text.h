#pragma once

#include <gtk/gtk.h>

/* Copies the text and tells that it did */
void copy_with_toast(GtkWidget *widget, const char *text);
