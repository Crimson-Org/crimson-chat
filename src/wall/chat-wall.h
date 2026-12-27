#pragma once

#include <gtk/gtk.h>

/* What lies behind the chats, as the user chose it: grain, one color, a pattern or a picture. It has the property
 * "color", the color of the wall that shows */
#define CRIMSON_TYPE_CHAT_WALL (crimson_chat_wall_get_type())
G_DECLARE_FINAL_TYPE(CrimsonChatWall, crimson_chat_wall, CRIMSON, CHAT_WALL, GtkWidget)

GtkWidget *create_chat_wall(GtkWidget *child);
/* Shows the choice on every wall, at the start and each time it changed */
void apply_wall_choice(void);

/* A sign that the page on the wall is on its way */
GtkWidget *create_wall_spinner(void);

/* Whether the user ever chose a picture, which shows again when they go back to it */
gboolean has_wall_picture(void);
/* Tells whether the file was a picture that could be kept */
typedef void (*WallPictureFunction)(gboolean is_kept, gpointer data);
/* Keeps a copy of the file as the picture of the wall, so it stays when the file goes */
void use_wall_picture(const char *path, WallPictureFunction finished, gpointer data);
