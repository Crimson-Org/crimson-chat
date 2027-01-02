#pragma once

#include <gio/gio.h>

#include "conversation/message.h"
#include "session/device.h"
#include "session/member-list.h"
#include "session/pack.h"
#include "session/sticker.h"
#include "rooms/room.h"
#include "rooms/status.h"
#include "voice/call.h"

/* The signed in account as the window sees it, kept in step with the engine on the main loop */
typedef enum {
	SESSION_STARTING,
	SESSION_SIGNED_OUT,
	SESSION_SIGNING_IN,
	SESSION_CONNECTING,
	SESSION_ONLINE,
	SESSION_OFFLINE,
	SESSION_FAILED,
} SessionState;

#define SAVED_MESSAGES_REQUEST "saved-messages"

/* What the user is out of */
typedef enum {
	LOST_CHAT,
	LOST_INVITE,
	LOST_REQUEST,
} LostKind;

/* A chat or space that the user is no longer in, or no longer waits for, with who ended that and why, or empty texts when
 * the user did */
typedef struct {
	const char *room_id, *name, *by, *reason;
	LostKind kind;
	gboolean is_banned;
} LostChat;

/* What was found for a request: the room of this ID when the user is in it or invited, else what they may join or the
 * person, or else the reason why nothing was */
typedef struct {
	const char *request, *room_id, *reason;
	CrimsonRoom *room;
	gboolean is_space;
} FoundChat;

/* A chat, or the thread in it under the message whose event ID is thread_id, which is NULL for the chat itself */
typedef struct {
	const char *room_id, *thread_id;
} ChatAddress;

/* What the user wrote and did not send: the text, which is empty for none, and the message it answers, or replaces when
 * is_edit, or NULL */
typedef struct {
	const char *text;
	CrimsonMessage *target;
	gboolean is_edit;
	/* The message that waits beside the one in the box */
	gboolean is_aside;
	/* Holds only the target, which loaded after the draft that has its event ID */
	gboolean is_late;
} Draft;

/* How the server in the sign in form signs people in */
typedef enum {
	SERVER_CHECKING,
	/* On a page in the browser */
	SERVER_WEB,
	SERVER_PASSWORD,
	/* No Matrix server answers, or it lets no app sign in, as server_problem says */
	SERVER_UNUSABLE,
} ServerKind;

/* What a web page says about itself, each text empty when it says nothing, with the request of its picture */
typedef struct {
	/* The server has not answered yet, or gave no answer */
	gboolean is_loading, is_lost;
	char *title, *description, *picture;
} LinkPreview;

/* The first of the people who read up to a message, of CrimsonRoom, and how many they are */
typedef struct {
	GPtrArray *people;
	guint count;
} SeenBy;

/* Which messages of a chat notify, where the usual ones are those of its kind of chat */
typedef enum {
	NOTIFY_USUAL,
	NOTIFY_ALL,
	NOTIFY_MENTIONS,
	NOTIFY_OFF,
} NotificationMode;

/* The chats where the pictures and videos of others show before the user asks for them */
typedef enum {
	PREVIEWS_ON,
	/* Only in those that not everyone may join */
	PREVIEWS_PRIVATE,
	PREVIEWS_OFF,
} PicturePreviews;

/* A chat that notifies in its own way, apart from its kind */
typedef struct {
	char *id, *name;
	NotificationMode mode;
} ChatNotifications;

/* What notifies on every device of the user, and the words that notify like a mention */
typedef struct {
	gboolean direct, groups, own_mentions, everyone_mentions, invites;
	char **keywords;
	/* The ChatNotifications of each chat set apart, by room ID */
	GHashTable *chats;
} NotificationRules;

/* A new message or invite to tell the user about */
typedef struct {
	const char *room_id, *title, *sender, *body;
	/* The message to answer when can_reply, and the first message of its thread, or an empty text */
	const char *event_id, *thread_id;
	gboolean can_reply;
	/* It is an invite, whose body is empty, or is meant for the user alone: a mention or a direct message */
	gboolean is_invite, is_mention;
	/* The invite is to a space */
	gboolean is_space;
} Notice;

/* What a person is in a chat */
typedef enum {
	ROLE_MEMBER,
	ROLE_MODERATOR,
	ROLE_ADMIN,
} Role;

/* What a person is in a chat, and what the user may do about them */
typedef struct {
	/* A Role */
	gint64 role;
	gboolean is_blocked, is_banned, can_change_role, can_remove, can_ban;
	/* They ask to join, and the user may let them in */
	gboolean is_asking, can_admit;
	/* Comparing emoji proved that it is really them, or could */
	gboolean is_confirmed, can_confirm;
} PersonRights;

