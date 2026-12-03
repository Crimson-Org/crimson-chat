#pragma once

#include "session/model.h"

#define CRIMSON_TYPE_ROW_LIST (row_list_get_type())
G_DECLARE_FINAL_TYPE(RowList, row_list, CRIMSON, ROW_LIST, GObject)

/* The rows of a chat as a list of messages: every spoken message, and the first event of each run of events that
 * follow each other on the same day, which stands for the whole run. Joins and leaves stay out while hidden. Every row draws something, since a list
 * view makes only 200 rows around its place and guesses the rest, which loses the messages behind a run of empty
 * rows */
RowList *create_row_list(GListModel *messages, gboolean shows_membership);
void show_row_list_membership(RowList *list, gboolean shows_membership);
/* The last moment read, which a line in the chat marks, and which starts a new run where it falls inside one */
void set_row_list_read_line(RowList *list, gboolean has_line, gint64 time);
/* Whether the line sits between a message and the one shown before it */
gboolean starts_unread_row(RowList *list, CrimsonMessage *message, CrimsonMessage *previous);
/* The events the row at a position stands for, oldest first, which the room keeps alive */
GPtrArray *list_row_events(RowList *list, guint position);
