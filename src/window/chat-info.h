#pragma once

#include <gtk/gtk.h>

#include "rooms/chat-list.h"
#include "rooms/room.h"
#include "session/session.h"
#include "window/message-list.h"

/* What a chat or space is and who is in it, with the ways to invite people and to leave */
typedef struct ChatInfo ChatInfo;

/* Runs when the user picks a room to join in the space, whose list is scrolled this far */
typedef void (*SpaceRoomChosen)(CrimsonRoom *room, CrimsonRoom *space, double scroll, gpointer data);

/* left runs once the user left the chat of this ID, and picked when they pick a message to go to in the open chat */
ChatInfo *create_chat_info(Session *session, void (*left)(const char *room_id, gpointer data), MessagePicked picked,
	SpaceRoomChosen chosen, gpointer data);
/* The title of the info, by what the chat is */
const char *get_info_title(CrimsonRoom *room);
/* Opens on the page with the tag, such as "invite" or "files", whose Back leads to the info, or on the info for NULL */
void open_chat_info(ChatInfo *info, GtkWidget *parent, CrimsonRoom *room, const char *tag);
/* Opens on the rooms to join in the space, scrolled as they were when the user picked one */
void return_to_more_rooms(ChatInfo *info, GtkWidget *parent, CrimsonRoom *space, double scroll);
/* Asks once before leaving, and warns when the user is the last member */
void ask_to_leave(ChatInfo *info, GtkWidget *parent, CrimsonRoom *room);
/* Shows how the chat now notifies, after it changed here or on another device */
void update_chat_notifications(ChatInfo *info);
/* Closes the info, such as when the user goes to a message under it, unless it is about the chat of this ID */
void close_chat_info(ChatInfo *info, const char *kept_id);
/* Closes the info when it is about the chat of this ID, such as one the user is no longer in */
void close_info_of(ChatInfo *info, const char *room_id);
/* Hands over a picture that the info may have asked for */
void show_media_of_info(ChatInfo *info, const char *request, GBytes *bytes);
/* Shows how the chat is set now, once that is known or changed */
void update_chat_access(ChatInfo *info);
/* Asks again for the pictures that could not load */
void load_failed_media_of_info(ChatInfo *info);