/* How a chat is set for everyone, and what of it the user may change */
typedef struct {
	/* Who gets in without an invite: invited for nobody, asking, space or anyone, with every one the chat can have */
	char *entry, **entries;
	/* Which messages from before they joined people can read: open for all of them without joining too, all, since-invite
	 * or since-join, with every one the chat can have */
	char *history, **histories;
	/* The spaces it is in, by name */
	char *space;
	/* The name in its address on its server, or empty */
	char *address, *server;
	/* The least Role that has each right, by the name of the right. A room and a space have different ones */
	GVariant *rights;
	gboolean is_encrypted;
	/* The public search lists it */
	gboolean is_listed;
	/* The server did not take the last change */
	gboolean is_refused;
	/* can_change_chats is for the chats that a space holds */
	gboolean can_change_entry, can_change_history, can_change_address, can_change_rights, can_change_chats, can_encrypt;
	/* The server has a newer version for the room, and whether it makes the new one right now */
	gboolean can_upgrade, is_upgrading;
} ChatAccess;

/* A file to send, with what it says about itself */
typedef struct {
	const char *path, *mime;
	/* In pixels, or 0 when unknown */
	int width, height;
	/* In milliseconds, or 0 when unknown */
	gint64 duration;
	/* Only for a recorded voice message: its loudness along the way, an array of doubles from 0 to 1 */
	GVariant *waveform;
	/* A small picture that shows before the file itself is there, or NULL */
	GBytes *preview;
	const char *preview_mime;
	int preview_width, preview_height;
	/* It goes out exactly as it is, and otherwise a photo or screenshot may become smaller */
	gboolean is_original;
} OutgoingFile;

/* How many files to send to a chat, in the thread and as the answer that the event IDs name, or NULL for neither. The
 * words, or NULL, stand under the last one */
typedef struct {
	const char *room, *thread, *reply_to, *words;
	guint count;
} OutgoingFiles;

/* A poll to send to the chat, and to the thread unless it is NULL, with its answers up to a NULL */
typedef struct {
	const char *room_id, *thread_id;
	const char *question;
	const char *const *answers;
	gboolean allows_several, hides_votes;
} NewPoll;

/* A place to send to the chat, and to the thread unless it is NULL, in degrees */
typedef struct {
	const char *room_id, *thread_id;
	double latitude, longitude;
} NewPlace;


typedef enum {
	INVITE_NONE,
	INVITE_SENDING,
	INVITE_SENT,
} InviteState;

typedef struct {
	/* The state, the user or the problem changed */
	void (*changed)(Session *session, gpointer data);
	/* A sign in did not work, with the reason to show beside the form */
	void (*sign_in_failed)(Session *session, const char *reason, gpointer data);
	/* Something the user should hear of at once, such as a message that could not be sent, with the chat where something
	 * went or NULL */
	void (*notice)(Session *session, const char *text, const char *room_id, gpointer data);
	/* Joining or leaving a room, or starting a chat with a person, did not work, so it can be tried again */
	void (*membership_failed)(Session *session, const char *room_id, const char *reason, gpointer data);
	/* The direct chat with the person is ready, as the room of this ID */
	void (*chat_started)(Session *session, const char *person, const char *room_id, gpointer data);
	/* A recovery key opened the older messages, for a NULL reason, or did not, with the reason */
	void (*recovery_finished)(Session *session, const char *reason, gpointer data);
	/* The recovery key this computer keeps arrived, or an empty one when it keeps none that works */
	void (*recovery_key)(Session *session, const char *key, gpointer data);
	/* Something new that the push rules of the user say to notify about */
	void (*notify)(Session *session, const Notice *notice, gpointer data);
	/* What answer_message should send did not go out, for the reason, and waits as the draft there */
	void (*message_blocked)(Session *session, const char *room_id, const char *reason, gpointer data);
	/* session->verification went on */
	void (*verification_changed)(Session *session, gpointer data);
	/* A page of the account on its server should open */
	void (*open_page)(Session *session, const char *uri, gpointer data);
	/* The link that ask_for_link, let_in_by_link or link_message asked for arrived, with what to say once it is copied */
	void (*message_link)(Session *session, const char *link, const char *message, gpointer data);
	/* What notifies changed, here or on another device */
	void (*notifications_changed)(Session *session, gpointer data);
	/* The bytes of a media request arrived, or NULL bytes when it could not load */
	void (*media_loaded)(Session *session, const char *request, GBytes *bytes, gpointer data);
	/* The answer to load_link_preview */
	void (*link_loaded)(Session *session, const char *link, gpointer data);
	/* A new group, or space when is_space, is ready as the room of this ID, in the space space_id unless it is
	 * NULL, or could not be made, for the reason */
	void (*room_created)(Session *session, const char *room_id, const char *space_id, gboolean is_space,
		const char *reason, gpointer data);
	/* The answer to open_saved_messages or open_link */
	void (*chat_found)(Session *session, const FoundChat *found, gpointer data);
	/* No messages came of the chat that open_preview opened, and a notice tells why */
	void (*preview_failed)(Session *session, gpointer data);
	void (*chat_lost)(Session *session, const LostChat *lost, gpointer data);
	/* The user read the message that notify told of last in the chat or thread, or joined the chat after an invite, also on
	 * another device */
	void (*notice_seen)(Session *session, const char *room_id, const char *thread_id, gpointer data);
	/* The message that the user put aside in the open chat or thread, if any, and then the draft of the box */
	void (*draft_loaded)(Session *session, const Draft *draft, gpointer data);
	/* A page of older messages arrived, or could not load */
	void (*history_loaded)(Session *session, gpointer data);
	/* The open chat has this many new messages, and its rows come once the line over them is found */
	void (*new_messages_expected)(Session *session, guint count, gpointer data);
	/* Another part of the open chat shows, as is_apart says, or the message that show_part named is nowhere */
	void (*part_shown)(Session *session, gboolean is_missing, gpointer data);
	/* The message that find_day asked for has this event ID, which is empty when all are older, and NULL when the day
	 * could not be found */
	void (*day_found)(Session *session, const char *event_id, gpointer data);
	/* More of the message's file went up */
	void (*upload_moved)(Session *session, CrimsonMessage *message, gpointer data);
	/* Other people have read messages of the open chat. Where they were before is not known the first time */
	void (*readers_moved)(Session *session, gboolean is_first, gpointer data);
	/* The file of this number, which send_files named, is in its chat or was taken back, or could not go out */
	void (*file_left)(Session *session, gint64 number, gboolean is_done, gpointer data);
	/* No file of a message for the open chat could go out, so its words come back, with the message that they answer or
	 * NULL */
	void (*words_returned)(Session *session, const Draft *returned, gpointer data);
	/* session->call changed */
	void (*call_changed)(Session *session, gpointer data);
	/* Nobody answered the call of the chat, on any device of the user */
	void (*call_missed)(Session *session, CrimsonRoom *caller, gpointer data);
	/* What the user may do in the open chat changed */
	void (*rights_changed)(Session *session, gpointer data);
	/* The access of the chat whose info shows arrived or changed */
	void (*access_changed)(Session *session, gpointer data);
	/* The dictionary that load_dictionary asked for is in its folder, or could not be loaded */
	void (*dictionary_loaded)(Session *session, const char *language, gboolean is_loaded, gpointer data);
} SessionEvents;

