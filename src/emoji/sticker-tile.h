#pragma once

#include "emoji/tile-preview.h"
#include "media/media-cache.h"
#include "session/sticker.h"

/* The picture of a sticker or a GIF as a tile of a grid, whole and with round corners */
GtkWidget *create_sticker_tile(void);
/* The GtkPicture in it */
GtkWidget *get_tile_picture(GtkWidget *tile);
/* Shows the sticker in its tile, or nothing for NULL */
void show_sticker_tile(MediaCache *media, GtkWidget *button, GtkWidget *tile, const CrimsonSticker *sticker);
void preview_sticker(gpointer sticker, TilePreview *preview);
/* Those of the list now, which keeps them while the list changes */
GPtrArray *copy_stickers(GListStore *stickers);
