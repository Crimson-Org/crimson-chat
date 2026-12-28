#pragma once

#include <adwaita.h>

#include "session/session.h"

/* The pictures of people, chats and spaces, which every part of the window shows from one cache */
void start_avatars(Session *session);
/* Shows the picture the request names, over the initials of the name, which stay until it is there and when there is
 * none. A picture that moves does so while the pointer rests on it */
void show_avatar(AdwAvatar *avatar, const char *name, const char *request);
/* A large avatar, the child of the button, which shows the whole picture and opens it on a click while there is one */
GtkWidget *create_avatar_button(int size);
void show_avatar_button(GtkWidget *button, const char *name, const char *request);
/* The bytes of a request arrived, or NULL when it could not load */
void receive_avatar(const char *request, GBytes *bytes);
/* Asks again for the pictures that could not load */
void load_failed_avatars(void);
/* Forgets every picture, such as those of an account that signed out */
void clear_avatars(void);
