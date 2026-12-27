#pragma once

#include <gtk/gtk.h>

/* What a picture, video or sound says about itself before it is sent. Each part is 0 or NULL when it says nothing */
typedef struct {
	/* In pixels, as it shows */
	int width, height;
	/* In milliseconds */
	gint64 duration;
	/* The picture, or an early moment of the video, no larger than a chat ever shows it */
	GdkPixbuf *preview;
} MediaFacts;

/* Reads the picture as the camera held it, no larger than this, on any thread */
GdkPixbuf *read_upright_picture(const char *path, int most_width, int most_height, GError **error);
/* The picture as GTK shows it, made on any thread */
GdkTexture *make_texture(GdkPixbuf *pixels);
/* Opens the file, which may take a while, so only a thread calls it */
MediaFacts probe_media(const char *path, const char *mime);
/* The bytes of the preview as a file, with its kind of file */
GBytes *encode_preview(GdkPixbuf *preview, const char **mime);
