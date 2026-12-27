#pragma once

#include "session/session.h"

/* The chat that a question is about, kept apart from the view that asks, which may close or show another chat before
 * the answer. It is the data of ask_question, with free_asked_room */
typedef struct {
	Session *session;
	char *room_id;
} AskedRoom;

AskedRoom *create_asked_room(Session *session, const char *room_id);
void free_asked_room(gpointer asked);
