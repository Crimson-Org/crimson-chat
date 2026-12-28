#pragma once

#include <gtk/gtk.h>

#include "rooms/room.h"
#include "session/session.h"

/* The list of chats, newest first, as Telegram shows it: picture, name, time, the latest message and the unread count.
 * Its rows come in sections, such as the user's own chats and then the people a search found */
typedef void (*ChatChosen)(CrimsonRoom *room, gpointer data);
typedef void (*SectionOpened)(gpointer data);

/* The section that Show all opened alone, which shows no title of its own, or one without a title when none is open */
typedef struct {
	const char *title;
	guint count;
	gboolean is_from_server;
} OpenSection;

GtkWidget *create_chat_list(Session *session, ChatChosen chosen, RoomMenuAsked menu_asked,
	gpointer data);
/* Lists the rooms after the sections added before. The title shows while searching, or always */
void add_chat_section(GtkWidget *list, GListModel *rooms, const char *title, gboolean is_always_titled);
OpenSection get_open_section(GtkWidget *list);
/* Calls back with the data of the list after a section opened or closed */
void follow_chat_sections(GtkWidget *list, SectionOpened opened);
/* Gives each row one short line, before the list gets its first section */
void set_chat_list_compact(GtkWidget *list);
/* While searching, each section shows its first few rows, with Show all for the rest */
void set_chat_list_searching(GtkWidget *list, gboolean is_searching);
/* Closes the section that Show all opened, and returns whether one was open */
gboolean close_chat_section(GtkWidget *list);
/* Shows again who types, which chats are muted and how long ago each chat changed, after any of them changed */
void show_listed_states(GtkWidget *list);
/* Opens the chat this many rows below the open one, or above it for a negative step */
void step_listed_chat(GtkWidget *list, int step);
/* Gives the keyboard to the open chat, or else to the chat that last had it */
void focus_listed_chat(GtkWidget *list);
/* Marks the chat open beside the list, or none for NULL */
void select_listed_chat(GtkWidget *list, const char *room_id);
