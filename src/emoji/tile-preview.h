#pragma once

#include "media/media-cache.h"

/* A tile of the emoji panel in full size, over the darkened window and panel, while the user holds it */
typedef struct {
	/* The emoji itself, or NULL for a picture */
	const char *text;
	/* The requests of the picture of the tile and of the whole one */
	const char *picture, *whole;
	/* The longest side of the picture */
	int side;
} TilePreview;

/* Puts the content under the layer that shows previews, for the whole of a window */
GtkWidget *create_preview_layer(GtkWidget *content);
void show_tile_preview(GtkWidget *popover, MediaCache *media, const TilePreview *preview);
void fade_tile_preview(GtkWidget *popover);
