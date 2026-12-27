#pragma once

#include "conversation/message.h"
#include "session/session.h"

/* A poll in a message: its question and its answers, where a click votes */
typedef struct PollRow PollRow;

/* The widget owns the row */
PollRow *create_poll_row(Session *session);
GtkWidget *get_poll_widget(PollRow *row);
void show_poll(PollRow *row, CrimsonMessage *message);
