#pragma once

#include <adwaita.h>

#include "session/session.h"

/* The parts that set up the sound of voice chat, which the guide and the settings share. Each group is an
 * AdwPreferencesGroup */

/* A list of these devices, which keeps the one that the user picks */
GtkWidget *create_device_row(const char *title, MediaDeviceKind kind);
/* The microphone and the speakers, and a test of how the user sounds */
GtkWidget *create_sound_group(Session *session);
/* What opens the microphone: the voice of the user, with how loud it must be, or a key */
GtkWidget *create_talk_group(Session *session);
/* What is done to the voice of the user */
GtkWidget *create_cleaning_group(Session *session);
/* All of them */
void add_voice_groups(AdwPreferencesPage *page, Session *session);
