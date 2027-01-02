#pragma once

#include <gst/gst.h>

#include "session/engine.h"

/* The pictures of a camera or a screen on their way to the engine, until the film is closed */
typedef struct Film Film;

typedef struct {
	/* Where the pictures come from, which the film takes over, and which of its formats to use */
	GstElement *source;
	const GstCaps *format;
	/* What makes raw pictures of them that are no more than wanted, such as "jpegdec", or NULL */
	const char *step;
	/* Larger ones shrink to this */
	int most_width, most_height;
	gboolean is_screen;
	/* The first picture came */
	void (*started)(gpointer data);
	/* It failed or the source is gone, and the film is still to be closed */
	void (*ended)(gpointer data);
	gpointer data;
} FilmPlan;

/* NULL when the source does not give the format, and then it is gone */
Film *open_film(Engine *engine, const FilmPlan *plan);
void close_film(Film *film);