struct Session {
	SessionState state;
	/* The window is open, rather than the app only being in the tray */
	gboolean is_here;
	Call call;
	/* The signed in user, such as @alice:matrix.org, or empty, and the name they go by, or empty until known */
	char *user_id, *display_name;
	/* The request of their picture for show_avatar, or empty */
	char *avatar;
	/* Only while the session tells that the server refused a new name or picture */
	gboolean is_profile_refused;
	/* This device lacks the keys of older messages, and only the user's recovery key can open them */
	gboolean needs_recovery;
	/* This device has every key that the recovery key opens */
	gboolean is_unlocked;
	/* The user is signed in on another device, which can confirm this one */
	gboolean has_confirmer;
	/* The size of the largest file that the server takes, or 0 while that is not known */
	gint64 upload_limit;
	/* Signing out would leave the older messages with no way to open them, since recovery is off on the only device */
	gboolean sign_out_loses_history;
	/* What went wrong last, to show until the state changes, or NULL */
	char *problem;
	/* The server last asked about for the sign in form, and the answer about it */
	char *checked_server, *server_problem;
	ServerKind server_kind;
	gboolean can_create_account;
	/* The server's sign in page while the app waits for the browser to come back from it, empty once it did, or NULL */
	char *sign_in_page;
	/* The chats that the chat list shows, of CrimsonRoom, in the same order */
	GListStore *rooms;
	/* The open chat, of CrimsonRoom, which the list may not show */
	GListStore *open_rooms;
	/* People the user has no direct chat with and public chats the user is not in that match the search text, of
	 * CrimsonRoom, as the server ranks them */
	GListStore *people, *directory;
	/* The user themselves, while the search names them */
	GListStore *yourself;
	/* The top-level spaces the user is in, of CrimsonRoom, which the chat list can show one at a time */
	GListStore *spaces;
	/* The space the chat list shows, LOW_PRIORITY_LIST, or NULL for the chats in no space */
	char *shown_space_id;
	/* The rooms of the shown space that the user can join, of CrimsonRoom */
	GListStore *space_rooms;
	/* The same of every space shown so far, by its ID as a GPtrArray, so it shows at once while the engine asks the
	 * server again */
	GHashTable *known_space_rooms;
	/* What is in the space previewed_space_id that the user can join without it, of CrimsonRoom, as preview_space asked,
	 * and the same of every space previewed so far */
	char *previewed_space_id;
	GListStore *space_preview;
	GHashTable *known_previews;
	/* The server still lists more, or never answered with the rest */
	gboolean is_previewing, is_preview_cut_short;
	/* Every MemberList that the window made, by its number */
	GPtrArray *member_lists;
	/* The chat whose info is shown, as follow_info asked, or NULL */
	char *info_room_id;
	/* The people the user may invite to it, of CrimsonRoom with is_person, as find_invitees asked */
	GListStore *invitees;
	/* The rooms that the user can join in the space of info_room_id, of CrimsonRoom. It also changes when nothing more
	 * came */
	GListStore *info_rooms;
	/* The server still lists more of them */
	gboolean is_listing_info;
	/* The user's groups for the space of info_room_id, as find_space_chats asked */
	GListStore *space_chats;
	/* The files or threads of the chat browsed_room_id that loaded so far, or the versions of a message there, of
	 * CrimsonMessage, the newest first, as browse_chat or browse_edits asked. It also changes when nothing more came */
	GListStore *browsed;
	char *browsed_room_id, *browsed_collection;
	gboolean has_all_browsed;
	/* Counts the lists opened, so the events of one closed before are told apart from those of the open one */
	gint64 browse_count;
	/* How the chat of info_room_id is set, whose entry is NULL until known */
	ChatAccess access;
	/* The person whose page shows, of CrimsonRoom, once the engine described them, and what the user may do about
	 * them there */
	GListStore *person;
	/* The newest rooms and spaces that the user shares with that person, of CrimsonRoom, and those of everyone looked at
	 * so far as GPtrArrays by user ID. It changes once the answer is there, also when that is none */
	GListStore *shared_rooms;
	GHashTable *known_shared_rooms;
	/* The server cannot tell them */
	gboolean cannot_share_rooms;
	char *followed_person;
	/* The newest page that follows each, since a page that closes late must not stop the one after it */
	guint person_follower, devices_follower;
	/* The number for the next file that send_files takes */
	gint64 next_file;
	PersonRights person_rights;
	/* The devices the account is signed in on, of CrimsonDevice, this one first */
	GListStore *devices;
	/* What the account offers: a page on its server, which also signs out devices, a new password here, and whether
	 * the server can turn invites down for the user, with what they chose */
	gboolean has_account_page, can_change_password, can_refuse_invites, takes_invites;
	/* The user confirms a change to the account on a page in the browser, which open_page brings, instead of with the
	 * password */
	gboolean confirms_on_page;
	/* The server lets the user read, but not write, and the page or address that reaches its admins, or an empty text */
	gboolean is_suspended;
	char *suspension_help;
	/* What every device of the account follows, except where the user chose otherwise for one message, and whether the
	 * server told yet */
	PicturePreviews picture_previews;
	gboolean shows_invite_pictures, knows_picture_rules;
	/* Where the comparison of emoji with another device or person is: the verification event of the engine, or NULL */
	GVariant *verification;
	/* The people the user blocked, of CrimsonRoom */
	GListStore *blocked;
	/* The pinned messages of the open chat, of CrimsonMessage, newest first */
	GListStore *pinned;
	/* The label of each admin and moderator of the open chat, by their ID */
	GHashTable *roles;
	/* What the user may do in the open chat, where may_write tells about writing, and the link to the chat it moved to, or
	 * NULL */
	gboolean can_write, can_pin, can_delete;
	/* The same for voice chats: the user may join, all of its members may, and the user may change that */
	gboolean can_talk, can_all_talk, can_let_talk;
	char *new_chat;
	/* Nothing goes out to an encrypted chat from a device that the user has to confirm first, or while a person whom the
	 * user confirmed has other keys. These are the ID and name of that person, or empty */
	gboolean must_confirm, is_open_encrypted;
	char *changed_id, *changed_name;
	/* The messages of a chat that find_messages found, of CrimsonMessage, the newest first */
	GListStore *found;
	/* The words that find_messages looks for, and whether the server still does, or could not */
	char *found_text;
	gboolean is_finding, has_finding_failed;
	/* The server searches all of the chat, while of an encrypted one only what loaded here can be */
	gboolean has_searched_all;
	/* The messages in every chat that search_directory found, each as the CrimsonRoom of its chat with found_event */
	GListStore *found_messages;
	/* The chats to forward a message to, of CrimsonRoom, whose names hold the text that find_targets asked for */
	GListStore *targets;
	char *targets_text;
	/* Who has read the message that find_readers asked about, of CrimsonRoom with when as time, and how many they are,
	 * also when the list holds only the first of them */
	GListStore *readers;
	char *readers_of;
	guint readers_count;
	/* The answer is on its way, so an empty list is not final yet */
	gboolean is_finding_readers;
	/* Who has read the messages of the open chat, as a SeenBy by the ID of the newest one they read */
	GHashTable *seen_rows;
	gboolean knows_readers;
	/* Pictures tell who read the open chat, rather than marks in the user's own messages */
	gboolean names_readers;
	/* The ID of the newest message, which people read next, or NULL */
	char *newest_row;
	/* Who reacted to the message that find_reactors asked about, of CrimsonRoom with the reaction as preview, which
	 * for a picture is its mxc address */
	GListStore *reactors;
	char *reactors_of;
	/* The people in the chat whose name starts as mention_text, of CrimsonRoom, as find_mentionable asked */
	GListStore *mentionable;
	char *mention_text;
	/* How previewed_text would look, as one CrimsonMessage, as preview_message asked */
	GListStore *message_preview;
	char *previewed_text;
	/* An invite search is on its way, so an empty list of people is not final yet */
	gboolean is_finding_invitees;
	/* The text of the invite search on its way, whose answer alone counts */
	char *invitee_text;
	/* The invites to the chat of info_room_id that are on their way or sent, as InviteState by user ID */
	GHashTable *invites;
	/* The badge of each space by its ID, and of the chats in no space by "", of SpaceBadge */
	GHashTable *space_badges;
	/* A chat waits for the user alone in any space, or any chat waits to be read */
	gboolean wants_attention, has_unread;
	char *search_text;
	/* The search text the chat list matches, which trails the typed text until the engine answers */
	char *rooms_text;
	/* The space whose chats the list holds, or empty for the chats in none, which trails a newly picked one */
	char *rooms_space_id;
	/* The space whose joinable rooms space_rooms holds */
	char *joinable_space_id;
	/* A search of public chats is on its way, so empty search results are not final yet */
	gboolean is_searching_directory;
	/* The server still lists the rooms of the shown space, so more may come and an empty list is not final yet */
	gboolean is_listing_space;
	/* Whether the chat list has loaded once, so an empty list means an account without chats */
	gboolean has_loaded_rooms;
	/* The chat open beside the list, or NULL, and its messages, of CrimsonMessage, oldest first */
	char *open_room_id;
	/* The open chat, when the user reads it before they join, or else NULL */
	CrimsonRoom *previewed_room;
	/* The event ID of the message whose thread is open in place of the chat, or NULL */
	char *open_thread_id;
	/* Counts the chats opened, so the events of a chat left before are told apart from those of the open one */
	gint64 open_count;
	/* The last number asked for, which becomes open_count once that part of the chat shows */
	gint64 last_open;
	/* What shows is around a message, with a gap between it and the end of the chat */
	gboolean is_apart, is_loading_newer, has_all_newer;
	GListStore *messages;
	gboolean is_loading_older, has_all_history;
	/* The open chat does not fill its view yet, so older messages keep loading until it does or the start is reached,
	 * since only scrolling asks for more, and a thread shows its first message only at its start */
	gboolean wants_more_history;
	/* The others who write in each chat right now, as a GPtrArray of CrimsonRoom by room ID, for chats where anyone
	 * does */
	GHashTable *typing;
	/* Of CrimsonStatus by user ID, for everyone whom get_status was asked for or the engine told of */
	GHashTable *statuses;
	/* The emoji the user sent last from any device, the newest first, or NULL */
	char **recent_emoji;
	/* Of CrimsonSticker, the newest first */
	GListStore *stickers;
	/* The GIFs found for the search so far, as CrimsonSticker, and how many pages those are. A NULL search has not begun */
	GListStore *gifs;
	char *gif_search;
	gint64 gif_pages;
	gboolean is_finding_gifs, has_more_gifs, are_gifs_lost;
	/* By chat, an array of the CrimsonPacks that it offered when it was open last */
	GHashTable *known_packs;
	/* A LinkPreview for each link asked for */
	GHashTable *links;
	NotificationRules notifications;
	/* The draft that waits a moment before it goes to the engine, so typing sends few, or NULL */
	GVariant *pending_draft;
	/* The draft of the open chat is here, empty or not */
	gboolean has_draft;
	guint draft_timer;
	const SessionEvents *events;
	gpointer data;
	struct Engine *engine;
};

