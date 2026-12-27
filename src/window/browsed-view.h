#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* Shows the scroller with these messages of the browsed list, which loads more before the user reaches its end, or the
 * title when there turn out to be none */
GtkWidget *create_browsed_view(Session *session, GListModel *messages, GtkWidget *scroller, const char *none);
