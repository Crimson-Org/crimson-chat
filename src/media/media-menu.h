#pragma once

#include <gtk/gtk.h>

#include "conversation/message.h"
#include "media/media-cache.h"

/* What to do with the picture or file of a message. The widget it belongs to gets the actions, such as
 * "media.download", and frees it */
typedef struct MediaMenu MediaMenu;

/* A widget that lies over the chat, such as the viewer, makes way in leave for what the chat's window does. Others
 * give NULL */
MediaMenu *create_media_menu(GtkWidget *widget, Session *session, MediaCache *media, void (*leave)(gpointer data),
	gpointer data);
/* The message that the actions are about from now on */
void set_media_message(MediaMenu *menu, CrimsonMessage *message);
/* Opens the menu at a point of a widget inside the one it belongs to */
void open_media_menu(MediaMenu *menu, GtkWidget *widget, double x, double y);
