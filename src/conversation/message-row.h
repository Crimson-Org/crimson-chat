#pragma once

#include <gtk/gtk.h>

#include "media/media-cache.h"
#include "conversation/message.h"
#include "conversation/shown-messages.h"
#include "session/session.h"

#define MESSAGE_AVATAR_SIZE 36

/* What the rows ask of the chat they sit in */
typedef struct {
	/* Reply to a message, or change it */
	void (*compose)(CrimsonMessage *message, gboolean is_edit, gpointer data);
	/* Go to the message of this event ID */
	void (*seek)(const char *event_id, gpointer data);
	/* A run of room changes opened or closed, which ends the chat or has messages after it */
	void (*run_toggled)(gboolean ends_chat, gpointer data);
	/* Open the menu of all selected messages, for a click on one */
	void (*open_selected_menu)(GtkWidget *row, double x, double y, gpointer data);
} MessageRowEvents;

/* Draws the messages of the open chat. A row follows its neighbours too, since runs of one sender or of room changes
 * look like one */
typedef struct MessageRows MessageRows;

MessageRows *create_message_rows(Session *session, ShownMessages *shown, MediaCache *media,
	const MessageRowEvents *events, gpointer data);
void free_message_rows(MessageRows *rows);
GtkListItemFactory *create_message_row_factory(MessageRows *rows);
/* Another chat opened, which names its senders unless it is direct */
void reset_message_rows(MessageRows *rows);
/* Whether the messages of others show their sender's name and picture */
void name_senders(MessageRows *rows, gboolean names_senders);
/* The user saw this message arrive, so no line marks it as new */
void mark_watched_message(MessageRows *rows, const char *id);
/* Lights the line over the new messages for a moment once it is in sight */
void follow_new_line(MessageRows *rows, GtkWidget *view);
/* The user is done with the new messages, so the line over them goes */
void close_new_line(MessageRows *rows);
/* The rows beside a change of the chat follow it */
void follow_message_change(MessageRows *rows, guint position, guint added);
/* Lets the message glow for a moment, once its row shows, so the user sees where they came */
void glow_message(MessageRows *rows, const char *event_id);
/* Marks the messages whose ID is in the set, which the rows go on to read */
void mark_selected_messages(MessageRows *rows, GHashTable *selected);
/* The message, day or change whose row is at this height of the list, or NULL */
CrimsonMessage *find_message_at(GtkWidget *view, double y);
/* The position in the chat of the first message under the line over new messages, or GTK_INVALID_LIST_POSITION */
guint find_first_new(MessageRows *rows);
/* The lowest message in sight, or NULL, and the message of an event ID or NULL when its row is far out of sight. Both
 * tell where its row is in the list */
CrimsonMessage *find_lowest_message(MessageRows *rows, GtkWidget *view, double *bottom);
CrimsonMessage *find_drawn_message(MessageRows *rows, GtkWidget *view, const char *event_id, double *top,
	double *bottom);
/* The position in the chat of the lowest message in sight, or GTK_INVALID_LIST_POSITION */
guint find_lowest_position(MessageRows *rows, GtkWidget *view);
/* Gives the keyboard to the lowest row in sight, or returns FALSE when there is none */
gboolean focus_lowest_row(GtkWidget *view);
/* The position in the list of the row that has the keyboard, also in something in it, or GTK_INVALID_LIST_POSITION */
guint find_focused_position(GtkWidget *view);
/* Opens the menu of the message that has the keyboard, or its run of room changes, or returns FALSE when a row itself
 * does not have the keyboard */
gboolean open_focused_row(GtkWidget *view);
/* Keeps the picture of the sender at the lower edge of the list in sight while their messages go on below it. Call it
 * once the rows have their places, with the distance that they still slide */
void hold_sender_in_sight(MessageRows *rows, GtkWidget *view, double distance);
/* The answer about a link is here */
void refresh_links(MessageRows *rows, const char *link);
/* Asks again for the links in sight that got no answer */
void load_lost_links(MessageRows *rows);
/* More of the message's file went up */
void refresh_upload(MessageRows *rows, CrimsonMessage *message);
/* Other people have read messages in the view, and their pictures move there, or are there at once the first time */
void refresh_readers(MessageRows *rows, GtkWidget *view, gboolean is_first);
/* The user may have chosen another sign that a message was read */
void refresh_seen_sign(MessageRows *rows);
/* Someone in the open chat got another role, or the user can write there now or no longer can */
void refresh_rights(MessageRows *rows);
/* Names the days again, such as after midnight */
void refresh_message_days(MessageRows *rows);
/* Whether the message shows as a bubble, rather than a line or nothing */
gboolean is_bubble(CrimsonMessage *message);
