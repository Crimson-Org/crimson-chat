#pragma once

#include "app/preferences.h"
#include "session/session.h"

/* Opens the microphone or the speakers for voice chat, until close_sound was called as often */
void open_sound(Session *session, MediaDeviceKind kind);
void close_sound(MediaDeviceKind kind);
/* Goes on with the device that the user picked just now */
void move_sound(MediaDeviceKind kind);
