#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* Pictures, each decoded once off the main thread and shared by every widget that shows it */
typedef struct MediaCache MediaCache;

MediaCache *create_media_cache(Session *session);
/* Shows the media of the request in the GtkPicture or AdwAvatar once it is there, asking the engine for it the first time. An empty
 * request clears the picture */
void show_cached_media(MediaCache *cache, GtkWidget *picture, const char *request);
/* Shows the media of the request as show_cached_media does, and until it is there what the widget may already have of the
 * smaller request, so a sharp picture takes the place of its small one. Returns whether it was there already */
gboolean show_media_over(MediaCache *cache, GtkWidget *picture, const char *request, const char *smaller);
/* Runs when the media that the widget waits for could not load, each time that happens, even when the widget has left its
 * window */
void follow_media_failure(GtkWidget *picture, void (*failed)(GtkWidget *picture, gpointer data), gpointer data);
/* Hands over the bytes of the request once they are there, or NULL when they could not load. The data names who asked, for
 * cancel_bytes, which must come before the data goes */
void load_bytes(MediaCache *cache, const char *request, void (*loaded)(GBytes *bytes, gpointer data), gpointer data);
void cancel_bytes(MediaCache *cache, gpointer data);
/* The bytes of a request arrived, or NULL when it could not load */
void receive_media(MediaCache *cache, const char *request, GBytes *bytes);
/* Asks again for what could not load, such as once the server can be reached */
void load_failed_pictures(MediaCache *cache);
/* Forgets every picture, such as when another chat opens */
void clear_media_cache(MediaCache *cache);
/* A picture as small as an icon */
GtkWidget *create_icon_picture(MediaCache *cache, const char *request);
