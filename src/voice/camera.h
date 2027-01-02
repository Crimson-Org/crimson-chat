#pragma once

#include "session/session.h"

typedef enum {
	CAMERA_CLOSED,
	/* None is connected */
	CAMERA_MISSING,
	/* No picture came yet */
	CAMERA_STARTING,
	CAMERA_RUNNING,
	CAMERA_FAILED,
} CameraState;

/* The name of the user's own camera, as the engine tells it too */
#define OWN_CAMERA "own-camera"

/* Opens the camera of the user, whose pictures go to the engine, until close_camera was called as often. Each change of its
 * state is reported as one of the voice chat */
void open_camera(Session *session);
void close_camera(void);
/* Goes on with the camera that the user picked just now, also after one that failed */
void move_camera(void);
CameraState get_camera_state(void);
