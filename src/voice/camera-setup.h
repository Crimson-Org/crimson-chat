#pragma once

#include <adwaita.h>

#include "session/session.h"

/* Whether the user should see themselves and pick a camera before the others see them */
gboolean needs_camera_page(void);
/* The camera of the user, and the picture of it, which opens the camera while it shows */
AdwNavigationPage *create_camera_page(Session *session, GCallback clicked, gpointer data);
/* The same for the settings, where the picture shows once the user asks for it */
GtkWidget *create_camera_group(Session *session);
