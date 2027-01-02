#pragma once

#include <adwaita.h>

#include "session/session.h"

typedef struct Window Window;

Window *create_window(GtkApplication *application, Session *session);
Window *get_main_window(void);
GtkWindow *get_gtk_window(Window *window);
/* Brings the window back, such as from the tray */
void present_window(Window *window);
/* Shows what the session now holds: the sign in, or the chats with the account and its connection */
void show_session(Window *window);
void show_sign_in_failure(Window *window, const char *reason);
/* Tells the user whether their recovery key opened the older messages, for a NULL reason, or why not */
void show_recovery_result(Window *window, const char *reason);
/* Shows the recovery key this computer keeps, to write down for a new computer, or says it keeps none */
void show_recovery_key(Window *window, const char *key);
/* The bytes of a picture of the open chat arrived, or NULL bytes when it could not load */
void show_media_of_chat(Window *window, const char *request, GBytes *bytes);
void show_link_of_chat(Window *window, const char *link);
void show_draft_of_chat(Window *window, const Draft *draft);
void show_history_in_chat(Window *window);
void expect_new_messages_in_chat(Window *window, guint count);
void show_part_in_chat(Window *window, gboolean is_missing);
void show_day_in_chat(Window *window, const char *event_id);
void show_upload_in_chat(Window *window, CrimsonMessage *message);
void show_readers_in_chat(Window *window, gboolean is_first);
/* The sent file of this number is done with, or could not go out */
void let_sent_file_of_chat_go(Window *window, gint64 number, gboolean is_done);
gboolean has_sent_files_left(Window *window);
void return_words_to_chat(Window *window, const Draft *returned);
void show_rights_in_chat(Window *window);
void show_call_of_user(Window *window);
/* Joins the call that rings */
void answer_ring(Window *window);
void show_chat_access(Window *window);
/* Keeps a new window in the tray, or shows it minimized when no panel takes the icon within the seconds */
void wait_for_window_tray(Window *window, guint seconds);
/* A short note at the bottom of the window, such as a message that could not be sent */
void show_toast(Window *window, const char *text);
/* The same, and a click opens the chat where something went, unless it is open */
void show_sent_toast(Window *window, const char *text, const char *room_id);
/* Tells about something new with a desktop notification and a sound, as the preferences say, and a chat being read in
 * the active window only sounds */
void show_notice(Window *window, const Notice *notice);
/* Sends what the user wrote in the notification of a message */
void send_notice_reply(Window *window, const char *room_id, const char *thread_id, const char *event_id, const char *text);
/* Tells why a reply did not go out, and that its text waits in the chat */
void show_blocked_message(const char *room_id, const char *reason);
/* Shows what now notifies, after it changed here or on another device */
void show_notification_rules(Window *window);
/* Marks a chat read and takes its notification away */
void mark_chat_read(Window *window, const char *room_id);
/* Shows how the comparison of emoji with another device goes */
void show_verification(Window *window);
/* Puts the link on the clipboard and shows the message */
void copy_message_link(Window *window, const char *link, const char *message);
/* Opens a page in the user's browser */
void open_web_page(Window *window, const char *address);
/* Searches for the room or person a matrix: or matrix.to link names, and opens the one found */
void open_matrix_link(Window *window, const char *link);
/* Opens a chat of the chat list, as a click on its notification does */
void open_listed_chat(Window *window, const char *room_id);
/* Opens the direct chat that Send Message on the person's page started, once the chat list has it */
void show_started_chat(Window *window, const char *person, const char *room_id);
/* Closes the open chat, which the user is no longer in, and says so */
void close_lost_chat(Window *window, const LostChat *lost);
/* Takes away what the notifications tell of the chat, or of one thread there, which is empty for the chat itself */
void withdraw_notices(const char *room_id);
void withdraw_thread_notice(const char *room_id, const char *thread_id);
/* Opens what the waiting page waits for, unless the user went elsewhere, or tells why it could not open */
void show_found_chat(Window *window, const FoundChat *found);
/* Goes back from the preview to the Join page */
void close_preview(Window *window);
/* Opens a new group or space, or tells why it could not be made */
void show_created_room(Window *window, const char *room_id, const char *space_id, gboolean is_space,
	const char *reason);
/* Lets the invite of the room, or the person's page, be answered again after a join, decline or start that did not
 * work */
void show_membership_failure(Window *window, const char *room_id, const char *reason);
/* Saves the window's size and takes it and the tray icon away at once, as the program quits */
void withdraw_window(Window *window);