Session *create_session(const SessionEvents *events, gpointer data);
/* Whether an account finished signing in, so its chats and settings show */
gboolean is_signed_in(const Session *session);
/* Whether the row is the user's own profile */
gboolean is_yourself(Session *session, CrimsonRoom *room);
/* Asks how the server signs people in, and server_kind follows once the engine answers, which reports a change */
void check_server(Session *session, const char *server);
void sign_in(Session *session, const char *server, const char *user, const char *password);
/* Signs in on the page of the server, which sign_in_page names once the browser should show it, or makes a new
 * account there */
void sign_in_on_web(Session *session, const char *server, gboolean create_account);
void cancel_sign_in(Session *session);
void sign_out(Session *session);
/* Opens a chat, or the thread of its message with the event ID thread_id, or closes the open one for NULL */
void open_room(Session *session, const char *room_id, const char *thread_id);
/* Opens a chat that the user is not in, to read only */
void open_preview(Session *session, CrimsonRoom *room);
/* Asks for a page of older messages, unless one is on its way or the chat has no more */
void load_older_messages(Session *session);
void load_newer_messages(Session *session);
/* Loads the open chat around the message, or at its end for NULL. The message then comes into messages, unless part_shown
 * tells that it is nowhere */
void show_part(Session *session, const char *event_id);
/* Asks for the first message of the open chat from this time in milliseconds on, or else its last one */
void find_day(Session *session, gint64 time);
/* Withdraws what show_part or find_day asked for, unless it shows already */
void stop_showing_part(Session *session);
/* The packs that the user can use in the chat, of CrimsonPack. NULL is the open chat */
const GPtrArray *get_packs(const Session *session, const char *room_id);
/* Without a room when no chat is open. It lasts until another one opens */
ChatAddress get_open_address(const Session *session);
/* Sends a message, as an answer to the message with the event ID reply_to unless it is NULL */
void send_text(Session *session, ChatAddress address, const char *text, const char *reply_to);
/* Keeps session->person up to date for the page of a person, as a member of the room, or of none when it is empty.
 * Returns the follower that forget_person names */
