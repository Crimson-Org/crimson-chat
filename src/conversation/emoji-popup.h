#pragma once

#include "conversation/word-popup.h"
#include "media/media-cache.h"
#include "session/session.h"

/* Offers the emoji whose :name: is being typed, and those sent last before the first letter. The room_id is NULL for the open chat,
 * and stays valid as long as the popup */
WordPopup *create_emoji_popup(Session *session, MediaCache *media, GtkTextView *field, const char *room_id);
