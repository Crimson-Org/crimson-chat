#pragma once

#include "session/session.h"

/* A slider beside a speaker for how loud one person is */
GtkWidget *create_person_volume(Session *session, const char *user);
/* The same after another one may have changed it */
void show_person_volume(GtkWidget *volume);
