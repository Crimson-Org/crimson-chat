#pragma once

#include <gio/gio.h>

#define CRIMSON_TYPE_SHOWN_MESSAGES (shown_messages_get_type())
G_DECLARE_FINAL_TYPE(ShownMessages, shown_messages, CRIMSON, SHOWN_MESSAGES, GObject)

/* The part of the chat's messages that has rows. A list view makes 200 rows at once around its place, which holds the
 * window up, so a chat opens with the rows that fill its view and gets others a few at a time as the user nears them */
ShownMessages *create_shown_messages(GListModel *messages);
/* The next chat opens with its newest messages, as many as fill this height */
void set_opening_height(ShownMessages *shown, int height);
/* Shows only the messages around a position in the chat, as many as fill this height on each side */
void show_messages_around(ShownMessages *shown, guint position, int height);
/* Shows this many more on each side, and tells whether there were any */
gboolean show_more_messages(ShownMessages *shown, guint above, guint below);
/* The position in the chat of the first message with a row */
guint get_first_shown(ShownMessages *shown);
gboolean has_newest_shown(ShownMessages *shown);
