#pragma once

#include <gtk/gtk.h>

#include "conversation/attachments.h"
#include "conversation/message.h"
#include "media/media-cache.h"
#include "session/session.h"

/* The message in the box and the one put aside change places */
#define ASIDE_KEY "<Control>s"
#define LONG_EDITOR_KEY "<Control>e"

/* The box to write in under the open chat, with its files, emoji and draft. The callback hears each message or file
 * that went out */
typedef struct Composer Composer;

Composer *create_composer(Session *session, MediaCache *media, void (*sent)(gpointer data), gpointer data);
void free_composer(Composer *composer);
/* The box with the bar over it that names the message being answered or changed */
GtkWidget *get_composer_widget(Composer *composer);
/* The button that shows while a message is put aside, in the revealer that hides it otherwise */
GtkWidget *get_aside_button(Composer *composer);
/* Empties the box for another chat, whose own draft arrives through show_composer_draft, unless the user already
 * writes */
void reset_composer(Composer *composer);
/* Closes the people and emoji offered for the word being written */
void close_composer_offers(Composer *composer);
Attachments *get_attachments(Composer *composer);
/* Puts words that could not go out in front of what the box holds, with the message that they answer or NULL */
void take_words_back(Composer *composer, const Draft *returned);
/* Forgets the files that wait in every chat, and what is written in windows of their own */
void forget_unsent(Composer *composer);
void show_composer_draft(Composer *composer, const Draft *draft);
/* Shows the box, or in its place why the user cannot write in the open chat */
void show_writing_right(Composer *composer);
/* Starts a reply to the message, or an edit of it, in place of the one before */
void compose_about(Composer *composer, CrimsonMessage *message, gboolean is_edit);
/* Gives the box the keyboard, or returns FALSE when the user cannot write in the open chat */
gboolean focus_composer(Composer *composer);
/* Typing anywhere on the widget, such as after a click on a message, goes on in the box */
void take_typing(Composer *composer, GtkWidget *widget);
/* Each file dropped on the widget waits over the box for the open chat */
void accept_dropped_files(Composer *composer, GtkWidget *widget);
