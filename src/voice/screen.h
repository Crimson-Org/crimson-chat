#pragma once

#include "session/session.h"

/* The screen or window that the user shows the others in the voice chat, which the desktop asks them to pick */

/* Whether the desktop can do it, which is known a moment after the first question. Each change is reported as one of the
 * voice chat */
gboolean can_share_screen(Session *session);
/* Asks the user what to share. The window is the one that they see the question over */
void share_screen(GtkWindow *window);
void stop_screen(void);
/* Whether the user picks, or shares already */
gboolean is_sharing_screen(void);
/* The others see it */
gboolean is_screen_seen(void);
/* Whether the others hear what the computer plays while they see the screen, which the user chooses for the next time too */
void share_screen_sound(gboolean is_shared);
/* Only for now */
void stop_screen_sound(void);
/* They hear it */
gboolean is_screen_heard(void);
