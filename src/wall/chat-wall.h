#pragma once

#include <gtk/gtk.h>

/* What lies behind the chats, as the theme or the user has it: grain, one color, a pattern or a picture. It has the property
 * "color", the color of the wall that shows */
#define CRIMSON_TYPE_CHAT_WALL (crimson_chat_wall_get_type())
G_DECLARE_FINAL_TYPE(CrimsonChatWall, crimson_chat_wall, CRIMSON, CHAT_WALL, GtkWidget)

GtkWidget *create_chat_wall(GtkWidget *child);
/* Works out the look of the chats and shows it on every wall, at the start and each time it changed */
void apply_wall_choice(void);

/* A sign that the page on the wall is on its way */
GtkWidget *create_wall_spinner(void);

/* Whether there is a picture of the user's for the theme in use, which shows again when they go back to it */
gboolean has_wall_picture(void);
/* Removes the user's pictures of every theme */
void forget_wall_pictures(void);
/* Tells whether the file was a picture that could be kept */
typedef void (*WallPictureFunction)(gboolean is_kept, gpointer data);
/* Keeps a copy of the file as the picture for the theme, so it stays when the file goes */
void use_wall_picture(const char *theme, const char *path, WallPictureFunction finished, gpointer data);
