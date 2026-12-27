#pragma once

#include <gtk/gtk.h>

#include "conversation/voice-bar.h"
#include "media/media-cache.h"
#include "session/session.h"

/* The files that the user picked, dropped or pasted, which wait over the box to write in until they are sent. Each chat
 * and thread has its own for as long as the app runs */
typedef struct Attachments Attachments;

/* The callback hears each time the open chat gets files or has none left */
Attachments *create_attachments(Session *session, MediaCache *media, void (*changed)(gpointer data), gpointer data);
void free_attachments(Attachments *attachments);
GtkWidget *get_attachments_widget(Attachments *attachments);
/* Shows those of the open chat, or hides them while the user cannot write there */
void show_attachments(Attachments *attachments, gboolean can_write);
gboolean has_attachments(Attachments *attachments);
/* Those of the open chat change places with the ones that wait there until they come back */
void swap_attachments(Attachments *attachments);
gboolean has_attachments_aside(Attachments *attachments);
/* Takes away those of the open chat */
void drop_attachments(Attachments *attachments);
/* Takes away those of every chat, such as when the user signs out */
void forget_attachments(Attachments *attachments);
/* Sends those of the open chat with the words under the last one, as the answer to the message of the event ID or NULL */
void send_attachments(Attachments *attachments, const char *words, const char *reply_to);
/* Sends a voice message to the open chat, and shows it here only when it could not go out. Its file then is no longer the
 * caller's */
void send_recording(Attachments *attachments, const VoiceRecording *recording, const char *reply_to);
/* The sent file of this number is in the chat now or was taken back, or could not go out and waits to be sent again */
void let_sent_file_go(Attachments *attachments, gint64 number, gboolean is_done);
/* Whether files that the user sent are still on their way into a chat */
gboolean has_sent_files(Attachments *attachments);
void pick_attachments(Attachments *attachments);
gboolean attach_file_list(Attachments *attachments, ChatAddress chat, GdkFileList *list);
/* The callback takes the files that the user drops anywhere on the widget, and says whether it could */
void accept_files(GtkWidget *widget,
	gboolean (*dropped)(GtkDropTarget *target, const GValue *files, double x, double y, gpointer data), gpointer data);
/* Takes what the clipboard holds for the chat or thread when it is files or a picture, and otherwise returns FALSE, for the
 * field to paste it as text */
gboolean attach_pasted(Attachments *attachments, ChatAddress chat, GtkTextView *field);
