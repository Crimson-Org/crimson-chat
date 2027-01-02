#pragma once

#include "session/session.h"

#define CRIMSON_TYPE_CAMERA_STAGE (crimson_camera_stage_get_type())
G_DECLARE_FINAL_TYPE(CrimsonCameraStage, crimson_camera_stage, CRIMSON, CAMERA_STAGE, GtkWidget)

/* The cameras and shared screens of the voice chat side by side, each as large as fits. A click on a camera makes it large,
 * and another click brings the others back to its size. A screen is large from the start, and a click on a large one fills
 * the display. It only shows while there is something to see */
GtkWidget *create_camera_stage(Session *session);
/* session->call changed */
void show_cameras(CrimsonCameraStage *stage);
