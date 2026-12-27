#pragma once

#include "conversation/message.h"
#include "media/media-cache.h"
#include "session/session.h"

/* What the web page that a message links to says about itself. The card has one size, whatever the page says and
 * before it says anything, so the chat never moves */
typedef struct LinkCard LinkCard;

/* The widget owns the card */
LinkCard *create_link_card(Session *session, MediaCache *media);
GtkWidget *get_link_widget(LinkCard *card);
/* Shows the link of the message, or hides for a message without one, and asks for the page unless it is known */
void show_link_card(LinkCard *card, CrimsonMessage *message);
/* Follows the answer about this link, when the card waits for it */
void refresh_link_card(LinkCard *card, const char *link);