guint follow_person(Session *session, const char *room_id, const char *person);
void forget_person(Session *session, guint follower);
/* The change is admit, remove, ban, unban, block, unblock or accept. The others in the chat read the reason, which is NULL
 * for none */
void change_person(Session *session, const char *room_id, const char *person, const char *change, const char *reason);
void set_role(Session *session, const char *room_id, const char *person, Role role);
/* Tells the people who run the server about a person, a room or space, or a message of the open chat */
void report_person(Session *session, const char *person, const char *reason);
void report_room(Session *session, const char *room_id, const char *reason);
void report_message(Session *session, const char *room_id, const char *event_id, const char *reason);
/* Change how a chat, or the user with no room, looks to everyone. The path names a PNG file the engine deletes, or is
 * empty to take the picture away */
void set_shown_name(Session *session, const char *room_id, const char *name);
void set_shown_picture(Session *session, const char *room_id, const char *path);
void set_topic(Session *session, const char *room_id, const char *topic);
/* Keeps session->devices up to date while they show. Returns the follower that forget_devices names */
guint follow_devices(Session *session);
void forget_devices(Session *session, guint follower);
/* The password is empty with confirms_on_page */
void sign_out_device(Session *session, const char *device, const char *password);
/* Compares emoji with that device, or for this one with any other, as verification_changed tells */
void start_verification(Session *session, const char *device);
/* Asks a person, by their ID and name, to compare emoji, which verification_changed follows as with a device */
void confirm_person(Session *session, const char *person, const char *name);
void answer_verification(Session *session, gboolean is_yes);
/* Asks who has read the message, which readers lists once the engine answers, up to this many of them */
void find_readers(Session *session, const char *event_id, guint most);
/* Asks who reacted to the message, which reactors lists once the engine answers */
void find_reactors(Session *session, const char *event_id);
/* Opens the page of the account on its server in the browser */
void open_account_page(Session *session);
/* Tells how it went in a notice */
void change_password(Session *session, const char *old, const char *new);
/* Sends a sticker to the open chat, as an answer to the message with the event ID or NULL */
void send_sticker(Session *session, const char *code, const char *reply_to);
/* Loads the files of a spelling dictionary, whose address lacks only their endings, into the folder */
void load_dictionary(Session *session, const char *language, const char *address, const char *folder);
/* Finds the GIFs for a search, or the popular ones for an empty one, and does nothing when it is the same again */
void find_gifs(Session *session, const char *search);
void find_more_gifs(Session *session);
/* Lets the same search start anew after it failed */
void forget_lost_gifs(Session *session);
/* Sends a GIF as send_sticker does a sticker */
void send_gif(Session *session, const char *code, const char *reply_to);
/* Makes a sticker of the user's own of a picture on this computer, which shows among them at once */
void add_sticker_file(Session *session, const char *path);
/* Makes the sticker of a message one of the user's own */
void add_sent_sticker(Session *session, const char *event_id);
void remove_sticker(Session *session, CrimsonSticker *sticker);
/* Makes the custom emoji of a message, by the request of its picture, one of the user's own */
void add_sent_emoji(Session *session, const char *event_id, const char *picture);
/* Takes the emoji at the index out of a pack of the user's own */
void remove_emoji(Session *session, CrimsonPack *pack, guint index);
/* Offers the pack in every chat, or only where it belongs */
void set_pack_everywhere(Session *session, CrimsonPack *pack, gboolean is_everywhere);
void set_takes_invites(Session *session, gboolean takes_invites);
void set_picture_previews(Session *session, PicturePreviews previews);
void set_invite_pictures(Session *session, gboolean are_shown);
/* Shows or hides the pictures of one message, which stays so */
void choose_picture(Session *session, const char *event_id, gboolean is_shown);
/* Whether the lists hold the chats of the shown space, or of none, so an empty list means that there are none */
gboolean knows_shown_rooms(Session *session);
/* Shows the changes in the open chat of the kinds that the user chose, after they chose */
void show_chosen_changes(Session *session);
/* Asks for who read the messages of the open chat, or for the marks in the user's own */
void show_readers_by_name(Session *session, gboolean names_readers);
/* Previews links in the chats that the preferences name */
void preview_chosen_links(Session *session);
/* Cleans the voice and opens the microphone as the preferences say now */
void apply_voice_choices(Session *session);
/* Asks what a web page says about itself, unless it is known or asked for, which link_loaded tells */
void load_link_preview(Session *session, const char *link);
/* NULL for a link nobody asked for */
const LinkPreview *get_link_preview(Session *session, const char *link);
/* Opens or closes the run of changes that the change with this ID is in */
void toggle_change_run(Session *session, const char *id);
/* Tells the user something in passing */
void send_notice(Session *session, const char *text);
/* Whether the user is still in this chat, and in this thread or outside all for NULL */
gboolean is_chat_open(Session *session, const char *room_id, const char *thread_id);
/* Whether the device or a person in the open chat has to be confirmed before anything goes out there */
gboolean must_confirm_device(const Session *session);
gboolean has_changed_person(const Session *session);
/* Whether the user can write in the open chat now */
gboolean may_write(const Session *session);
/* Looks for the people in the chat that a typed @name may mean, and mentionable lists them */
void find_mentionable(Session *session, const char *room_id, const char *text);
/* Asks how the text would look in the chat, which message_preview then holds */
void preview_message(Session *session, const char *room_id, const char *text);
/* Changes the text of a message of the user by its event ID */
void edit_message(Session *session, ChatAddress address, const char *event_id, const char *text);
/* Changes a message of the open chat by its event ID, and the timeline shows the result */
void toggle_reaction(Session *session, const char *event_id, const char *key);
/* Deletes these messages of the chat, by their event IDs, with a reason that may be empty */
void delete_messages(Session *session, const char *room_id, const char *const *event_ids, const char *reason);
/* Votes for an answer of a poll in the open chat, or takes that vote back */
void vote(Session *session, const char *event_id, const char *answer);
void send_poll(Session *session, const NewPoll *poll);
void send_place(Session *session, const NewPlace *place);
void end_poll(Session *session, const char *event_id);
/* Ends the live location that the user shares in the chat, from whichever device */
void stop_sharing(Session *session, const char *room_id);
void set_pinned(Session *session, const char *event_id, gboolean is_pinned);
gboolean is_pinned(Session *session, const char *event_id);
/* Sends the link of a person, a chat or a space to the chat room_id */
void share(Session *session, CrimsonRoom *subject, const char *room_id);
/* Asks for the link of the person, chat or space with that ID or address, which message_link brings. The servers know a
 * chat that the user is not in, and are NULL otherwise */
