#pragma once

#include "emoji/tile-grid.h"
#include "media/media-cache.h"
#include "session/session.h"

/* Hears the emoji or the code of the sticker that the user picked in the grid, by a click or else a key */
typedef void (*PagePicked)(TileGrid *grid, const char *what, gboolean is_click, gpointer data);

/* Every emoji to pick from: those sent last, those of the packs in the chat, then each group. Without the media, there are
 * no packs, such as for reactions. The room_id is NULL for the open chat, and stays valid as long as the page */
GtkWidget *create_emoji_page(Session *session, MediaCache *media, const char *room_id, PagePicked picked, gpointer data);
