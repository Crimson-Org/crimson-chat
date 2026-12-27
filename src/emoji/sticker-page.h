#pragma once

#include "emoji/emoji-page.h"
#include "media/media-cache.h"

/* The user's own stickers and those of the packs in the chat to pick from, with a button that makes one of a picture */
GtkWidget *create_sticker_page(Session *session, MediaCache *media, PagePicked picked, gpointer data);
