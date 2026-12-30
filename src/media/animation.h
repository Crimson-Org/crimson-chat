#pragma once

#include <gtk/gtk.h>

/* A picture that moves while something draws it, and rests while nothing does */
#define CRIMSON_TYPE_ANIMATION (crimson_animation_get_type())
G_DECLARE_FINAL_TYPE(CrimsonAnimation, crimson_animation, CRIMSON, ANIMATION, GObject)

/* Reads the first frame, on any thread. Gives NULL for a picture that stands still */
GdkPaintable *crimson_animation_new(GBytes *bytes);

/* Stops all of them at the frame they show, or lets them go on from there */
void rest_animations(gboolean are_resting);
