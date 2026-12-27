#pragma once

#include "session/session.h"

/* The day of the messages at the top of the view, which floats over them while the user scrolls */
GtkWidget *create_floating_day(Session *session, GtkWidget *view);
/* The user scrolls, so the day shows as soon as the view moves, also by the momentum that is left */
void expect_floating_day(GtkWidget *day);
/* The view moved. The line of a day that is up there itself needs no second one */
void show_floating_day(GtkWidget *day);
void hide_floating_day(GtkWidget *day);