void ask_for_link(Session *session, const char *id, const char *const *via);
/* Lets anyone with the link into the chat, and then brings the link the same way */
void let_in_by_link(Session *session, const char *room_id);
/* Asks for the link to the message, which message_link brings */
void link_message(Session *session, const char *event_id);
/* Lists the messages of the chat that hold the words in found, which changes also when none do */
void find_messages(Session *session, const char *room_id, const char *text);
/* Lists the chats the user can write in whose name holds the text in targets, and sends messages to one of them */
void find_targets(Session *session, const char *text);
void forward_messages(Session *session, const char *const *event_ids, const char *room_id);
/* Answers a message of any chat, also one that is not open, and marks it read. The thread may be empty */
void answer_message(Session *session, const char *room_id, const char *thread_id, const char *event_id, const char *text);
/* Sends a message that did not go out again, or gives it up */
void resolve_unsent(Session *session, const char *room_id, const char *transaction, gboolean is_retry);
/* Opens the older messages with the recovery key the user typed */
void recover_history(Session *session, const char *key);
/* Asks for the recovery key this computer keeps, which recovery_key brings */
void request_recovery_key(Session *session);
/* Replaces a recovery key this computer does not have, and recovery_key brings the new one */
void make_recovery_key(Session *session);
/* Gives an account whose recovery key is lost a new one, which recovery_key brings once the user approved it, on the
 * page of the server or with the password on a server without one. Failures come through recovery_finished */
