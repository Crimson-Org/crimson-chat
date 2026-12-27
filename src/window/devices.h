#pragma once

#include <adwaita.h>

#include "session/session.h"

/* The devices the account is signed in on, each with the ways to confirm it and to sign it out. The list follows the
 * account while it shows */
GtkWidget *create_devices_group(Session *session);
