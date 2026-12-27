#pragma once

#include <adwaita.h>

#include "session/session.h"

/* The members of the open room at the right of the chat, which slide in and out */
typedef struct MembersPanel MembersPanel;

/* Lays the panel beside the chat, and adds the action win.show-members, which wants_members starts out as */
MembersPanel *create_members_panel(Session *session, GActionMap *actions, GtkWidget *chat, gboolean wants_members);
/* The chat with the panel beside it */
GtkWidget *get_members_split(MembersPanel *panel);
/* The button for the chat's header, which is only there while the panel can show */
GtkWidget *create_members_button(MembersPanel *panel);
/* Lists the members of this room, or takes the panel away for NULL, such as for a direct chat */
void show_members_of(MembersPanel *panel, const char *room_id);
/* The panel takes room beside the chat, which a narrow window lacks */
void set_members_fit(MembersPanel *panel, gboolean fits);
/* What the user chose, also while the panel cannot show */
gboolean wants_members(MembersPanel *panel);
