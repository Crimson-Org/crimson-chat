#pragma once

#include <gtk/gtk.h>

/* Line drawings that repeat behind the chats. Each is an SVG file among the program's resources with all its lines in
 * one path, so a new one only takes a file */
typedef struct {
	/* The name of the file, and the one that people see */
	char *name, *title;
	/* As the file writes them, since reading them takes a while and most patterns never show */
	char *lines;
	/* How wide and high the piece is that repeats, and how wide its lines are */
	double side, line_width;
} Pattern;

/* Of Pattern, by name */
GPtrArray *get_patterns(void);
/* The first one when there is none with the name */
const Pattern *find_pattern(const char *name);
/* The piece that repeats, at so many pixels to a unit, in a color with the lines cut out of it, so what lies under it
 * shows through them */
GdkTexture *cut_pattern(const Pattern *pattern, const GdkRGBA *color, double scale);
