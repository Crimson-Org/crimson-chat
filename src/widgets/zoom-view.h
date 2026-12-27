#pragma once

#include <gtk/gtk.h>

/* Shows one picture or video in the middle of all the room it has, scaled down to fit. The wheel or two fingers zoom it
 * where the pointer is, and a drag moves it */
#define CRIMSON_TYPE_ZOOM_VIEW (crimson_zoom_view_get_type())
G_DECLARE_FINAL_TYPE(CrimsonZoomView, crimson_zoom_view, CRIMSON, ZOOM_VIEW, GtkWidget)

/* The size of the child in pixels is 0 while unknown, and a GtkPicture then has the size of what it shows */
GtkWidget *crimson_zoom_view_new(GtkWidget *child, int width, int height);
/* From now on the size of what the GtkPicture shows is the only one that counts */
void crimson_zoom_view_trust_child(CrimsonZoomView *view);
/* Zooms by this many steps of the wheel around the middle */
void crimson_zoom_view_zoom(CrimsonZoomView *view, double steps);
/* Turns the child a quarter to the left */
void crimson_zoom_view_turn(CrimsonZoomView *view);
