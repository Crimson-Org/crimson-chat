#pragma once

#include <gtk/gtk.h>

/* How the members of a chat stand together in a list, in this order, as the engine numbers them too */
typedef enum {
	MEMBERS_ASKING,
	MEMBERS_ADMINS,
	MEMBERS_MODERATORS,
	MEMBERS_OTHERS,
	MEMBERS_INVITED,
	MEMBERS_BANNED,
	MEMBER_GROUPS,
} MemberGroup;

/* One chat as the chat list shows it. The engine sends a new one whenever anything about the chat changes, so each
 * stays as it was made */
#define CRIMSON_TYPE_ROOM (crimson_room_get_type())
G_DECLARE_FINAL_TYPE(CrimsonRoom, crimson_room, CRIMSON, ROOM, GObject)

struct _CrimsonRoom {
	GObject parent_instance;
	/* The ID is empty for Saved Messages until the user first opens it */
	char *id, *name, *preview, *sender, *topic;
	/* What the user wrote there and has not sent, on one line, or empty */
	char *draft;
	/* The user ID of whoever sent the invite, or empty */
	char *inviter;
	/* The user ID of the other person in a direct chat, or empty */
	char *other;
	/* The topic as markup with its links */
	char *about;
	/* The request of its picture for show_avatar, empty when it has none */
	char *avatar;
	/* Milliseconds since 1970 of the latest message, or 0 */
	gint64 time;
	gint64 unread, mentions, members, invited;
	/* The latest message is the user's own, and how far it has come */
	gboolean is_own, is_sending, failed, is_read;
	gboolean is_direct, is_invite, is_space;
	/* Saved Messages, where the user keeps things for themselves */
	gboolean is_saved;
	/* Both are FALSE until the app knows which it is */
	gboolean is_encrypted, is_plain;
	/* The preview tells what someone did, such as called or joined, rather than what they wrote */
	gboolean is_action;
	/* The user keeps it at the top of the list, or marked it to come back to */
	gboolean is_favourite, is_low_priority, is_marked_unread;
	/* Anyone may join it */
	gboolean is_open;
	/* A link lets people in, or lets them ask */
	gboolean takes_links;
	/* The user may invite people to this space, or add rooms to it */
	gboolean can_invite, can_add_rooms;
	/* A public chat the user is not in, found by a search, with the servers to ask when joining it */
	gboolean is_public;
	/* The user joins it only once someone in it lets them in, and is_asked once they asked */
	gboolean takes_requests, is_asked;
	char **via;
	/* The address that a chat goes by, such as #pizza:example.org, or empty */
	char *address;
	/* Anyone may read it before they join */
	gboolean can_preview;
	/* The space that its list is about holds it */
	gboolean is_in_space;
	/* The message in the chat, and its thread, when a search found that rather than the chat, or empty */
	char *found_event, *found_thread;
	/* A person the user has no direct chat with, found by a search, with the user ID as its id */
	gboolean is_person;
	/* Who is in its voice chat, of CrimsonRoom, whoever has been there longest first, or NULL for nobody */
	GPtrArray *talkers;
	/* Where a person in a list of members stands */
	MemberGroup group;
};

/* How many chats of a space wait to be read, and whether one of them waits for the user alone, by a mention, a
 * message in a direct chat or an invite */
typedef struct {
	gint64 unread;
	gboolean is_wanted;
} SpaceBadge;

/* Whether a chat is a direct chat, a group, a public chat or a space */
const char *describe_kind(CrimsonRoom *room);
const char *describe_encryption(CrimsonRoom *room);
/* The heading over a group of members */
const char *name_member_group(MemberGroup group);
/* What a chat or space the user is not in is, and how many are in it */
char *describe_find(CrimsonRoom *room);
/* The two nearest days have names, and every other day its date */
char *describe_day(gint64 milliseconds);
/* Today's messages show their time, this week's their day, and older ones their date */
char *describe_time(gint64 milliseconds);
/* When somebody or a device was last seen */
char *describe_seen(gint64 milliseconds);
/* How many joined a chat, and how many are invited to it */
char *describe_members(CrimsonRoom *room);
/* The ID whose color a chat has, which for a direct chat is the other person's */
const char *find_color_id(CrimsonRoom *room);
/* Whether nobody else is in the chat or invited to it, as in Saved Messages */
gboolean is_only_user(CrimsonRoom *room);
/* Whether a chat is for a group of people, unlike a direct chat, and Saved Messages until somebody else is in it */
gboolean is_group(CrimsonRoom *room);
/* Whether more than two people can talk there, as in any room */
gboolean is_among_many(CrimsonRoom *room);
/* Whether pictures tell who read the messages there, rather than marks, as the user chose */
gboolean shows_readers(CrimsonRoom *room);
/* Whether the row stands for a Saved Messages that is not a chat yet */
gboolean is_unused(CrimsonRoom *room);
/* Who writes in a chat, as CrimsonRoom, where a direct chat has only the other person to name */
char *describe_typing(GPtrArray *people, gboolean is_direct);
/* The same with every one of them named */
char *name_typing(GPtrArray *people);
/* The ID of the person that the link leads to, or NULL for a link to anything else */
char *read_person_link(const char *link);
/* A person as far as a message tells about them */
CrimsonRoom *crimson_person_new(const char *id, const char *name, const char *avatar);
/* Reads the a{sv} the engine sends for a room */
CrimsonRoom *crimson_room_new(GVariant *fields);

/* A right click, a long press or the Menu key on the row of a chat or space, at a point of the widget. The room is NULL
 * for a point of a chat list with no row */
typedef void (*RoomMenuAsked)(CrimsonRoom *room, GtkWidget *widget, double x, double y, gpointer data);

/* The room of this ID in a list of rooms, which the caller owns, or NULL, also for no ID */
CrimsonRoom *find_room(GListModel *rooms, const char *id);
