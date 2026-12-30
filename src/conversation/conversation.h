#pragma once

#include <gtk/gtk.h>

#include "conversation/attachments.h"
#include "session/session.h"

/* The open chat: its messages as Telegram shows them, newest at the bottom, and the box to write in */
GtkWidget *create_conversation(Session *session);
/* Readies the view for a newly opened chat, at its bottom or where the user left it, with the keyboard in the box to write
 * in */
void show_new_conversation(GtkWidget *conversation);
/* The rows of the chat that opened start with the line over this many new messages, once it is found */
void expect_new_messages(GtkWidget *conversation, guint count);
/* The server counted the new messages of the open chat again */
void follow_unread(GtkWidget *conversation, CrimsonRoom *room);
/* Whether each message shows who sent it, as everywhere but in a chat between two people */
void show_senders(GtkWidget *conversation, gboolean names_senders);
/* The avatars of who writes in the open chat hop at the bottom of its messages */
void show_typing(GtkWidget *conversation);
/* A draft the open chat was left with. The one for the box shows unless the user already writes */
void show_draft(GtkWidget *conversation, const Draft *draft);
/* Another part of the chat shows, around the message that the user goes to or at the end, or that message is nowhere */
void show_part_of_chat(GtkWidget *conversation, gboolean is_missing);
/* Goes to the day above the message, which the user asked for with go_to_day. The ID is empty when all are older, which
 * goes to the end of the chat, and NULL when the day could not be found */
void show_found_day(GtkWidget *conversation, const char *event_id);
/* Follows a page of older or newer messages, which may end the wait for the chat */
void show_history(GtkWidget *conversation);
/* Shows what the user may do in the open chat now, and who runs it */
void show_rights(GtkWidget *conversation);
/* More of the message's file went up */
void show_upload(GtkWidget *conversation, CrimsonMessage *message);
/* Other people have read messages, or that shows another way now. Where they were before is not known the first time */
void show_readers(GtkWidget *conversation, gboolean is_first);
/* Shows who has read the messages the way that the user chose */
void show_seen_sign(GtkWidget *conversation);
Attachments *get_attachments_of(GtkWidget *conversation);
/* The words of files that could not go out come back to the box */
void return_words(GtkWidget *conversation, const Draft *returned);
/* Closes what is open over the chat or thread, and keeps where the user is in it, which show_new_conversation returns to.
 * Runs before another opens or the chat hides */
void put_chat_away(GtkWidget *conversation);
/* Forgets every kept place and waiting file, since the next account may be in the same chats */
void forget_account(GtkWidget *conversation);
/* Goes to the message, in its thread unless that is empty */
void go_to_message(GtkWidget *conversation, const char *event_id, const char *thread_id);
/* Gives the keyboard to the newest message in sight, or to the box to write in */
void go_to_messages(GtkWidget *conversation);
/* Goes to the first day with messages from this time on, in milliseconds, or else to the end of the chat */
void go_to_day(GtkWidget *conversation, gint64 start);
void go_to_box(GtkWidget *conversation);
/* The bytes of a picture arrived, or NULL bytes when it could not load */
void show_loaded_media(GtkWidget *conversation, const char *request, GBytes *bytes);
/* The pictures of the open chat */
MediaCache *get_conversation_media(GtkWidget *conversation);
/* Asks again for the pictures that could not load */
void load_failed_media(GtkWidget *conversation);
/* What a web page says about itself arrived */
void show_loaded_link(GtkWidget *conversation, const char *link);
/* Names the days again, such as after midnight, when Today becomes Yesterday */
void show_days_again(GtkWidget *conversation);
/* Puts the header of the chat in a stack, where a bar for the selected messages takes its place while there are any */
GtkWidget *add_selection_bar(GtkWidget *conversation, GtkWidget *header);
/* Leaves the selected messages, and whether there were any */
gboolean end_selection(GtkWidget *conversation);
/* The window became active or inactive, which decides whether the open chat is seen */
void follow_window_activity(GtkWidget *conversation);
