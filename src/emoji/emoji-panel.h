#pragma once

#include <gtk/gtk.h>

#include "media/media-cache.h"
#include "session/session.h"

typedef struct {
	/* The panel stays open for further picks, unless this closes it */
	void (*emoji_picked)(GtkWidget *panel, const char *emoji, gpointer data);
	/* The panel has closed, and gives the code of the sticker or GIF. A panel with NULL here has only emoji */
	void (*sticker_picked)(const char *code, gpointer data);
	void (*gif_picked)(const char *code, gpointer data);
} EmojiPanelEvents;

/* A popover to pick emoji, stickers and GIFs from. After a click on an emoji, what the user types goes in the field, or stays in
 * the search for NULL. A key that picked leaves the keyboard in the search, where Enter picks again rather than sends.
 * The room_id is NULL for the open chat, and stays valid as long as the panel */
GtkWidget *create_emoji_panel(Session *session, MediaCache *media, const char *room_id, GtkWidget *field,
	const EmojiPanelEvents *events, gpointer data);
/* Finds the place for the panel to open in at the rectangle of the widget, which must be in a window. The panel stays
 * inside that, since its previews show there */
void place_emoji_panel(GtkWidget *panel, GtkWidget *widget, const GdkRectangle *pointed);
