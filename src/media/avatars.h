#pragma once

#include <adwaita.h>

#include "session/session.h"

/* The pictures of people, chats and spaces, which every part of the window shows from one cache */
void start_avatars(Session *session);
/* Gives a widget the color of a person, chat or space, or none for NULL */
void color_by_id(GtkWidget *widget, const char *id);
/* Shows the picture the request names, over the initials of the name, which stay until it is there and when there is
 * none. They lie on the color of the ID, or on one that follows the name for NULL. A picture that moves does so while
 * the pointer rests on it */
void show_avatar(AdwAvatar *avatar, const char *id, const char *name, const char *request);
void show_room_avatar(AdwAvatar *avatar, CrimsonRoom *room);
/* A large avatar, the child of the button, which shows the whole picture and opens it on a click while there is one */
GtkWidget *create_avatar_button(int size);
void show_avatar_button(GtkWidget *button, const char *id, const char *name, const char *request);
/* Shows a picture that the app has itself, or the initials for NULL, until the one that the button waits for has loaded */
void show_avatar_over(GtkWidget *button, GdkPaintable *picture);
/* The bytes of a request arrived, or NULL when it could not load */
void receive_avatar(const char *request, GBytes *bytes);
/* Asks again for the pictures that could not load */
void load_failed_avatars(void);
/* Forgets every picture, such as those of an account that signed out */
void clear_avatars(void);