void start_recovery_over(Session *session, const char *password);
void call_off_recovery_start(Session *session);
/* Asks for the bytes of a message's picture or file by the request its message named, which media_loaded brings */
void load_media(Session *session, const char *request);
/* Writes the whole file of a message's media to the path, and a notice says how it went */
void save_media(Session *session, const char *request, const char *path);
/* Saves the whole file in the folder, under another name when a file there has this one */
void download_media(Session *session, const char *request, const char *folder, const char *name);
/* Takes the place of the files in the chat, so what the user sends next stays behind them. Returns the number of the
 * first, from which the others count up, for give_file */
gint64 send_files(Session *session, const OutgoingFiles *files);
/* Hands over a file once it is read, or NULL for one that cannot be read */
void give_file(Session *session, gint64 number, const OutgoingFile *file);
/* Keeps what the user wrote in the open chat or thread, so draft_loaded brings it back when the chat opens again. An empty
 * text without a target forgets it */
void keep_draft(Session *session, const Draft *draft);
/* Keeps the draft at once, which otherwise waits for a pause in the typing */
void send_pending_draft(Session *session);
/* Keeps the message that the user put aside in the open chat or thread in the same way, beside the draft */
void keep_aside(Session *session, const Draft *draft);
/* Keeps the message that the user writes in a window of its own in the same way. Once the window closes, leave_window puts
 * it with the draft, which words_returned tells */
void keep_window_draft(Session *session, ChatAddress address, const Draft *draft);
void leave_window(Session *session, ChatAddress address);
/* Tells whether the user is online, which the window has to be open for, unless they keep that to themselves */
void share_presence(Session *session);
/* Tells the others in the chat whether the user is writing */
void set_typing(Session *session, const char *room_id, gboolean is_typing);
/* Tells the server the user has read the open chat */
void mark_read(Session *session);
/* The line over the new messages goes below all that the user read in the open chat */
void move_new_line(Session *session);
/* Lists the chats of the shown space for NULL, else those of every space whose name holds the text */
void filter_rooms(Session *session, const char *text);
/* Stands for the low priority chats in place of the ID of a space */
#define LOW_PRIORITY_LIST "low-priority"
gboolean shows_low_priority(Session *session);
/* Moves the space to its place among the user's spaces, which stand in this order from now on. The order holds each
 * space once and ends with NULL */
