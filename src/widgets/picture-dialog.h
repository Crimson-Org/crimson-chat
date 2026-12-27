#pragma once

#include <gtk/gtk.h>

/* Asks for a file with a picture, one that the filter lets through or, without a filter, any that GdkPixbuf reads. The
 * answer is that of gtk_file_dialog_open */
void ask_for_picture(GtkWidget *widget, GtkFileFilter *filter, GAsyncReadyCallback picked, gpointer data);
