#pragma once

#include <gtk/gtk.h>

#include "emoji/emoji-panel.h"
#include "media/media-cache.h"
#include "session/session.h"

/* A text to write a message in, which offers names and emoji while the user types them, checks the spelling and has the keys
 * and the menu for formatting. Its actions are those of the group "composer" */
typedef struct WritingField WritingField;

typedef struct {
	/* Before the key changes the text. Both say whether they took what the user did */
	gboolean (*key_pressed)(guint key, GdkModifierType state, gpointer data);
	gboolean (*pasted)(GtkTextView *view, gpointer data);
} WritingEvents;

/* Offers the people of the room, or of the open chat for NULL. The menu gets more items after the formatting, unless they
 * are NULL. The room_id stays valid as long as the field */
WritingField *create_writing_field(Session *session, MediaCache *media, const char *room_id, GMenuModel *items,
	const WritingEvents *events, gpointer data);
/* Adds the actions for the formatting of the text, and to send it as an action, to those of the group "composer" */
void add_writing_actions(WritingField *field, GActionMap *actions);
void free_writing_field(WritingField *field);
GtkWidget *get_writing_view(WritingField *field);
/* The child, which holds the text, with a hint over it as long as the text is empty */
GtkWidget *cover_with_hint(WritingField *field, GtkWidget *child);
void set_writing_hint(WritingField *field, const char *hint);
/* Offers in the menu of the text to send it as what the user does, which few know that /me at its start also does. The
 * composer says after each change whether a message can go out so */
void offer_action(WritingField *field, gboolean is_offered);
/* Offers the same on a right click on the button that sends */
void add_send_menu(WritingField *field, GtkWidget *send);
/* Offers what the word at the cursor may become, after the user changed the text here */
void offer_words(WritingField *field);
void hide_offers(WritingField *field);
/* Puts the text at the cursor, or in place of what is selected */
void write_at_cursor(WritingField *field, const char *text);
/* Scrolls the text to its cursor once the view knows its new size */
void show_cursor_soon(GtkWidget *view);
/* The text gets the keyboard back when the popover of a button closes */
void return_keyboard(WritingField *field, GtkPopover *popover);
/* Opens the emoji for the text, and what else the events take */
GtkWidget *create_emoji_button(WritingField *field, const EmojiPanelEvents *events, gpointer data);
