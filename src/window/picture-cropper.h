#pragma once

#include <gtk/gtk.h>

/* Gets the path of a new file with the cropped picture, which its reader deletes, and the same picture to show */
typedef void (*PictureCropped)(const char *path, GdkTexture *picture, gpointer data);

/* Shows the picture in the file under the shape it will have, a circle or the rounded square of a space, where the user
 * moves and zooms it. The answer comes when they save it, unless the parent has left its window by then */
void open_picture_cropper(GtkWidget *parent, GFile *file, gboolean is_space, PictureCropped cropped, gpointer data);
