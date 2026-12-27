#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* The dialog that names a new group or space */
typedef struct NewRoomPrompt NewRoomPrompt;

NewRoomPrompt *create_new_room_prompt(Session *session);
/* A new group joins the space of space_id, named space_name, unless it is NULL */
void open_new_room_dialog(NewRoomPrompt *prompt, GtkWidget *parent, gboolean is_space, const char *space_id,
	const char *space_name);
/* Closes the dialog once the room is made, for a NULL reason, or shows the reason it was not */
void show_new_room_answer(NewRoomPrompt *prompt, const char *reason);
