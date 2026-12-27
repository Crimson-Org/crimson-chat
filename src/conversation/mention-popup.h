#pragma once

#include "conversation/word-popup.h"
#include "session/session.h"

/* Offers the people of the room, or of the open chat for NULL, whose name starts as the @word being typed */
WordPopup *create_mention_popup(Session *session, GtkTextView *field, const char *room_id);
