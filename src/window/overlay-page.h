#pragma once

#include <adwaita.h>

#include "session/session.h"

/* The switch for the overlay of voice chat, and the way to the page that changes how it looks. It is for the settings
 * dialog */
GtkWidget *create_overlay_group(Session *session);
