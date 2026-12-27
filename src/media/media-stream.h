#pragma once

#include <gtk/gtk.h>

/* A stream that plays the bytes, or NULL when the system has no memory for them */
GtkMediaStream *open_media_stream(GBytes *bytes);