void move_space(Session *session, const char *space_id, const char *const *order);
/* Lists only the chats of the space, the low priority chats, or the chats in no space for NULL */
void show_space(Session *session, const char *space_id);
/* Lists the space of the chat, or the chats in no space, so the chat shows in the list */
void reveal_room(Session *session, const char *room_id);
/* Looks for people and public chats that match the text, and the people and directory lists show them. An empty text
 * lists the biggest public chats, and NULL ends the search */
void search_directory(Session *session, const char *text);
/* Opens the direct chat with the person of this user ID, making it when there is none, and chat_started names it */
void start_chat(Session *session, const char *person);
/* Opens the chat with only the user in it, which the first time makes, as chat_found tells for the request
 * SAVED_MESSAGES_REQUEST */
void open_saved_messages(Session *session);
/* Finds the one chat, space or person that a matrix.to or matrix: link names, which chat_found tells for the link */
void open_link(Session *session, const char *link);
/* Accepts the invite to a room or joins a public one, and the chat list shows the result. Declining leaves */
void join_room(Session *session, CrimsonRoom *room);
void leave_room(Session *session, const char *room_id);
/* Declines the invite too */
void report_invite(Session *session, const char *room_id, const char *reason);
/* Asks those in the chat to let the user in, and the chat list shows the request until leave_room takes it back */
void ask_to_join(Session *session, CrimsonRoom *room);
/* Lists the "files" or "threads" of a chat in browsed, and then older ones, until forget_browsed or follow_info */
void browse_chat(Session *session, const char *room_id, const char *collection);
/* Lists the versions of an edited message of the open chat in browsed in the same way, as the "edits" */
void browse_edits(Session *session, const char *event_id);
void browse_more(Session *session);
void forget_browsed(Session *session);
/* Lists what is in a space the user is not in in space_preview, or nothing for NULL */
void preview_space(Session *session, const char *space_id);
/* Lists the user's groups whose name holds the text in space_chats, those in the space first */
void find_space_chats(Session *session, const char *space_id, const char *text);
/* Puts a chat in the space or takes it out, after the text that space_chats was last asked for */
void set_in_space(Session *session, const char *space_id, const char *room_id, gboolean is_inside, const char *text);
/* Change how a chat is set, and session->access follows. An empty name takes the address away */
void set_entry(Session *session, const char *room_id, const char *entry);
void set_history(Session *session, const char *room_id, const char *history);
void set_address(Session *session, const char *room_id, const char *name);
void set_listed(Session *session, const char *room_id, gboolean is_listed);
/* The right is one of session->access.rights, which everyone from the role up then has */
void set_right(Session *session, const char *room_id, const char *right, Role role);
/* Encrypts the messages from now on, which nobody can turn off again */
void encrypt_room(Session *session, const char *room_id);
/* Moves the chat to a new room of the newest version, and everyone in it gets an invite unless anyone can join */
void upgrade_room(Session *session, const char *room_id);
/* Keeps access up to date for the chat whose info shows, and drops all that is kept of the one before, or of any chat
 * for NULL */
void follow_info(Session *session, const char *room_id);
/* Lists the people the user may invite to the chat of info_room_id whose name holds the text in invitees, or the people
 * the user chats with for an empty text */
void find_invitees(Session *session, const char *text);
/* Invites a person by user ID to the chat of info_room_id, and invitees changes as the invite goes out and is
 * answered, after which each MemberList of the chat lists them */
void invite_person(Session *session, const char *person);
/* The one status of a person, which stays theirs until the user signs out */
CrimsonStatus *get_status(Session *session, const char *user_id);
InviteState get_invite_state(Session *session, const char *person);
/* The mode in words, such as Only mentions */
const char *describe_notification_mode(NotificationMode mode);
NotificationMode get_notification_mode(Session *session, const char *room_id);
/* What notifies changes on every device of the user, and session->notifications follows */
void set_notification_mode(Session *session, const char *room_id, NotificationMode mode);
/* Whether each message of the direct chats, or of the group chats, notifies */
void set_kind_notifies(Session *session, gboolean is_direct, gboolean notifies);
/* The occasion is "own-mention", "everyone-mention" or "invite" */
void set_occasion_notifies(Session *session, const char *occasion, gboolean notifies);
void set_keyword(Session *session, const char *word, gboolean is_added);
void mark_room_read(Session *session, const char *room_id);
void mark_room_unread(Session *session, const char *room_id);
/* Keeps the chat at the top of the list, or lets it go back among the others */
void set_favourite(Session *session, const char *room_id, gboolean is_favourite);
/* Shows the chat only among the low priority chats, or where it was before */
void set_low_priority(Session *session, const char *room_id, gboolean is_low_priority);
/* Makes a group, or a space when is_space, inside the space space_id unless it is NULL, and room_created
 * tells how it went */
void make_room(Session *session, const char *name, gboolean is_space, const char *space_id);
/* Stops the engine, which may take a moment while it finishes with the server. Events still on their way point at
 * the session, so it stays allocated */
void stop_session(Session *session);
