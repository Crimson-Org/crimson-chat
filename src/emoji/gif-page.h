#pragma once

#include "emoji/emoji-page.h"
#include "media/media-cache.h"

/* The GIFs of KLIPY to pick from, the popular ones first */
GtkWidget *create_gif_page(Session *session, MediaCache *media, PagePicked picked, gpointer data);
