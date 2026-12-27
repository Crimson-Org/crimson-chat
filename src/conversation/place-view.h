#pragma once

#include "conversation/message.h"
#include "media/media-cache.h"
#include "session/session.h"
#include "widgets/map-view.h"

/* A large map of the place that the message shares, to move and zoom. With a live place, it shows everyone in the open
 * chat who shares theirs */
void view_place(GtkWidget *parent, Session *session, MediaCache *media, CrimsonMessage *message);
/* The pin that marks a place, which stands on it */
GtkWidget *create_place_pin(void);
/* The buttons that zoom the map, to lay over its corner */
GtkWidget *create_zoom_buttons(CrimsonMapView *map);
/* The picture of the sender, which marks where they are */
GtkWidget *create_place_face(void);
void show_place_face(GtkWidget *face, CrimsonMessage *message);
