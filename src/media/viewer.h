#pragma once

#include <adwaita.h>

#include "conversation/message.h"
#include "media/media-cache.h"

/* The picture or video of a message in the open chat over the whole screen, with the ways to go on to the others that
 * the chat holds and to save, copy, forward or delete it */
void view_message(GtkWidget *parent, Session *session, MediaCache *media, CrimsonMessage *message);
/* The same for a picture that no message holds, such as that of a person */
void view_picture(GtkWidget *parent, Session *session, MediaCache *media, const char *name, const char *request);
/* The same for one of the files that wait to be sent, a list of CrimsonMessage with the last one first, where the others
 * are only to look at too */
void view_waiting(GtkWidget *parent, Session *session, MediaCache *media, GListModel *files, CrimsonMessage *shown);
/* Closes it when what it shows goes, such as when another chat opens */
void close_open_viewer(void);
/* Shows and takes the toast, over what the viewer shows, unless it is closed */
gboolean show_viewer_toast(AdwToast *toast);
/* Asks where the whole file of the request goes, and saves it there */
void ask_where_to_save(GtkWidget *parent, Session *session, const char *name, const char *request);
