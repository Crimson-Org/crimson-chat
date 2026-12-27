#pragma once

#include "media/media-cache.h"

/* A map of the world, whose places are in degrees */
#define CRIMSON_TYPE_MAP_VIEW (crimson_map_view_get_type())
G_DECLARE_FINAL_TYPE(CrimsonMapView, crimson_map_view, CRIMSON, MAP_VIEW, GtkWidget)

GtkWidget *crimson_map_view_new(MediaCache *media);
/* Puts the place in the middle. Each level of zoom is twice as close as the one before, and 0 shows the whole world */
void crimson_map_view_show_place(CrimsonMapView *view, double latitude, double longitude, double zoom);
/* Puts the marker on the place, or moves one that the map has. It stands on the place when it aligns to the end, and
 * covers it otherwise */
void crimson_map_view_put_marker(CrimsonMapView *view, GtkWidget *marker, double latitude, double longitude);
/* As crimson_map_view_put_marker, but one that the map has glides there */
void crimson_map_view_slide_marker(CrimsonMapView *view, GtkWidget *marker, double latitude, double longitude);
/* Keeps the marker in the middle wherever it glides, or none for NULL */
void crimson_map_view_follow_marker(CrimsonMapView *view, GtkWidget *marker);
/* Lets the user move and zoom the map */
void crimson_map_view_let_move(CrimsonMapView *view);
/* Tells the place that the user clicks, or the one in the middle when they press Enter */
void crimson_map_view_let_pick(CrimsonMapView *view, void (*picked)(double latitude, double longitude, gpointer data),
	gpointer data);
/* Zooms by this many levels around the middle */
void crimson_map_view_zoom(CrimsonMapView *view, double levels);
