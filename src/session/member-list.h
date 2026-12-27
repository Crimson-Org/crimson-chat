#pragma once

#include <gio/gio.h>

typedef struct Session Session;

/* The people in a chat for one of the places that list them, each with a list of its own, so a search in one leaves the
 * others as they are */
typedef struct {
	Session *session;
	gint64 number;
	char *room_id;
	/* Of CrimsonRoom with is_person, group by group */
	GListStore *people;
	/* What find_members asked for, whether its answer is still to come, and whether there are more members */
	char *text;
	gboolean is_finding, has_more;
	/* The user may invite people to the chat, and change its name, picture and description */
	gboolean can_invite, can_edit;
} MemberList;

/* It lasts as long as the session, and lists nobody until load_members */
MemberList *create_member_list(Session *session);
/* Lists the people in the chat, and again on each change, or nobody for NULL */
void load_members(MemberList *list, const char *room_id);
/* Lists only the people whose name or address holds the text, and everyone for an empty one */
void find_members(MemberList *list, const char *text);
/* Follows who of these members is online, such as those in view, in place of the ones before */
void watch_members(MemberList *list, guint first, guint count);
/* Lists further members while has_more */
void load_more_members(MemberList *list);
/* Takes in an event of the engine about this list */
void apply_member_list(MemberList *list, GVariantDict *event);
