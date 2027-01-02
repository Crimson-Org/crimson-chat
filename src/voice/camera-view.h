#pragma once

#include "session/session.h"

#define CRIMSON_TYPE_CAMERA_VIEW (crimson_camera_view_get_type())
G_DECLARE_FINAL_TYPE(CrimsonCameraView, crimson_camera_view, CRIMSON, CAMERA_VIEW, GtkWidget)

/* The pictures of one camera or screen, and nothing until the first, which the "started" signal tells of. Then
 * "measured" tells each second how many came in it. A camera fills its
 * place, and a screen always shows whole. The user sees themselves as in a mirror */
GtkWidget *create_camera_view(Session *session, const char *name, gboolean is_screen);
/* The event of the engine for each one with a new picture */
void apply_picture(Session *session, GVariantDict *event);
