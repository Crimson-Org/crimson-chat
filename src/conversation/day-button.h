#pragma once

#include "session/session.h"

/* The name of a day, which opens a calendar that goes to another one */
GtkWidget *create_day_button(Session *session);
/* The time is in milliseconds */
void show_day(GtkWidget *button, gint64 time);
void open_calendar(GtkWidget *button);
