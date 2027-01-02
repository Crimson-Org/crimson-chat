#include "session/session.h"
#include "voice/camera-view.h"

#include "app/preferences.h"
#include "common/storage/key-store.h"
#include "conversation/message.h"
#include "lang/en.h"
#include "rooms/room.h"
#include "session/engine.h"
#include "session/fields.h"
#include "session/listed.h"

/* What an event from the engine does to the session, one for each kind of event */
typedef struct {
	const char *kind;
	void (*apply)(Session *session, GVariantDict *event);
} EventHandler;

/* An event on its way from an engine thread to the main loop */
typedef struct {
	Session *session;
	GVariant *event;
} PendingEvent;


static void report_change(Session *session) {
	if (session->events->changed)
		session->events->changed(session, session->data);
}


static void set_problem(Session *session, const char *problem) {
	g_free(session->problem);
	session->problem = problem ? g_strdup(problem) : NULL;
}


/* Nothing of the account that signed out shows to the next one */
static void forget_account(Session *session) {
	GListStore *lists[] = {session->rooms, session->open_rooms, session->people, session->yourself, session->directory, session->found_messages, session->spaces,
		session->space_rooms, session->space_preview, session->messages, session->invitees,
		session->info_rooms, session->space_chats, session->browsed,
		session->person, session->shared_rooms, session->devices, session->blocked, session->pinned, session->found, session->targets,
		session->readers, session->reactors, session->mentionable, session->message_preview, session->stickers,
		session->gifs};
	GHashTable *tables[] = {session->links, session->statuses, session->typing, session->space_badges, session->known_space_rooms,
		session->known_shared_rooms,
		session->known_previews, session->known_packs, session->invites, session->roles, session->seen_rows, session->notifications.chats};
	char **ids[] = {&session->shown_space_id, &session->search_text, &session->open_room_id, &session->open_thread_id,
		&session->info_room_id, &session->invitee_text, &session->browsed_room_id,
		&session->browsed_collection, &session->found_text, &session->mention_text, &session->previewed_text, &session->joinable_space_id,
		&session->previewed_space_id, &session->new_chat, &session->readers_of, &session->newest_row, &session->reactors_of, &session->changed_id, &session->followed_person,
		&session->changed_name, &session->suspension_help, &session->targets_text};
	char **texts[] = {&session->user_id, &session->display_name, &session->avatar, &session->rooms_text,
		&session->rooms_space_id};
	NotificationRules *rules = &session->notifications;

	for (guint index = 0; index < G_N_ELEMENTS(ids); index++)
		g_clear_pointer(ids[index], g_free);
	for (guint index = 0; index < G_N_ELEMENTS(texts); index++)
		g_set_str(texts[index], "");
	for (guint index = 0; index < G_N_ELEMENTS(tables); index++)
		g_hash_table_remove_all(tables[index]);
	g_clear_object(&session->previewed_room);
	g_clear_pointer(&session->verification, g_variant_unref);
	g_clear_pointer(&session->pending_draft, g_variant_unref);
	g_clear_handle_id(&session->draft_timer, g_source_remove);
	g_strfreev(rules->keywords);
	*rules = (NotificationRules){.keywords = g_new0(char *, 1), .chats = rules->chats};
	forget_call(&session->call);
	session->person_rights = (PersonRights){0};
	session->has_loaded_rooms = session->needs_recovery = session->is_unlocked = FALSE;
	session->has_confirmer = session->sign_out_loses_history = FALSE;
	session->wants_attention = session->has_unread = session->is_searching_directory = session->is_listing_space = FALSE;
	session->has_account_page = session->can_change_password = session->confirms_on_page = FALSE;
	session->can_refuse_invites = session->takes_invites = session->is_suspended = FALSE;
	session->picture_previews = PREVIEWS_ON;
	session->shows_invite_pictures = TRUE;
	session->knows_picture_rules = FALSE;
	session->upload_limit = 0;
	session->must_confirm = session->is_open_encrypted = session->cannot_share_rooms = FALSE;
	g_clear_pointer(&session->recent_emoji, g_strfreev);
	g_clear_pointer(&session->gif_search, g_free);
	for (guint index = 0; index < G_N_ELEMENTS(lists); index++)
		g_list_store_remove_all(lists[index]);
	for (guint index = 0; index < session->member_lists->len; index++)
		load_members(g_ptr_array_index(session->member_lists, index), NULL);
}


static void apply_state(Session *session, GVariantDict *event) {
	static const struct {
		const char *name;
		SessionState state;
	} STATES[] = {
		{"signed-out", SESSION_SIGNED_OUT},
		{"signing-in", SESSION_SIGNING_IN},
		{"restoring", SESSION_CONNECTING},
		{"idle", SESSION_CONNECTING},
		{"online", SESSION_ONLINE},
		{"offline", SESSION_OFFLINE},
		{"stopped", SESSION_CONNECTING},
		{"error", SESSION_FAILED},
	};
	const char *name = NULL, *user = NULL;

	if (!g_variant_dict_lookup(event, "state", "&s", &name))
		return;
	g_message("session: %s", name);
	for (guint index = 0; index < G_N_ELEMENTS(STATES); index++)
		if (g_str_equal(STATES[index].name, name))
			session->state = STATES[index].state;
	if (g_variant_dict_lookup(event, "user", "&s", &user)) {
		g_free(session->user_id);
		session->user_id = g_strdup(user);
	}
	/* Why a session ended shows until the user signs in again, whatever its last syncs still report */
	if (session->state == SESSION_SIGNING_IN || session->state == SESSION_ONLINE)
		set_problem(session, NULL);
	if (session->state != SESSION_SIGNING_IN)
		g_clear_pointer(&session->sign_in_page, g_free);
	/* Without the server, nobody can be seen to stop typing, so nobody is shown typing */
	if (session->state != SESSION_ONLINE)
		g_hash_table_remove_all(session->typing);
	if (session->state == SESSION_SIGNED_OUT)
		forget_account(session);
	report_change(session);
}


/* The rooms the user can join change over together with the chats above them, so two spaces never show mixed */
static void list_joinable_rooms(Session *session) {
	const char *shown = session->shown_space_id ? session->shown_space_id : "";
	GPtrArray *rooms = g_hash_table_lookup(session->known_space_rooms, shown);

	if (!g_str_equal(session->rooms_space_id, shown))
		return;
	if (g_set_str(&session->joinable_space_id, shown))
		g_list_store_remove_all(session->space_rooms);
	if (rooms)
		replace_listed(session->space_rooms, rooms);
}


static void list_info_rooms(Session *session) {
	GPtrArray *rooms = session->info_room_id ? g_hash_table_lookup(session->known_space_rooms, session->info_room_id) : NULL;

	if (rooms)
		replace_listed(session->info_rooms, rooms);
	else
		g_list_store_remove_all(session->info_rooms);
	/* Those who show the list still have to hear that all of it loaded */
	g_list_model_items_changed(G_LIST_MODEL(session->info_rooms), 0, 0, 0);
}


static void apply_rooms(Session *session, GVariantDict *event) {
	const char *text = "", *space = "";

	apply_splices(session->rooms, event, (ItemReader)crimson_room_new);
	g_variant_dict_lookup(event, "text", "&s", &text);
	g_variant_dict_lookup(event, "space", "&s", &space);
	if (g_str_equal(text, session->rooms_text) && g_str_equal(space, session->rooms_space_id))
		return;
	g_free(session->rooms_text);
	session->rooms_text = g_strdup(text);
	g_free(session->rooms_space_id);
	session->rooms_space_id = g_strdup(space);
	list_joinable_rooms(session);
	report_change(session);
}


static void apply_open_room(Session *session, GVariantDict *event) {
	g_autoptr(GPtrArray) rooms = read_listed(event, "rooms");

	replace_listed(session->open_rooms, rooms);
}


/* A search that answers after the text changed again is dropped, since a newer answer is on its way */
static gboolean answers_search(GVariantDict *event, const char *searched) {
	const char *text = NULL;

	return g_variant_dict_lookup(event, "text", "&s", &text) && g_strcmp0(text, searched) == 0;
}


static void apply_directory(Session *session, GVariantDict *event) {
	if (!answers_search(event, session->search_text))
		return;
	g_autoptr(GPtrArray) people = read_listed(event, "people");
	g_autoptr(GPtrArray) rooms = read_listed(event, "rooms");
	replace_listed(session->people, people);
	replace_listed(session->directory, rooms);
	report_change(session);
}


static void apply_found_everywhere(Session *session, GVariantDict *event) {
	if (!answers_search(event, session->search_text))
		return;
	g_autoptr(GPtrArray) messages = read_listed(event, "messages");
	replace_listed(session->found_messages, messages);
	report_change(session);
}


static void apply_search_done(Session *session, GVariantDict *event) {
	if (!answers_search(event, session->search_text))
		return;
	session->is_searching_directory = FALSE;
	report_change(session);
}


static void apply_notify(Session *session, GVariantDict *event) {
	Notice notice = {.room_id = "", .title = "", .sender = "", .body = "", .event_id = "", .thread_id = ""};

	g_variant_dict_lookup(event, "room", "&s", &notice.room_id);
	g_variant_dict_lookup(event, "title", "&s", &notice.title);
	g_variant_dict_lookup(event, "sender", "&s", &notice.sender);
	g_variant_dict_lookup(event, "body", "&s", &notice.body);
	g_variant_dict_lookup(event, "event-id", "&s", &notice.event_id);
	g_variant_dict_lookup(event, "thread", "&s", &notice.thread_id);
	g_variant_dict_lookup(event, "can-reply", "b", &notice.can_reply);
	g_variant_dict_lookup(event, "is-invite", "b", &notice.is_invite);
	g_variant_dict_lookup(event, "is-space", "b", &notice.is_space);
	g_variant_dict_lookup(event, "is-mention", "b", &notice.is_mention);
	if (session->events->notify)
		session->events->notify(session, &notice, session->data);
}


static void apply_message_blocked(Session *session, GVariantDict *event) {
	const char *room = "", *reason = "";

	g_variant_dict_lookup(event, "room", "&s", &room);
	g_variant_dict_lookup(event, "reason", "&s", &reason);
	if (session->events->message_blocked)
		session->events->message_blocked(session, room, reason, session->data);
}


static void apply_badges(Session *session, GVariantDict *event) {
	g_autoptr(GVariant) badges = g_variant_dict_lookup_value(event, "badges", G_VARIANT_TYPE("av"));
	gsize count = badges ? g_variant_n_children(badges) : 0;

	g_hash_table_remove_all(session->space_badges);
	session->wants_attention = FALSE;
	session->has_unread = FALSE;
	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(badges, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		g_auto(GVariantDict) badge_fields;
		const char *id = NULL;
		SpaceBadge *badge = g_new0(SpaceBadge, 1);

		g_variant_dict_init(&badge_fields, fields);
		g_variant_dict_lookup(&badge_fields, "id", "&s", &id);
		g_variant_dict_lookup(&badge_fields, "unread", "x", &badge->unread);
		g_variant_dict_lookup(&badge_fields, "is-wanted", "b", &badge->is_wanted);
		session->wants_attention |= badge->is_wanted;
		session->has_unread |= badge->unread > 0;
		g_hash_table_replace(session->space_badges, g_strdup(id ? id : ""), badge);
	}
	report_change(session);
}


static void apply_spaces(Session *session, GVariantDict *event) {
	g_autoptr(GPtrArray) spaces = read_listed(event, "spaces");

	replace_listed(session->spaces, spaces);
}


gboolean shows_low_priority(Session *session) {
	return g_strcmp0(session->shown_space_id, LOW_PRIORITY_LIST) == 0;
}


gboolean is_yourself(Session *session, CrimsonRoom *room) {
	return room->is_person && g_strcmp0(room->id, session->user_id) == 0;
}


gboolean knows_shown_rooms(Session *session) {
	const char *shown = session->shown_space_id ? session->shown_space_id : "";

	if (!session->has_loaded_rooms || !g_str_equal(session->rooms_space_id, shown))
		return FALSE;
	return !session->shown_space_id || shows_low_priority(session)
		|| g_hash_table_contains(session->known_space_rooms, session->shown_space_id);
}


static void pick_shown_space(Session *session, const char *space_id) {
	g_set_str(&session->shown_space_id, space_id);
	session->is_listing_space = space_id && !shows_low_priority(session);
	list_joinable_rooms(session);
	report_change(session);
}


/* The engine moved to the list of a chat that was asked for, which is the chats in no space for "" */
static void apply_space_shown(Session *session, GVariantDict *event) {
	const char *space = NULL;

	g_variant_dict_lookup(event, "space", "&s", &space);
	pick_shown_space(session, space && space[0] ? space : NULL);
}


static void apply_space_rooms(Session *session, GVariantDict *event) {
	const char *space = NULL;

	if (!g_variant_dict_lookup(event, "space", "&s", &space))
		return;
	g_hash_table_replace(session->known_space_rooms, g_strdup(space), read_listed(event, "rooms"));
	if (g_strcmp0(space, session->info_room_id) == 0) {
		g_variant_dict_lookup(event, "is-loading", "b", &session->is_listing_info);
		list_info_rooms(session);
	}
	if (g_strcmp0(space, session->shown_space_id) != 0)
		return;
	g_variant_dict_lookup(event, "is-loading", "b", &session->is_listing_space);
	list_joinable_rooms(session);
	report_change(session);
}


static void apply_space_preview(Session *session, GVariantDict *event) {
	const char *space = NULL;

	if (!g_variant_dict_lookup(event, "space", "&s", &space) || g_strcmp0(space, session->previewed_space_id) != 0)
		return;
	g_variant_dict_lookup(event, "is-loading", "b", &session->is_previewing);
	g_variant_dict_lookup(event, "is-cut-short", "b", &session->is_preview_cut_short);
	GPtrArray *rooms = read_listed(event, "rooms"), *known = g_hash_table_lookup(session->known_previews, space);
	gboolean is_part = session->is_previewing || session->is_preview_cut_short;
	/* The first pages hold less than the list from last time, which stays until there is more to show */
	if (is_part && known && known->len > rooms->len) {
		g_ptr_array_unref(rooms);
		rooms = g_ptr_array_ref(known);
	}
	g_hash_table_replace(session->known_previews, g_strdup(space), rooms);
	replace_listed(session->space_preview, rooms);
}


static void apply_chat_started(Session *session, GVariantDict *event) {
	const char *person = NULL, *room = NULL;

	if (g_variant_dict_lookup(event, "person", "&s", &person) && g_variant_dict_lookup(event, "room", "&s", &room)
		&& session->events->chat_started)
		session->events->chat_started(session, person, room, session->data);
}


/* A chat that was open before may still send a last change, which belongs to no list now */
static gboolean is_open_room(Session *session, GVariantDict *event) {
	gint64 open = 0;

	return g_variant_dict_lookup(event, "open", "x", &open) && open == session->open_count;
}


static void apply_chat_lost(Session *session, GVariantDict *event) {
	static const char *const KINDS[] = {[LOST_CHAT] = "chat", [LOST_INVITE] = "invite", [LOST_REQUEST] = "request"};
	LostChat lost = {"", "", "", "", LOST_CHAT, FALSE};
	const char *kind = "";

	if (!session->events->chat_lost)
		return;
	g_variant_dict_lookup(event, "lost", "&s", &kind);
	for (LostKind index = 0; index < G_N_ELEMENTS(KINDS); index++)
		if (g_str_equal(kind, KINDS[index]))
			lost.kind = index;
	g_variant_dict_lookup(event, "room", "&s", &lost.room_id);
	g_variant_dict_lookup(event, "name", "&s", &lost.name);
	g_variant_dict_lookup(event, "by", "&s", &lost.by);
	g_variant_dict_lookup(event, "reason", "&s", &lost.reason);
	g_variant_dict_lookup(event, "is-banned", "b", &lost.is_banned);
	session->events->chat_lost(session, &lost, session->data);
}


static void apply_seen(Session *session, GVariantDict *event) {
	const char *room_id = "", *thread_id = "";

	g_variant_dict_lookup(event, "room", "&s", &room_id);
	g_variant_dict_lookup(event, "thread", "&s", &thread_id);
	if (session->events->notice_seen)
		session->events->notice_seen(session, room_id, thread_id, session->data);
}


static void apply_preview_failed(Session *session, GVariantDict *event) {
	if (is_open_room(session, event) && session->events->preview_failed)
		session->events->preview_failed(session, session->data);
}


static void apply_timeline(Session *session, GVariantDict *event) {
	if (is_open_room(session, event))
		apply_splices(session->messages, event, (ItemReader)crimson_message_new);
}


static void apply_file_left(Session *session, GVariantDict *event) {
	gint64 number = 0;
	gboolean is_done = TRUE;

	g_variant_dict_lookup(event, "is-done", "b", &is_done);
	if (g_variant_dict_lookup(event, "number", "x", &number) && session->events->file_left)
		session->events->file_left(session, number, is_done, session->data);
}


static CrimsonMessage *find_loaded_message(Session *session, const char *event_id) {
	GListModel *messages = G_LIST_MODEL(session->messages);

	for (guint index = g_list_model_get_n_items(messages); index > 0; index--) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index - 1);
		if (g_str_equal(message->event_id, event_id))
			return g_steal_pointer(&message);
	}
	return NULL;
}


/* Whether the user sees the chat, or the thread in it, that the event is about */
static gboolean is_shown_place(Session *session, GVariantDict *event) {
	const char *room = "", *thread = "";

	g_variant_dict_lookup(event, "room", "&s", &room);
	g_variant_dict_lookup(event, "thread", "&s", &thread);
	return g_strcmp0(room, session->open_room_id) == 0
		&& g_str_equal(thread, session->open_thread_id ? session->open_thread_id : "");
}


/* A message that is not loaded still has its ID, so what the user writes about it never goes out as a new message. The
 * rest of it follows in a late draft */
static CrimsonMessage *find_written_about(Session *session, const char *event_id) {
	CrimsonMessage *message = find_loaded_message(session, event_id);
	if (message)
		return message;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'load-target'>, 'event-id': <%s>, 'open': <%x>}",
		event_id, session->open_count));
	g_autoptr(GVariant) fields =
		g_variant_ref_sink(g_variant_new_parsed("{'kind': <'message'>, 'event-id': <%s>}", event_id));
	return crimson_message_new(fields);
}


/* A chat that is not open yet finds them in its draft */
static void apply_words_returned(Session *session, GVariantDict *event) {
	Draft returned = {.text = ""};
	const char *target = "";

	if (!is_shown_place(session, event) || !session->has_draft || !session->events->words_returned)
		return;
	g_variant_dict_lookup(event, "words", "&s", &returned.text);
	g_variant_dict_lookup(event, "target", "&s", &target);
	g_variant_dict_lookup(event, "is-edit", "b", &returned.is_edit);
	g_variant_dict_lookup(event, "is-aside", "b", &returned.is_aside);
	g_autoptr(CrimsonMessage) message = target[0] ? find_written_about(session, target) : NULL;
	returned.target = message;
	session->events->words_returned(session, &returned, session->data);
}


/* The message stays the same one, so its row does too */
static void apply_upload(Session *session, GVariantDict *event) {
	const char *id = "";
	guint index = g_list_model_get_n_items(G_LIST_MODEL(session->messages));

	if (!is_open_room(session, event))
		return;
	g_variant_dict_lookup(event, "id", "&s", &id);
	while (index-- > 0) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(G_LIST_MODEL(session->messages), index);
		if (!g_str_equal(message->id, id))
			continue;
		g_variant_dict_lookup(event, "sent", "x", &message->upload_sent);
		g_variant_dict_lookup(event, "total", "x", &message->upload_total);
		if (session->events->upload_moved)
			session->events->upload_moved(session, message, session->data);
		return;
	}
}


static void clear_rows(Session *session) {
	session->is_loading_older = session->is_loading_newer = FALSE;
	session->has_all_history = session->has_all_newer = FALSE;
	session->wants_more_history = session->knows_readers = FALSE;
	g_clear_pointer(&session->newest_row, g_free);
	g_hash_table_remove_all(session->seen_rows);
	g_list_store_remove_all(session->messages);
}


static void apply_new_messages(Session *session, GVariantDict *event) {
	gint64 count = 0;

	if (!is_open_room(session, event))
		return;
	g_variant_dict_lookup(event, "count", "x", &count);
	if (session->events->new_messages_expected)
		session->events->new_messages_expected(session, (guint)count, session->data);
}


static void apply_part(Session *session, GVariantDict *event) {
	const char *place = "";
	gint64 open = 0;

	g_variant_dict_lookup(event, "place", "&s", &place);
	if (!g_variant_dict_lookup(event, "open", "x", &open) || open < session->open_count)
		return;
	gboolean is_missing = g_str_equal(place, "missing");
	/* The engine is already at a part that shows, even when another was asked for since, while a missing one matters
	 * only to the last who asked */
	if (is_missing && open != session->last_open)
		return;
	if (!is_missing) {
		session->open_count = open;
		session->is_apart = g_str_equal(place, "apart");
		clear_rows(session);
	}
	if (session->events->part_shown)
		session->events->part_shown(session, is_missing, session->data);
}


static void apply_day(Session *session, GVariantDict *event) {
	const char *event_id = NULL;
	gint64 open = 0;

	g_variant_dict_lookup(event, "event-id", "&s", &event_id);
	/* The user went elsewhere since */
	if (!g_variant_dict_lookup(event, "open", "x", &open) || open != session->last_open)
		return;
	if (session->events->day_found)
		session->events->day_found(session, event_id, session->data);
}


static void apply_newer(Session *session, GVariantDict *event) {
	gboolean has_failed = FALSE;

	if (!is_open_room(session, event))
		return;
	session->is_loading_newer = FALSE;
	g_variant_dict_lookup(event, "complete", "b", &session->has_all_newer);
	g_variant_dict_lookup(event, "failed", "b", &has_failed);
	if (!has_failed && session->events->history_loaded)
		session->events->history_loaded(session, session->data);
}


static void apply_history(Session *session, GVariantDict *event) {
	gboolean failed = FALSE;

	if (!is_open_room(session, event))
		return;
	session->is_loading_older = FALSE;
	g_variant_dict_lookup(event, "complete", "b", &session->has_all_history);
	g_variant_dict_lookup(event, "failed", "b", &failed);
	if (!failed && session->wants_more_history)
		load_older_messages(session);
	if (session->events->history_loaded)
		session->events->history_loaded(session, session->data);
}


static void apply_draft(Session *session, GVariantDict *event) {
	g_autoptr(GVariant) item = g_variant_dict_lookup_value(event, "target", G_VARIANT_TYPE_VARDICT);
	g_autoptr(CrimsonMessage) target = item ? crimson_message_new(item) : NULL;
	Draft draft = {.text = "", .target = target};

	if (!is_open_room(session, event))
		return;
	g_variant_dict_lookup(event, "text", "&s", &draft.text);
	g_variant_dict_lookup(event, "is-edit", "b", &draft.is_edit);
	g_variant_dict_lookup(event, "is-aside", "b", &draft.is_aside);
	g_variant_dict_lookup(event, "is-late", "b", &draft.is_late);
	session->has_draft = session->has_draft || !draft.is_aside;
	if (session->events->draft_loaded)
		session->events->draft_loaded(session, &draft, session->data);
}


/* Lists that belong to a chat whose info is no longer shown are dropped */
static gboolean is_info_room(Session *session, GVariantDict *event) {
	const char *room = NULL;

	return g_variant_dict_lookup(event, "room", "&s", &room) && g_strcmp0(room, session->info_room_id) == 0;
}


static void apply_members(Session *session, GVariantDict *event) {
	gint64 number = read_number(event, "list");

	if (number >= 0 && number < session->member_lists->len)
		apply_member_list(g_ptr_array_index(session->member_lists, number), event);
}


static void replace_text(char **kept, GVariantDict *event, const char *key) {
	g_free(*kept);
	*kept = NULL;
	g_variant_dict_lookup(event, key, "s", kept);
}


static void report_access(Session *session) {
	if (session->events->access_changed)
		session->events->access_changed(session, session->data);
}


static void apply_access(Session *session, GVariantDict *event) {
	ChatAccess *access = &session->access;

	if (!is_info_room(session, event))
		return;
	replace_text(&access->entry, event, "entry");
	replace_text(&access->history, event, "history");
	replace_text(&access->space, event, "space");
	replace_text(&access->address, event, "address");
	replace_text(&access->server, event, "server");
	g_strfreev(access->entries);
	access->entries = read_texts(event, "entries");
	g_strfreev(access->histories);
	access->histories = read_texts(event, "histories");
	g_clear_pointer(&access->rights, g_variant_unref);
	access->rights = g_variant_dict_lookup_value(event, "rights", G_VARIANT_TYPE_VARDICT);
	g_variant_dict_lookup(event, "is-encrypted", "b", &access->is_encrypted);
	g_variant_dict_lookup(event, "can-change-entry", "b", &access->can_change_entry);
	g_variant_dict_lookup(event, "can-change-history", "b", &access->can_change_history);
	g_variant_dict_lookup(event, "can-change-address", "b", &access->can_change_address);
	g_variant_dict_lookup(event, "can-change-rights", "b", &access->can_change_rights);
	g_variant_dict_lookup(event, "can-change-chats", "b", &access->can_change_chats);
	g_variant_dict_lookup(event, "can-encrypt", "b", &access->can_encrypt);
	g_variant_dict_lookup(event, "can-upgrade", "b", &access->can_upgrade);
	g_variant_dict_lookup(event, "is-upgrading", "b", &access->is_upgrading);
	access->is_refused = g_variant_dict_contains(event, "is-refused");
	report_access(session);
	access->is_refused = FALSE;
}


static void apply_listing(Session *session, GVariantDict *event) {
	if (!is_info_room(session, event))
		return;
	g_variant_dict_lookup(event, "is-listed", "b", &session->access.is_listed);
	report_access(session);
}


/* The rows above what is new stay as they are, so the user keeps their place */
static void apply_browsed(Session *session, GVariantDict *event) {
	g_autoptr(GVariant) splices = g_variant_dict_lookup_value(event, "splices", G_VARIANT_TYPE("av"));
	gint64 open = 0;

	if (!g_variant_dict_lookup(event, "open", "x", &open) || open != session->browse_count)
		return;
	g_variant_dict_lookup(event, "is-complete", "b", &session->has_all_browsed);
	apply_splices(session->browsed, event, (ItemReader)crimson_message_new);
	/* Those who show the list still have to hear that all of it loaded */
	if (!splices || g_variant_n_children(splices) == 0)
		g_list_model_items_changed(G_LIST_MODEL(session->browsed), 0, 0, 0);
}


/* An empty message takes the place of one that was deleted, since the engine counts on the places of the others */
static void apply_deleted(Session *session, GVariantDict *event) {
	const char *event_id = "";

	g_variant_dict_lookup(event, "event-id", "&s", &event_id);
	for (guint index = g_list_model_get_n_items(G_LIST_MODEL(session->browsed)); index > 0; index--) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(G_LIST_MODEL(session->browsed), index - 1);
		if (!g_str_equal(message->event_id, event_id))
			continue;
		g_autoptr(GVariant) fields = g_variant_ref_sink(g_variant_new_parsed("@a{sv} {}"));
		g_autoptr(CrimsonMessage) empty = read_item_fields(fields, (ItemReader)crimson_message_new);
		g_list_store_splice(session->browsed, index - 1, 1, (gpointer *)&empty, 1);
	}
}


/* What was shown as deleted is still there */
static void apply_deletion_refused(Session *session, GVariantDict *event) {
	const char *room = "";

	g_variant_dict_lookup(event, "room", "&s", &room);
	if (g_strcmp0(session->browsed_room_id, room) == 0 && g_strcmp0(session->browsed_collection, "edits") != 0)
		browse_chat(session, session->browsed_room_id, session->browsed_collection);
}


static void apply_space_chats(Session *session, GVariantDict *event) {
	g_autoptr(GPtrArray) rooms = read_listed(event, "rooms");

	if (is_info_room(session, event))
		replace_listed(session->space_chats, rooms);
}


static void apply_pinned(Session *session, GVariantDict *event) {
	g_autoptr(GPtrArray) messages = read_items(event, "messages", (ItemReader)crimson_message_new);

	if (is_open_room(session, event))
		replace_listed(session->pinned, messages);
}


static void read_roles(Session *session, GVariantDict *event) {
	g_autoptr(GVariant) roles = g_variant_dict_lookup_value(event, "roles", G_VARIANT_TYPE_VARDICT);
	GVariantIter iter;
	const char *id;
	GVariant *label;

	g_hash_table_remove_all(session->roles);
	if (!roles)
		return;
	g_variant_iter_init(&iter, roles);
	while (g_variant_iter_loop(&iter, "{&sv}", &id, &label))
		g_hash_table_insert(session->roles, g_strdup(id), g_variant_dup_string(label, NULL));
}


static void apply_rights(Session *session, GVariantDict *event) {
	const char *new_chat = "", *changed_id = "", *changed_name = "";

	if (!is_open_room(session, event))
		return;
	g_variant_dict_lookup(event, "can-write", "b", &session->can_write);
	g_variant_dict_lookup(event, "can-pin", "b", &session->can_pin);
	g_variant_dict_lookup(event, "can-delete", "b", &session->can_delete);
	session->can_talk = read_flag(event, "can-talk");
	session->can_all_talk = read_flag(event, "can-all-talk");
	session->can_let_talk = read_flag(event, "can-change-levels") && !session->can_all_talk;
	g_variant_dict_lookup(event, "new-chat", "&s", &new_chat);
	g_variant_dict_lookup(event, "is-encrypted", "b", &session->is_open_encrypted);
	g_variant_dict_lookup(event, "changed-id", "&s", &changed_id);
	g_variant_dict_lookup(event, "changed-name", "&s", &changed_name);
	g_set_str(&session->changed_id, changed_id);
	g_set_str(&session->changed_name, changed_name);
	read_roles(session, event);
	g_free(session->new_chat);
	session->new_chat = new_chat[0] ? g_strdup(new_chat) : NULL;
	if (session->events->rights_changed)
		session->events->rights_changed(session, session->data);
}


static void apply_distrust(Session *session, GVariantDict *event) {
	g_variant_dict_lookup(event, "must-confirm", "b", &session->must_confirm);
	if (session->events->rights_changed)
		session->events->rights_changed(session, session->data);
}


static void apply_targets(Session *session, GVariantDict *event) {
	g_autoptr(GPtrArray) rooms = read_listed(event, "rooms");

	replace_text(&session->targets_text, event, "text");
	replace_listed(session->targets, rooms);
}


static void apply_found_messages(Session *session, GVariantDict *event) {
	if (!answers_search(event, session->found_text))
		return;
	g_variant_dict_lookup(event, "is-searching", "b", &session->is_finding);
	g_variant_dict_lookup(event, "has-failed", "b", &session->has_finding_failed);
	g_variant_dict_lookup(event, "has-all", "b", &session->has_searched_all);
	g_autoptr(GPtrArray) messages = read_items(event, "messages", (ItemReader)crimson_message_new);

	replace_listed(session->found, messages);
}


static void apply_message_link(Session *session, GVariantDict *event) {
	const char *link = NULL, *message = NULL;

	if (g_variant_dict_lookup(event, "link", "&s", &link) && g_variant_dict_lookup(event, "message", "&s", &message)
		&& session->events->message_link)
		session->events->message_link(session, link, message, session->data);
}


static void apply_dictionary(Session *session, GVariantDict *event) {
	const char *language = NULL;
	gboolean is_loaded = FALSE;

	if (g_variant_dict_lookup(event, "language", "&s", &language)
		&& g_variant_dict_lookup(event, "is-loaded", "b", &is_loaded) && session->events->dictionary_loaded)
		session->events->dictionary_loaded(session, language, is_loaded, session->data);
}


static void apply_person(Session *session, GVariantDict *event) {
	g_autoptr(GVariant) fields = g_variant_dict_lookup_value(event, "person", G_VARIANT_TYPE_VARDICT);
	g_autoptr(GVariant) rights = fields ? g_variant_lookup_value(fields, "rights", G_VARIANT_TYPE_VARDICT) : NULL;
	PersonRights *shown = &session->person_rights;

	if (!rights)
		return;
	*shown = (PersonRights){0};
	g_variant_lookup(rights, "role", "x", &shown->role);
	g_variant_lookup(rights, "is-blocked", "b", &shown->is_blocked);
	g_variant_lookup(rights, "is-banned", "b", &shown->is_banned);
	g_variant_lookup(rights, "can-change-role", "b", &shown->can_change_role);
	g_variant_lookup(rights, "can-remove", "b", &shown->can_remove);
	g_variant_lookup(rights, "can-ban", "b", &shown->can_ban);
	g_variant_lookup(rights, "is-asking", "b", &shown->is_asking);
	g_variant_lookup(rights, "can-admit", "b", &shown->can_admit);
	g_variant_lookup(rights, "is-confirmed", "b", &shown->is_confirmed);
	g_variant_lookup(rights, "can-confirm", "b", &shown->can_confirm);
	g_autoptr(CrimsonRoom) person = crimson_room_new(fields);
	g_list_store_splice(session->person, 0, g_list_model_get_n_items(G_LIST_MODEL(session->person)), (gpointer *)&person, 1);
}


static void apply_shared_rooms(Session *session, GVariantDict *event) {
	const char *person = "";
	GPtrArray *rooms = read_listed(event, "rooms");
	gboolean is_known = FALSE;

	g_variant_dict_lookup(event, "person", "&s", &person);
	g_variant_dict_lookup(event, "is-known", "b", &is_known);
	session->cannot_share_rooms = !is_known;
	g_hash_table_replace(session->known_shared_rooms, g_strdup(person), rooms);
	if (g_strcmp0(person, session->followed_person) == 0)
		replace_listed(session->shared_rooms, rooms);
}


static void apply_blocked(Session *session, GVariantDict *event) {
	g_autoptr(GPtrArray) people = read_listed(event, "people");

	replace_listed(session->blocked, people);
}


static void apply_devices(Session *session, GVariantDict *event) {
	g_autoptr(GPtrArray) devices = read_items(event, "devices", (ItemReader)crimson_device_new);

	replace_listed(session->devices, devices);
}


static void apply_account(Session *session, GVariantDict *event) {
	g_variant_dict_lookup(event, "has-page", "b", &session->has_account_page);
	g_variant_dict_lookup(event, "confirms-on-page", "b", &session->confirms_on_page);
	g_variant_dict_lookup(event, "can-change-password", "b", &session->can_change_password);
	g_variant_dict_lookup(event, "can-refuse-invites", "b", &session->can_refuse_invites);
	g_variant_dict_lookup(event, "takes-invites", "b", &session->takes_invites);
	report_change(session);
}


static const char *const PREVIEW_NAMES[] = {"on", "private", "off"};


static void apply_picture_rules(Session *session, GVariantDict *event) {
	const char *previews = "";

	g_variant_dict_lookup(event, "previews", "&s", &previews);
	for (guint index = 0; index < G_N_ELEMENTS(PREVIEW_NAMES); index++) {
		if (g_str_equal(previews, PREVIEW_NAMES[index]))
			session->picture_previews = (PicturePreviews)index;
	}
	g_variant_dict_lookup(event, "shows-invite-pictures", "b", &session->shows_invite_pictures);
	session->knows_picture_rules = TRUE;
	report_change(session);
}


static void apply_recent_emoji(Session *session, GVariantDict *event) {
	g_strfreev(session->recent_emoji);
	session->recent_emoji = read_texts(event, "emoji");
}


/* An answer to an earlier search, or to a page that came before, no longer counts */
static void apply_gifs(Session *session, GVariantDict *event) {
	const char *search = NULL;
	gint64 page = 0;

	if (!g_variant_dict_lookup(event, "text", "&s", &search) || g_strcmp0(search, session->gif_search) != 0
		|| !g_variant_dict_lookup(event, "page", "x", &page) || page != session->gif_pages + 1)
		return;
	g_autoptr(GPtrArray) gifs = read_items(event, "gifs", (ItemReader)crimson_sticker_new);
	session->is_finding_gifs = FALSE;
	g_variant_dict_lookup(event, "is-lost", "b", &session->are_gifs_lost);
	g_variant_dict_lookup(event, "has-more", "b", &session->has_more_gifs);
	if (!session->are_gifs_lost)
		session->gif_pages = page;
	g_list_store_splice(session->gifs, g_list_model_get_n_items(G_LIST_MODEL(session->gifs)), 0, gifs->pdata, gifs->len);
	/* A store keeps quiet when nothing was added, and those who wait have to hear that the answer is there */
	if (gifs->len == 0)
		g_list_model_items_changed(G_LIST_MODEL(session->gifs), 0, 0, 0);
}


static void apply_stickers(Session *session, GVariantDict *event) {
	g_autoptr(GPtrArray) stickers = read_items(event, "stickers", (ItemReader)crimson_sticker_new);

	replace_listed(session->stickers, stickers);
}


static void apply_packs(Session *session, GVariantDict *event) {
	if (!is_open_room(session, event))
		return;
	g_hash_table_insert(session->known_packs, g_strdup(session->open_room_id),
		read_items(event, "packs", (ItemReader)crimson_pack_new));
}


static void apply_reactors(Session *session, GVariantDict *event) {
	g_autofree char *event_id = read_text(event, "event-id");

	if (g_strcmp0(event_id, session->reactors_of) != 0)
		return;
	g_autoptr(GPtrArray) people = read_listed(event, "people");

	replace_listed(session->reactors, people);
}


static void apply_account_page(Session *session, GVariantDict *event) {
	const char *uri = NULL;

	if (g_variant_dict_lookup(event, "uri", "&s", &uri) && session->events->open_page)
		session->events->open_page(session, uri, session->data);
}


static void apply_verification(Session *session, GVariantDict *event) {
	g_clear_pointer(&session->verification, g_variant_unref);
	session->verification = g_variant_ref_sink(g_variant_dict_end(event));
	if (session->events->verification_changed)
		session->events->verification_changed(session, session->data);
}


static void apply_readers(Session *session, GVariantDict *event) {
	g_autofree char *event_id = read_text(event, "event-id");

	if (g_strcmp0(event_id, session->readers_of) != 0)
		return;
	g_autoptr(GPtrArray) people = read_listed(event, "people");
	session->readers_count = (guint)read_number(event, "count");
	session->is_finding_readers = FALSE;
	replace_listed(session->readers, people);
}


static void free_seen_by(gpointer data) {
	SeenBy *seen = data;

	g_ptr_array_unref(seen->people);
	g_free(seen);
}


static void apply_seen_rows(Session *session, GVariantDict *event) {
	g_autoptr(GVariant) rows = g_variant_dict_lookup_value(event, "rows", G_VARIANT_TYPE("av"));
	gsize count = rows ? g_variant_n_children(rows) : 0;
	gboolean is_first = !session->knows_readers;

	if (!is_open_room(session, event))
		return;
	session->knows_readers = TRUE;
	g_free(session->newest_row);
	session->newest_row = read_text(event, "newest");
	g_hash_table_remove_all(session->seen_rows);
	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(rows, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		g_auto(GVariantDict) row = G_VARIANT_DICT_INIT(fields);
		SeenBy *seen = g_new(SeenBy, 1);
		*seen = (SeenBy){read_listed(&row, "people"), (guint)read_number(&row, "count")};
		g_hash_table_insert(session->seen_rows, read_text(&row, "id"), seen);
	}
	if (session->events->readers_moved)
		session->events->readers_moved(session, is_first, session->data);
}


static void apply_mentionable(Session *session, GVariantDict *event) {
	const char *text = NULL;

	if (!g_variant_dict_lookup(event, "text", "&s", &text))
		return;
	g_autoptr(GPtrArray) people = read_listed(event, "people");
	g_free(session->mention_text);
	session->mention_text = g_strdup(text);
	replace_listed(session->mentionable, people);
}


static void apply_message_preview(Session *session, GVariantDict *event) {
	replace_text(&session->previewed_text, event, "written");
	g_autoptr(GVariant) fields = g_variant_ref_sink(g_variant_dict_end(event));
	g_autoptr(CrimsonMessage) message = crimson_message_new(fields);

	g_list_store_splice(session->message_preview, 0, g_list_model_get_n_items(G_LIST_MODEL(session->message_preview)),
		(gpointer *)&message, 1);
}


static void apply_invitees(Session *session, GVariantDict *event) {
	const char *text = NULL;

	if (!is_info_room(session, event) || !g_variant_dict_lookup(event, "text", "&s", &text)
		|| g_strcmp0(text, session->invitee_text) != 0)
		return;
	session->is_finding_invitees = FALSE;
	g_autoptr(GPtrArray) people = read_listed(event, "people");
	replace_listed(session->invitees, people);
}


/* The person's row shows how their invite went, while the other rows stay as they are */
static void refresh_invitee(Session *session, const char *person) {
	GListModel *people = G_LIST_MODEL(session->invitees);
	guint count = g_list_model_get_n_items(people);

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonRoom) invitee = g_list_model_get_item(people, index);
		if (g_str_equal(invitee->id, person))
			g_list_model_items_changed(people, index, 1, 1);
	}
}


static void apply_invite_answered(Session *session, GVariantDict *event) {
	const char *person = NULL;
	gboolean failed = FALSE;

	if (!is_info_room(session, event) || !g_variant_dict_lookup(event, "person", "&s", &person))
		return;
	g_variant_dict_lookup(event, "failed", "b", &failed);
	if (failed)
		g_hash_table_remove(session->invites, person);
	else
		g_hash_table_replace(session->invites, g_strdup(person), GINT_TO_POINTER(INVITE_SENT));
	refresh_invitee(session, person);
}


static void apply_chat_found(Session *session, GVariantDict *event) {
	FoundChat found = {.request = ""};
	g_autoptr(GPtrArray) rooms = read_listed(event, "found");

	g_variant_dict_lookup(event, "request", "&s", &found.request);
	g_variant_dict_lookup(event, "room", "&s", &found.room_id);
	g_variant_dict_lookup(event, "is-space", "b", &found.is_space);
	g_variant_dict_lookup(event, "message", "&s", &found.reason);
	found.room = rooms->len > 0 ? g_ptr_array_index(rooms, 0) : NULL;
	if (session->events->chat_found)
		session->events->chat_found(session, &found, session->data);
}


static void apply_room_created(Session *session, GVariantDict *event) {
	const char *room = "", *space = "", *message = NULL;
	gboolean is_space = FALSE;

	g_variant_dict_lookup(event, "room", "&s", &room);
	g_variant_dict_lookup(event, "space", "&s", &space);
	g_variant_dict_lookup(event, "is-space", "b", &is_space);
	g_variant_dict_lookup(event, "message", "&s", &message);
	if (session->events->room_created)
		session->events->room_created(session, room[0] ? room : NULL, space[0] ? space : NULL, is_space,
			room[0] ? NULL : message, session->data);
}


static const char *const MODE_NAMES[] = {"usual", "all", "mentions", "off"};


static void free_chat_notifications(gpointer data) {
	ChatNotifications *chat = data;
	g_free(chat->id);
	g_free(chat->name);
	g_free(chat);
}


static void read_chat_notifications(NotificationRules *rules, GVariant *variant) {
	g_auto(GVariantDict) fields = G_VARIANT_DICT_INIT(variant);
	const char *id = "", *name = "", *mode = "";
	ChatNotifications *chat = g_new0(ChatNotifications, 1);

	g_variant_dict_lookup(&fields, "id", "&s", &id);
	g_variant_dict_lookup(&fields, "name", "&s", &name);
	g_variant_dict_lookup(&fields, "mode", "&s", &mode);
	chat->id = g_strdup(id);
	chat->name = g_strdup(name);
	for (guint index = 0; index < G_N_ELEMENTS(MODE_NAMES); index++)
		if (g_str_equal(MODE_NAMES[index], mode))
			chat->mode = (NotificationMode)index;
	g_hash_table_replace(rules->chats, chat->id, chat);
}


static void apply_notification_rules(Session *session, GVariantDict *event) {
	NotificationRules *rules = &session->notifications;
	g_autoptr(GVariant) chats = g_variant_dict_lookup_value(event, "rooms", G_VARIANT_TYPE("av"));
	gsize count = chats ? g_variant_n_children(chats) : 0;

	g_variant_dict_lookup(event, "direct", "b", &rules->direct);
	g_variant_dict_lookup(event, "groups", "b", &rules->groups);
	g_variant_dict_lookup(event, "own-mentions", "b", &rules->own_mentions);
	g_variant_dict_lookup(event, "everyone-mentions", "b", &rules->everyone_mentions);
	g_variant_dict_lookup(event, "invites", "b", &rules->invites);
	g_strfreev(rules->keywords);
	rules->keywords = read_texts(event, "keywords");
	g_hash_table_remove_all(rules->chats);
	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(chats, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		read_chat_notifications(rules, fields);
	}
	report_change(session);
	if (session->events->notifications_changed)
		session->events->notifications_changed(session, session->data);
}


static void apply_typing(Session *session, GVariantDict *event) {
	const char *room = NULL;
	g_autoptr(GPtrArray) people = read_listed(event, "people");

	if (!g_variant_dict_lookup(event, "room", "&s", &room))
		return;
	if (people->len > 0)
		g_hash_table_replace(session->typing, g_strdup(room), g_steal_pointer(&people));
	else
		g_hash_table_remove(session->typing, room);
	report_change(session);
}


CrimsonStatus *get_status(Session *session, const char *user_id) {
	CrimsonStatus *status = g_hash_table_lookup(session->statuses, user_id);

	if (!status) {
		status = crimson_status_new();
		g_hash_table_insert(session->statuses, g_strdup(user_id), status);
	}
	return status;
}


static void apply_statuses(Session *session, GVariantDict *event) {
	g_autoptr(GVariant) people = g_variant_dict_lookup_value(event, "people", G_VARIANT_TYPE("av"));
	gsize count = people ? g_variant_n_children(people) : 0;

	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(people, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		g_auto(GVariantDict) person = G_VARIANT_DICT_INIT(fields);
		g_autofree char *id = read_text(&person, "id");
		change_status(get_status(session, id), read_flag(&person, "is-active"), read_flag(&person, "is-online"),
			read_number(&person, "seen"));
	}
}


static void apply_membership_failure(Session *session, GVariantDict *event) {
	const char *room = NULL, *reason = NULL;

	if (g_variant_dict_lookup(event, "room", "&s", &room) && g_variant_dict_lookup(event, "message", "&s", &reason)
		&& session->events->membership_failed)
		session->events->membership_failed(session, room, reason, session->data);
}


static void apply_profile(Session *session, GVariantDict *event) {
	const char *name = NULL, *avatar = "";

	if (!g_variant_dict_lookup(event, "name", "&s", &name))
		return;
	g_variant_dict_lookup(event, "avatar", "&s", &avatar);
	g_free(session->avatar);
	session->avatar = g_strdup(avatar);
	g_free(session->display_name);
	session->display_name = g_strdup(name);
	report_change(session);
}


static void apply_profile_refused(Session *session, GVariantDict *event) {
	session->is_profile_refused = TRUE;
	report_change(session);
	session->is_profile_refused = FALSE;
}


static void apply_rooms_loaded(Session *session, GVariantDict *event) {
	session->has_loaded_rooms = TRUE;
	report_change(session);
}


static void report_notice(Session *session, const char *text, const char *room_id) {
	if (session->events->notice)
		session->events->notice(session, text, room_id, session->data);
}


static void apply_notice(Session *session, GVariantDict *event) {
	const char *message = NULL, *sent_to = NULL;

	g_variant_dict_lookup(event, "sent-to", "&s", &sent_to);
	/* The row of a message that failed tells it already */
	if (g_variant_dict_lookup(event, "message", "&s", &message) && !is_shown_place(session, event))
		report_notice(session, message, sent_to);
}


static void apply_suspension(Session *session, GVariantDict *event) {
	g_variant_dict_lookup(event, "is-suspended", "b", &session->is_suspended);
	replace_text(&session->suspension_help, event, "help");
	report_change(session);
}


static void apply_upload_limit(Session *session, GVariantDict *event) {
	g_variant_dict_lookup(event, "bytes", "x", &session->upload_limit);
}


static void apply_recovery(Session *session, GVariantDict *event) {
	const char *state = NULL;

	if (!g_variant_dict_lookup(event, "state", "&s", &state))
		return;
	g_message("recovery: %s", state);
	session->needs_recovery = g_str_equal(state, "incomplete");
	session->is_unlocked = g_str_equal(state, "enabled");
	report_change(session);
}


static void report_recovery(Session *session, const char *reason) {
	if (session->events->recovery_finished)
		session->events->recovery_finished(session, reason, session->data);
}


static void apply_recovery_done(Session *session, GVariantDict *event) {
	report_recovery(session, NULL);
}


static void apply_recovery_failure(Session *session, GVariantDict *event) {
	const char *reason = NULL;

	if (g_variant_dict_lookup(event, "message", "&s", &reason))
		report_recovery(session, reason);
}


static void apply_own_devices(Session *session, GVariantDict *event) {
	g_variant_dict_lookup(event, "loses-history", "b", &session->sign_out_loses_history);
	g_variant_dict_lookup(event, "has-confirmer", "b", &session->has_confirmer);
}


static void apply_recovery_key(Session *session, GVariantDict *event) {
	const char *key = NULL;

	if (g_variant_dict_lookup(event, "key", "&s", &key) && session->events->recovery_key)
		session->events->recovery_key(session, key, session->data);
}


static void apply_sign_in_failure(Session *session, GVariantDict *event) {
	const char *reason = NULL;

	g_variant_dict_lookup(event, "message", "&s", &reason);
	session->state = SESSION_SIGNED_OUT;
	g_clear_pointer(&session->sign_in_page, g_free);
	report_change(session);
	if (session->events->sign_in_failed)
		session->events->sign_in_failed(session, reason ? reason : "", session->data);
}


static void apply_signed_out(Session *session, GVariantDict *event) {
	const char *reason = NULL;

	g_variant_dict_lookup(event, "message", "&s", &reason);
	set_problem(session, reason);
	report_change(session);
}


static void apply_error(Session *session, GVariantDict *event) {
	const char *reason = NULL;

	g_variant_dict_lookup(event, "message", "&s", &reason);
	session->state = SESSION_FAILED;
	set_problem(session, reason);
	report_change(session);
}


/* An answer about a server the user has changed since is dropped, since a newer one is on its way */
static void apply_server(Session *session, GVariantDict *event) {
	static const struct {
		const char *name;
		ServerKind kind;
	} KINDS[] = {
		{"web", SERVER_WEB},
		{"password", SERVER_PASSWORD},
		{"none", SERVER_UNUSABLE},
	};
	const char *server = NULL, *kind = NULL, *message = NULL;

	if (!g_variant_dict_lookup(event, "server", "&s", &server) || g_strcmp0(server, session->checked_server) != 0
		|| !g_variant_dict_lookup(event, "kind", "&s", &kind) || !g_variant_dict_lookup(event, "message", "&s", &message))
		return;
	session->server_kind = SERVER_UNUSABLE;
	for (guint index = 0; index < G_N_ELEMENTS(KINDS); index++)
		if (g_str_equal(KINDS[index].name, kind))
			session->server_kind = KINDS[index].kind;
	g_variant_dict_lookup(event, "can-create", "b", &session->can_create_account);
	g_free(session->server_problem);
	session->server_problem = g_strdup(message);
	report_change(session);
}


static void apply_open_page(Session *session, GVariantDict *event) {
	const char *uri = NULL;

	if (!g_variant_dict_lookup(event, "uri", "&s", &uri) || session->state != SESSION_SIGNING_IN)
		return;
	g_free(session->sign_in_page);
	session->sign_in_page = g_strdup(uri);
	report_change(session);
}


static void report_media(Session *session, GVariantDict *event, gboolean has_bytes) {
	const char *request = NULL;
	g_autoptr(GVariant) bytes = has_bytes ? g_variant_dict_lookup_value(event, "bytes", G_VARIANT_TYPE_BYTESTRING) : NULL;
	g_autoptr(GBytes) data = bytes ? g_variant_get_data_as_bytes(bytes) : NULL;

	if (g_variant_dict_lookup(event, "request", "&s", &request) && session->events->media_loaded)
		session->events->media_loaded(session, request, data, session->data);
}


static void apply_media(Session *session, GVariantDict *event) {
	report_media(session, event, TRUE);
}


static void apply_media_failure(Session *session, GVariantDict *event) {
	report_media(session, event, FALSE);
}


static void free_link_preview(gpointer data) {
	LinkPreview *preview = data;

	g_free(preview->title);
	g_free(preview->description);
	g_free(preview->picture);
	g_free(preview);
}


static void apply_link(Session *session, GVariantDict *event) {
	g_autofree char *link = read_text(event, "url");
	LinkPreview *preview = g_new(LinkPreview, 1);

	*preview = (LinkPreview){FALSE, read_flag(event, "is-lost"), read_text(event, "title"),
		read_text(event, "description"), read_text(event, "picture")};
	g_hash_table_replace(session->links, g_strdup(link), preview);
	if (session->events->link_loaded)
		session->events->link_loaded(session, link, session->data);
}


static void apply_log(Session *session, GVariantDict *event) {
	const char *message = NULL;

	if (g_variant_dict_lookup(event, "message", "&s", &message))
		g_message("engine: %s", message);
}


static const EventHandler HANDLERS[] = {
	{"state", apply_state},
	{"rooms", apply_rooms},
	{"directory", apply_directory},
	{"found-everywhere", apply_found_everywhere},
	{"search-done", apply_search_done},
	{"new-messages", apply_new_messages},
	{"part", apply_part},
	{"day-found", apply_day},
	{"newer", apply_newer},
	{"timeline", apply_timeline},
	{"upload", apply_upload},
	{"upload-limit", apply_upload_limit},
	{"file-left", apply_file_left},
	{"distrust", apply_distrust},
	{"words-returned", apply_words_returned},
	{"history", apply_history},
	{"draft", apply_draft},
	{"typing", apply_typing},
	{"statuses", apply_statuses},
	{"notice", apply_notice},
	{"suspension", apply_suspension},
	{"open-room", apply_open_room},
	{"rooms-loaded", apply_rooms_loaded},
	{"profile", apply_profile},
	{"profile-refused", apply_profile_refused},
	{"membership-failed", apply_membership_failure},
	{"chat-started", apply_chat_started},
	{"chat-lost", apply_chat_lost},
	{"message-blocked", apply_message_blocked},
	{"seen", apply_seen},
	{"room-created", apply_room_created},
	{"chat-found", apply_chat_found},
	{"mentionable", apply_mentionable},
	{"message-preview", apply_message_preview},
	{"readers", apply_readers},
	{"seen-rows", apply_seen_rows},
	{"person", apply_person},
	{"shared-rooms", apply_shared_rooms},
	{"devices", apply_devices},
	{"account", apply_account},
	{"picture-rules", apply_picture_rules},
	{"account-page", apply_account_page},
	{"reactors", apply_reactors},
	{"verification", apply_verification},
	{"blocked", apply_blocked},
	{"pinned", apply_pinned},
	{"rights", apply_rights},
	{"voice-offer", apply_voice_offer},
	{"call-state", apply_call_state},
	{"call-people", apply_call_people},
	{"call-talking", apply_call_talking},
	{"call-details", apply_call_details},
	{"call-show-failed", apply_show_failure},
	{"picture", apply_picture},
	{"call-ring", apply_call_ring},
	{"call-ring-over", apply_call_ring_over},
	{"targets", apply_targets},
	{"found-messages", apply_found_messages},
	{"message-link", apply_message_link},
	{"dictionary", apply_dictionary},
	{"members", apply_members},
	{"access", apply_access},
	{"space-chats", apply_space_chats},
	{"browsed", apply_browsed},
	{"deleted", apply_deleted},
	{"deletion-refused", apply_deletion_refused},
	{"listing", apply_listing},
	{"invitees", apply_invitees},
	{"invite-answered", apply_invite_answered},
	{"notification-rules", apply_notification_rules},
	{"notify", apply_notify},
	{"spaces", apply_spaces},
	{"space-shown", apply_space_shown},
	{"badges", apply_badges},
	{"space-rooms", apply_space_rooms},
	{"space-preview", apply_space_preview},
	{"preview-failed", apply_preview_failed},
	{"recovery", apply_recovery},
	{"recovery-done", apply_recovery_done},
	{"recovery-failed", apply_recovery_failure},
	{"recovery-key", apply_recovery_key},
	{"own-devices", apply_own_devices},
	{"media", apply_media},
	{"media-failed", apply_media_failure},
	{"link", apply_link},
	{"recent-emoji", apply_recent_emoji},
	{"stickers", apply_stickers},
	{"gifs", apply_gifs},
	{"packs", apply_packs},
	{"server", apply_server},
	{"open-page", apply_open_page},
	{"sign-in-failed", apply_sign_in_failure},
	{"signed-out", apply_signed_out},
	{"error", apply_error},
	{"log", apply_log},
};


static gboolean apply_event(gpointer data) {
	PendingEvent *pending = data;
	g_auto(GVariantDict) event = G_VARIANT_DICT_INIT(pending->event);
	const char *kind = NULL;

	if (!g_variant_dict_lookup(&event, "event", "&s", &kind))
		return G_SOURCE_REMOVE;
	for (guint index = 0; index < G_N_ELEMENTS(HANDLERS); index++)
		if (g_str_equal(HANDLERS[index].kind, kind))
			HANDLERS[index].apply(pending->session, &event);
	return G_SOURCE_REMOVE;
}


static void free_pending_event(gpointer data) {
	PendingEvent *pending = data;
	g_variant_unref(pending->event);
	g_free(pending);
}


/* Runs on an engine thread, and idle sources of one priority run in the order they were added, so events keep
 * their order */
static void receive_event(GVariant *event, void *data) {
	PendingEvent *pending = g_new(PendingEvent, 1);
	pending->session = data;
	pending->event = g_variant_ref(event);
	g_idle_add_full(G_PRIORITY_DEFAULT, apply_event, pending, free_pending_event);
}


static void send_command(Session *session, const char *command) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <%s>}", command));
}


gboolean is_signed_in(const Session *session) {
	return session->state != SESSION_STARTING && session->state != SESSION_SIGNED_OUT
		&& session->state != SESSION_SIGNING_IN;
}


Session *create_session(const SessionEvents *events, gpointer data) {
	Session *session = g_new0(Session, 1);
	g_autofree char *folder = get_data_file_path("account");

	session->state = SESSION_STARTING;
	session->user_id = g_strdup("");
	session->avatar = g_strdup("");
	session->display_name = g_strdup("");
	session->rooms = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->open_rooms = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->people = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->yourself = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->spaces = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->space_badges = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	session->space_rooms = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->known_shared_rooms = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
		(GDestroyNotify)g_ptr_array_unref);
	session->known_space_rooms = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
		(GDestroyNotify)g_ptr_array_unref);
	session->space_preview = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->known_previews = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
		(GDestroyNotify)g_ptr_array_unref);
	session->member_lists = g_ptr_array_new();
	session->mentionable = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->message_preview = g_list_store_new(CRIMSON_TYPE_MESSAGE);
	session->found = g_list_store_new(CRIMSON_TYPE_MESSAGE);
	session->browsed = g_list_store_new(CRIMSON_TYPE_MESSAGE);
	session->found_messages = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->targets = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->readers = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->reactors = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->info_rooms = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->space_chats = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->pinned = g_list_store_new(CRIMSON_TYPE_MESSAGE);
	session->person = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->shared_rooms = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->devices = g_list_store_new(CRIMSON_TYPE_DEVICE);
	session->blocked = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->invitees = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->invites = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	session->directory = g_list_store_new(CRIMSON_TYPE_ROOM);
	session->rooms_text = g_strdup("");
	session->rooms_space_id = g_strdup("");
	session->messages = g_list_store_new(CRIMSON_TYPE_MESSAGE);
	session->stickers = g_list_store_new(CRIMSON_TYPE_STICKER);
	session->gifs = g_list_store_new(CRIMSON_TYPE_STICKER);
	session->known_packs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
	session->typing = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
	session->links = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_link_preview);
	session->roles = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	session->seen_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_seen_by);
	session->statuses = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
	session->notifications.chats = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, free_chat_notifications);
	session->notifications.keywords = g_new0(char *, 1);
	set_up_call(&session->call);
	session->events = events;
	session->data = data;
	make_private_folder(folder);
	session->engine = engine_new(folder, receive_event, session);
	if (!session->engine)
		g_error("the Matrix engine could not start");
	show_chosen_changes(session);
	preview_chosen_links(session);
	apply_voice_choices(session);
	return session;
}


void sign_in(Session *session, const char *server, const char *user, const char *password) {
	set_problem(session, NULL);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'sign-in'>, 'server': <%s>, 'user': <%s>, "
		"'password': <%s>}", server, user, password));
}


void check_server(Session *session, const char *server) {
	g_free(session->checked_server);
	session->checked_server = g_strdup(server);
	session->server_kind = SERVER_CHECKING;
	session->can_create_account = FALSE;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'check-server'>, 'server': <%s>}", server));
}


void sign_in_on_web(Session *session, const char *server, gboolean create_account) {
	set_problem(session, NULL);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'sign-in-on-web'>, 'server': <%s>, "
		"'create': <%b>}", server, create_account));
}


void cancel_sign_in(Session *session) {
	send_command(session, "cancel-sign-in");
}


void send_pending_draft(Session *session) {
	g_clear_handle_id(&session->draft_timer, g_source_remove);
	if (session->pending_draft)
		engine_send(session->engine, session->pending_draft);
	g_clear_pointer(&session->pending_draft, g_variant_unref);
}


static gboolean send_draft_soon(gpointer data) {
	Session *session = data;

	session->draft_timer = 0;
	send_pending_draft(session);
	return G_SOURCE_REMOVE;
}


static const char *read_id(const char *id) {
	return id ? id : "";
}


const GPtrArray *get_packs(const Session *session, const char *room_id) {
	static GPtrArray none;
	const char *chat = room_id ? room_id : session->open_room_id;
	const GPtrArray *packs = chat ? g_hash_table_lookup(session->known_packs, chat) : NULL;

	return packs ? packs : &none;
}


ChatAddress get_open_address(const Session *session) {
	return (ChatAddress){session->open_room_id, session->open_thread_id};
}


/* Takes the reference of nobody, as every new variant */
static GVariant *write_draft(ChatAddress address, const char *slot, const Draft *draft) {
	return g_variant_new_parsed("{'command': <'save-draft'>, 'room': <%s>, 'thread': <%s>, 'slot': <%s>, 'text': <%s>, "
		"'target': <%s>, 'is-edit': <%b>}", address.room_id, read_id(address.thread_id), slot, draft->text,
		draft->target ? draft->target->event_id : "", draft->is_edit);
}


static gboolean is_same_draft(GVariant *first, GVariant *second) {
	static const char *NAMES[] = {"room", "thread", "slot"};
	gboolean is_same = TRUE;

	for (guint index = 0; index < G_N_ELEMENTS(NAMES); index++) {
		const char *of_first = "", *of_second = "";
		g_variant_lookup(first, NAMES[index], "&s", &of_first);
		g_variant_lookup(second, NAMES[index], "&s", &of_second);
		is_same &= g_str_equal(of_first, of_second);
	}
	return is_same;
}


/* Typing sends few drafts, since only the last one of a pause goes out */
static void keep_soon(Session *session, GVariant *draft) {
	const guint DRAFT_DELAY_MS = 500;

	g_variant_ref_sink(draft);
	if (session->pending_draft && !is_same_draft(session->pending_draft, draft))
		send_pending_draft(session);
	g_clear_pointer(&session->pending_draft, g_variant_unref);
	session->pending_draft = draft;
	g_clear_handle_id(&session->draft_timer, g_source_remove);
	session->draft_timer = g_timeout_add(DRAFT_DELAY_MS, send_draft_soon, session);
}


void keep_draft(Session *session, const Draft *draft) {
	if (session->open_room_id)
		keep_soon(session, write_draft(get_open_address(session), "box", draft));
}


void keep_window_draft(Session *session, ChatAddress address, const Draft *draft) {
	keep_soon(session, write_draft(address, "window", draft));
}


void leave_window(Session *session, ChatAddress address) {
	send_pending_draft(session);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'leave-window'>, 'room': <%s>, 'thread': <%s>}",
		address.room_id, read_id(address.thread_id)));
}


void keep_aside(Session *session, const Draft *draft) {
	/* The message left the one place for the other, so where it went is kept first, and a crash loses nothing */
	if (!draft->text[0] && !draft->target)
		send_pending_draft(session);
	if (session->open_room_id)
		engine_send(session->engine, write_draft(get_open_address(session), "aside", draft));
	send_pending_draft(session);
}


/* What the chat shows and allows starts anew */
static void replace_open_chat(Session *session, const char *room_id, const char *thread_id, CrimsonRoom *previewed) {
	/* Before the chat opens, so a chat opened again finds the draft it was left with */
	send_pending_draft(session);
	/* The others in the chat left behind would see the user write for a few seconds more */
	set_typing(session, session->open_room_id, FALSE);
	g_free(session->open_room_id);
	session->open_room_id = g_strdup(room_id);
	g_free(session->open_thread_id);
	session->open_thread_id = g_strdup(thread_id);
	g_set_object(&session->previewed_room, previewed);
	session->is_apart = session->has_draft = FALSE;
	session->open_count = ++session->last_open;
	g_list_store_remove_all(session->pinned);
	session->can_pin = session->can_delete = FALSE;
	session->can_talk = session->can_all_talk = session->can_let_talk = FALSE;
	g_hash_table_remove_all(session->roles);
	/* Most chats let everyone write, and the engine tells at once where this one does not */
	session->can_write = !previewed;
	g_clear_pointer(&session->new_chat, g_free);
	session->is_open_encrypted = FALSE;
	g_clear_pointer(&session->changed_id, g_free);
	g_clear_pointer(&session->changed_name, g_free);
	clear_rows(session);
}


void open_room(Session *session, const char *room_id, const char *thread_id) {
	thread_id = room_id ? thread_id : NULL;
	if (g_strcmp0(session->open_room_id, room_id) == 0 && g_strcmp0(session->open_thread_id, thread_id) == 0
		&& !session->previewed_room)
		return;
	replace_open_chat(session, room_id, thread_id, NULL);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'open-room'>, 'room': <%s>, 'thread': <%s>, "
		"'open': <%x>}", room_id ? room_id : "", thread_id ? thread_id : "", session->open_count));
}


void open_preview(Session *session, CrimsonRoom *room) {
	replace_open_chat(session, room->id, NULL, room);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'open-preview'>, 'room': <%s>, 'open': <%x>}",
		room->id, session->open_count));
}


void load_older_messages(Session *session) {
	if (!session->open_room_id || session->is_loading_older || session->has_all_history)
		return;
	session->is_loading_older = TRUE;
	send_command(session, "load-older");
}


void load_newer_messages(Session *session) {
	if (!session->is_apart || session->is_loading_newer || session->has_all_newer)
		return;
	session->is_loading_newer = TRUE;
	send_command(session, "load-newer");
}


void show_part(Session *session, const char *event_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'show-part'>, 'event-id': <%s>, 'open': <%x>}",
		event_id ? event_id : "", ++session->last_open));
}


void find_day(Session *session, gint64 time) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'find-day'>, 'time': <%x>, 'open': <%x>}", time,
		++session->last_open));
}


void stop_showing_part(Session *session) {
	/* An answer that is already on its way is to an older number */
	session->last_open++;
	send_command(session, "stop-part");
}


void send_text(Session *session, ChatAddress address, const char *text, const char *reply_to) {
	if (address.room_id)
		engine_send(session->engine, g_variant_new_parsed("{'command': <'send-text'>, 'room': <%s>, 'thread': <%s>, "
			"'text': <%s>, 'reply-to': <%s>}", address.room_id, read_id(address.thread_id), text, read_id(reply_to)));
}


gboolean must_confirm_device(const Session *session) {
	return session->is_open_encrypted && session->must_confirm;
}


gboolean has_changed_person(const Session *session) {
	return session->changed_id && session->changed_id[0];
}


gboolean may_write(const Session *session) {
	return session->can_write && !session->new_chat && !must_confirm_device(session) && !has_changed_person(session);
}


gboolean is_chat_open(Session *session, const char *room_id, const char *thread_id) {
	return g_strcmp0(room_id, session->open_room_id) == 0 && g_strcmp0(thread_id, session->open_thread_id) == 0;
}


/* A message is named by its event ID, which it only has once the server has it */
static gboolean can_change(Session *session, const char *event_id) {
	return session->open_room_id && *event_id;
}


void toggle_reaction(Session *session, const char *event_id, const char *key) {
	if (can_change(session, event_id))
		engine_send(session->engine, g_variant_new_parsed("{'command': <'toggle-reaction'>, 'event-id': <%s>, "
			"'key': <%s>}", event_id, key));
}


void edit_message(Session *session, ChatAddress address, const char *event_id, const char *text) {
	if (address.room_id && event_id && event_id[0])
		engine_send(session->engine, g_variant_new_parsed("{'command': <'edit'>, 'room': <%s>, 'thread': <%s>, "
			"'event-id': <%s>, 'text': <%s>}", address.room_id, read_id(address.thread_id), event_id, text));
}


void delete_messages(Session *session, const char *room_id, const char *const *event_ids, const char *reason) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'redact'>, 'room': <%s>, 'event-ids': <%@as>,"
		"'reason': <%s>}", room_id, g_variant_new_strv(event_ids, -1), reason));
}


void recover_history(Session *session, const char *key) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'recover'>, 'key': <%s>}", key));
}


void request_recovery_key(Session *session) {
	send_command(session, "show-recovery-key");
}


void make_recovery_key(Session *session) {
	send_command(session, "make-recovery-key");
}


void start_recovery_over(Session *session, const char *password) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'start-over'>, 'password': <%s>}", password));
}


void call_off_recovery_start(Session *session) {
	send_command(session, "call-off-start-over");
}


void load_media(Session *session, const char *request) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'load-media'>, 'request': <%s>}", request));
}


void save_media(Session *session, const char *request, const char *path) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'save-media'>, 'request': <%s>, 'path': <%s>}",
		request, path));
}


void download_media(Session *session, const char *request, const char *folder, const char *name) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'download-media'>, 'request': <%s>, 'folder': <%s>, "
		"'name': <%s>}", request, folder, name));
}


static GVariant *describe_preview(const OutgoingFile *file) {
	gsize size;
	const guchar *data = g_bytes_get_data(file->preview, &size);
	g_autofree char *text = g_base64_encode(data, size);

	return g_variant_new_parsed("{'data': <%s>, 'mime': <%s>, 'width': <%u>, 'height': <%u>}", text, file->preview_mime,
		(guint32)file->preview_width, (guint32)file->preview_height);
}


static GVariant *describe_file(const OutgoingFile *file, gint64 most_bytes) {
	g_auto(GVariantDict) fields = G_VARIANT_DICT_INIT(NULL);

	g_variant_dict_insert(&fields, "path", "s", file->path);
	g_variant_dict_insert(&fields, "mime", "s", file->mime);
	g_variant_dict_insert(&fields, "width", "u", (guint32)MAX(file->width, 0));
	g_variant_dict_insert(&fields, "height", "u", (guint32)MAX(file->height, 0));
	g_variant_dict_insert(&fields, "duration", "t", (guint64)MAX(file->duration, 0));
	g_variant_dict_insert(&fields, "is-original", "b", file->is_original);
	g_variant_dict_insert(&fields, "most-bytes", "t", (guint64)MAX(most_bytes, 0));
	if (file->waveform)
		g_variant_dict_insert_value(&fields, "waveform", file->waveform);
	if (file->preview)
		g_variant_dict_insert_value(&fields, "preview", describe_preview(file));
	return g_variant_dict_end(&fields);
}


gint64 send_files(Session *session, const OutgoingFiles *files) {
	gint64 first = session->next_file;
	g_auto(GVariantBuilder) numbers = G_VARIANT_BUILDER_INIT(G_VARIANT_TYPE("ax"));

	session->next_file += files->count;
	for (gint64 number = first; number < session->next_file; number++)
		g_variant_builder_add(&numbers, "x", number);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'send-files'>, 'room': <%s>, 'thread': <%s>, "
		"'reply-to': <%s>, 'words': <%s>, 'files': <%@ax>}", files->room, files->thread ? files->thread : "",
		files->reply_to ? files->reply_to : "", files->words ? files->words : "", g_variant_builder_end(&numbers)));
	return first;
}


void give_file(Session *session, gint64 number, const OutgoingFile *file) {
	g_auto(GVariantDict) command = G_VARIANT_DICT_INIT(NULL);

	g_variant_dict_insert(&command, "command", "s", "give-file");
	g_variant_dict_insert(&command, "number", "x", number);
	if (file)
		g_variant_dict_insert_value(&command, "file", describe_file(file, session->upload_limit));
	engine_send(session->engine, g_variant_dict_end(&command));
}


void share_presence(Session *session) {
	const char *presence = !get_preferences()->shows_online ? "offline" : session->is_here ? "online" : "unavailable";

	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-presence'>, 'presence': <%s>}", presence));
}


void set_typing(Session *session, const char *room_id, gboolean is_typing) {
	if (room_id && get_preferences()->sends_typing)
		engine_send(session->engine, g_variant_new_parsed("{'command': <'typing'>, 'room': <%s>, 'is-typing': <%b>}",
			room_id, is_typing));
}


void mark_read(Session *session) {
	if (session->open_room_id)
		engine_send(session->engine, g_variant_new_parsed("{'command': <'mark-read'>, 'is-private': <%b>}",
			!get_preferences()->sends_receipts));
}


void move_new_line(Session *session) {
	if (session->open_room_id)
		engine_send(session->engine, g_variant_new_parsed("{'command': <'move-new-line'>}"));
}


void filter_rooms(Session *session, const char *text) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'filter-rooms'>, 'text': <%s>, "
		"'is-searching': <%b>}", text ? text : "", text != NULL));
}


static gboolean is_same_name(const char *first, const char *second) {
	g_autofree char *first_folded = g_utf8_casefold(first, -1), *second_folded = g_utf8_casefold(second, -1);

	return g_str_equal(first_folded, second_folded);
}


/* The user goes by their name, their ID with or without its server, and the link to them */
static gboolean names_yourself(Session *session, const char *text) {
	g_autofree char *typed = g_strstrip(g_strdup(text)), *linked = read_person_link(typed);
	const char *id = linked ? linked : typed, *own_id = session->user_id + strlen("@");
	g_autofree char *username = g_strndup(own_id, strcspn(own_id, ":"));

	if (is_same_name(id, session->display_name))
		return TRUE;
	id += g_str_has_prefix(id, "@");
	return is_same_name(id, own_id) || is_same_name(id, username);
}


static void find_yourself(Session *session, const char *text) {
	g_list_store_remove_all(session->yourself);
	if (!text || !names_yourself(session, text))
		return;
	const char *name = session->display_name[0] ? session->display_name : session->user_id;
	g_autoptr(CrimsonRoom) person = crimson_person_new(session->user_id, name, session->avatar);
	g_list_store_append(session->yourself, person);
}


void search_directory(Session *session, const char *text) {
	g_free(session->search_text);
	session->search_text = g_strdup(text);
	session->is_searching_directory = text != NULL;
	/* What the last text found leaves at once, so nothing on screen changes under the user once the answer comes */
	g_list_store_remove_all(session->people);
	find_yourself(session, text);
	g_list_store_remove_all(session->directory);
	g_list_store_remove_all(session->found_messages);
	if (text)
		engine_send(session->engine, g_variant_new_parsed("{'command': <'search-directory'>, 'text': <%s>, "
			"'is-everywhere': <%b>}", text, get_preferences()->searches_everywhere));
}


void join_room(Session *session, CrimsonRoom *room) {
	const char *const *via = (const char *const *)room->via;

	engine_send(session->engine, g_variant_new_parsed("{'command': <'join-room'>, 'room': <%s>, 'via': <%^as>}",
		room->id, via));
}


void ask_to_join(Session *session, CrimsonRoom *room) {
	const char *const *via = (const char *const *)room->via;

	engine_send(session->engine, g_variant_new_parsed("{'command': <'ask-to-join'>, 'room': <%s>, 'via': <%^as>}",
		room->id, via));
}


static void start_browsing(Session *session, const char *room_id, const char *collection) {
	session->browse_count++;
	g_set_str(&session->browsed_room_id, room_id);
	g_set_str(&session->browsed_collection, collection);
	session->has_all_browsed = FALSE;
	g_list_store_remove_all(session->browsed);
}


void browse_chat(Session *session, const char *room_id, const char *collection) {
	start_browsing(session, room_id, collection);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'browse'>, 'room': <%s>, 'collection': <%s>, "
		"'open': <%x>}", room_id, collection, session->browse_count));
}


void browse_edits(Session *session, const char *event_id) {
	start_browsing(session, session->open_room_id, "edits");
	engine_send(session->engine, g_variant_new_parsed("{'command': <'browse-edits'>, 'room': <%s>, 'event-id': <%s>, "
		"'open': <%x>}", session->open_room_id, event_id, session->browse_count));
}


void browse_more(Session *session) {
	send_command(session, "browse-more");
}


void find_space_chats(Session *session, const char *space_id, const char *text) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'find-space-chats'>, 'space': <%s>, 'text': <%s>}",
		space_id, text));
}


void set_in_space(Session *session, const char *space_id, const char *room_id, gboolean is_inside, const char *text) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-in-space'>, 'space': <%s>, 'room': <%s>, "
		"'is-inside': <%b>, 'text': <%s>}", space_id, room_id, is_inside, text));
}


void set_entry(Session *session, const char *room_id, const char *entry) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-entry'>, 'room': <%s>, 'entry': <%s>}",
		room_id, entry));
}


void set_history(Session *session, const char *room_id, const char *history) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-history'>, 'room': <%s>, 'history': <%s>}",
		room_id, history));
}


void set_address(Session *session, const char *room_id, const char *name) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-address'>, 'room': <%s>, 'name': <%s>}",
		room_id, name));
}


void set_listed(Session *session, const char *room_id, gboolean is_listed) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-listed'>, 'room': <%s>, 'is-listed': <%b>}",
		room_id, is_listed));
}


static const char *name_role(Role role) {
	static const char *const ROLES[] = {[ROLE_MEMBER] = "member", [ROLE_MODERATOR] = "moderator", [ROLE_ADMIN] = "admin"};

	return ROLES[role];
}


void set_right(Session *session, const char *room_id, const char *right, Role role) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-right'>, 'room': <%s>, 'right': <%s>, "
		"'role': <%s>}", room_id, right, name_role(role)));
}


void encrypt_room(Session *session, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'encrypt'>, 'room': <%s>}", room_id));
}


void upgrade_room(Session *session, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'upgrade'>, 'room': <%s>}", room_id));
}


void show_space(Session *session, const char *space_id) {
	pick_shown_space(session, space_id);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'show-space'>, 'space': <%s>}",
		space_id ? space_id : ""));
}


void move_space(Session *session, const char *space_id, const char *const *order) {
	g_autoptr(GPtrArray) spaces = g_ptr_array_new_with_free_func(g_object_unref);

	for (guint index = 0; order[index]; index++) {
		CrimsonRoom *space = find_room(G_LIST_MODEL(session->spaces), order[index]);
		if (space)
			g_ptr_array_add(spaces, space);
	}
	/* The rail shows the new order at once, while the server takes its time */
	replace_listed(session->spaces, spaces);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'move-space'>, 'space': <%s>, 'order': <%^as>}",
		space_id, order));
}


void preview_space(Session *session, const char *space_id) {
	g_autoptr(GPtrArray) nothing = g_ptr_array_new();
	GPtrArray *known = space_id ? g_hash_table_lookup(session->known_previews, space_id) : NULL;

	if (!g_set_str(&session->previewed_space_id, space_id))
		return;
	session->is_previewing = space_id && !known;
	session->is_preview_cut_short = FALSE;
	replace_listed(session->space_preview, known ? known : nothing);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'preview-space'>, 'space': <%s>}",
		space_id ? space_id : ""));
}


void reveal_room(Session *session, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'reveal-room'>, 'room': <%s>}", room_id));
}


void start_chat(Session *session, const char *person) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'start-chat'>, 'person': <%s>}", person));
}


void open_link(Session *session, const char *link) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'open-link'>, 'link': <%s>}", link));
}


void open_saved_messages(Session *session) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'open-saved-messages'>}"));
}


void leave_room(Session *session, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'leave-room'>, 'room': <%s>}", room_id));
}


void report_invite(Session *session, const char *room_id, const char *reason) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'report-invite'>, 'room': <%s>, 'reason': <%s>}",
		room_id, reason));
}


void sign_out(Session *session) {
	send_command(session, "sign-out");
}


void stop_session(Session *session) {
	send_pending_draft(session);
	engine_free(session->engine);
	session->engine = NULL;
}


void make_room(Session *session, const char *name, gboolean is_space, const char *space_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'create-room'>, 'name': <%s>, 'is-space': <%b>, "
		"'space': <%s>}", name, is_space, space_id ? space_id : ""));
}


static void forget_access(ChatAccess *access) {
	g_free(access->entry);
	g_free(access->history);
	g_free(access->space);
	g_free(access->address);
	g_free(access->server);
	g_strfreev(access->entries);
	g_strfreev(access->histories);
	g_clear_pointer(&access->rights, g_variant_unref);
	*access = (ChatAccess){0};
}


static void clear_browsed(Session *session) {
	session->browse_count++;
	g_clear_pointer(&session->browsed_room_id, g_free);
	g_clear_pointer(&session->browsed_collection, g_free);
	g_list_store_remove_all(session->browsed);
}


void follow_info(Session *session, const char *room_id) {
	if (g_strcmp0(session->info_room_id, room_id) == 0)
		return;
	g_set_str(&session->info_room_id, room_id);
	clear_browsed(session);
	g_list_store_remove_all(session->invitees);
	g_list_store_remove_all(session->space_chats);
	session->is_listing_info = room_id && (!g_hash_table_contains(session->known_space_rooms, room_id)
		|| (session->is_listing_space && g_strcmp0(room_id, session->shown_space_id) == 0));
	list_info_rooms(session);
	g_hash_table_remove_all(session->invites);
	forget_access(&session->access);
	if (room_id)
		engine_send(session->engine, g_variant_new_parsed("{'command': <'follow-access'>, 'room': <%s>}", room_id));
	else
		send_command(session, "forget-info");
}


void forget_browsed(Session *session) {
	clear_browsed(session);
	send_command(session, "forget-browsed");
}


void vote(Session *session, const char *event_id, const char *answer) {
	if (can_change(session, event_id))
		engine_send(session->engine, g_variant_new_parsed("{'command': <'vote'>, 'event-id': <%s>, 'answer': <%s>}",
			event_id, answer));
}


void send_poll(Session *session, const NewPoll *poll) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'create-poll'>, 'room': <%s>, 'thread': <%s>, "
		"'question': <%s>, 'answers': <%^as>, 'allows-several': <%b>, 'hides-votes': <%b>}", poll->room_id,
		poll->thread_id ? poll->thread_id : "", poll->question, poll->answers, poll->allows_several,
		poll->hides_votes));
}


void send_place(Session *session, const NewPlace *place) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'send-place'>, 'room': <%s>, 'thread': <%s>, "
		"'latitude': <%d>, 'longitude': <%d>}", place->room_id, place->thread_id ? place->thread_id : "",
		place->latitude, place->longitude));
}


void end_poll(Session *session, const char *event_id) {
	if (can_change(session, event_id))
		engine_send(session->engine, g_variant_new_parsed("{'command': <'end-poll'>, 'event-id': <%s>}", event_id));
}


void stop_sharing(Session *session, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'stop-sharing'>, 'room': <%s>}", room_id));
}


void set_pinned(Session *session, const char *event_id, gboolean is_pinned) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-pinned'>, 'event-id': <%s>, 'is-pinned': <%b>}",
		event_id, is_pinned));
}


gboolean is_pinned(Session *session, const char *event_id) {
	guint count = g_list_model_get_n_items(G_LIST_MODEL(session->pinned));

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(G_LIST_MODEL(session->pinned), index);
		if (g_str_equal(message->event_id, event_id))
			return TRUE;
	}
	return FALSE;
}


void find_messages(Session *session, const char *room_id, const char *text) {
	g_set_str(&session->found_text, text);
	session->is_finding = text[0] != '\0';
	session->has_finding_failed = FALSE;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'find-messages'>, 'room': <%s>, 'text': <%s>}",
		room_id, text));
}


void find_targets(Session *session, const char *text) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'find-targets'>, 'text': <%s>}", text));
}


void forward_messages(Session *session, const char *const *event_ids, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'forward'>, 'event-ids': <%@as>, 'room': <%s>}",
		g_variant_new_strv(event_ids, -1), room_id));
}


void answer_message(Session *session, const char *room_id, const char *thread_id, const char *event_id, const char *text) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'answer'>, 'room': <%s>, 'thread': <%s>, "
		"'event-id': <%s>, 'text': <%s>, 'is-private': <%b>}", room_id, thread_id, event_id, text,
		!get_preferences()->sends_receipts));
}


void share(Session *session, CrimsonRoom *subject, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'share'>, 'id': <%s>, 'name': <%s>, 'room': <%s>}",
		subject->id, subject->name, room_id));
}


static void request_link(Session *session, const char *id, const char *const *via, const char *event_id) {
	const char *const NONE[] = {NULL};

	engine_send(session->engine, g_variant_new_parsed("{'command': <'copy-link'>, 'id': <%s>, 'via': <%^as>, "
		"'event-id': <%s>}", id, via ? via : NONE, event_id));
}


void ask_for_link(Session *session, const char *id, const char *const *via) {
	request_link(session, id, via, "");
}


void link_message(Session *session, const char *event_id) {
	CrimsonRoom *previewed = session->previewed_room;

	request_link(session, session->open_room_id, previewed ? (const char *const *)previewed->via : NULL, event_id);
}


void let_in_by_link(Session *session, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'let-in-by-link'>, 'room': <%s>}", room_id));
}


void resolve_unsent(Session *session, const char *room_id, const char *transaction, gboolean is_retry) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'resolve-unsent'>, 'room': <%s>, "
		"'transaction': <%s>, 'is-retry': <%b>}", room_id, transaction, is_retry));
}


void mark_room_unread(Session *session, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'mark-unread'>, 'room': <%s>}", room_id));
}


void set_favourite(Session *session, const char *room_id, gboolean is_favourite) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-favourite'>, 'room': <%s>, "
		"'is-favourite': <%b>}", room_id, is_favourite));
}


void set_low_priority(Session *session, const char *room_id, gboolean is_low_priority) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-low-priority'>, 'room': <%s>, "
		"'is-low-priority': <%b>}", room_id, is_low_priority));
}


guint follow_person(Session *session, const char *room_id, const char *person) {
	GPtrArray *rooms = g_hash_table_lookup(session->known_shared_rooms, person);

	g_list_store_remove_all(session->person);
	g_list_store_remove_all(session->shared_rooms);
	if (rooms)
		replace_listed(session->shared_rooms, rooms);
	g_set_str(&session->followed_person, person);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'follow-person'>, 'room': <%s>, 'person': <%s>}",
		room_id, person));
	return ++session->person_follower;
}


void forget_person(Session *session, guint follower) {
	if (follower != session->person_follower)
		return;
	send_command(session, "forget-person");
	g_clear_pointer(&session->followed_person, g_free);
	g_list_store_remove_all(session->person);
	g_list_store_remove_all(session->shared_rooms);
}


void change_person(Session *session, const char *room_id, const char *person, const char *change, const char *reason) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'change-person'>, 'room': <%s>, 'person': <%s>, "
		"'change': <%s>, 'reason': <%s>}", room_id, person, change, reason ? reason : ""));
}


void set_role(Session *session, const char *room_id, const char *person, Role role) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-role'>, 'room': <%s>, 'person': <%s>, "
		"'role': <%s>}", room_id, person, name_role(role)));
}


void report_person(Session *session, const char *person, const char *reason) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'report-person'>, 'person': <%s>, 'reason': <%s>}",
		person, reason));
}


void report_room(Session *session, const char *room_id, const char *reason) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'report-room'>, 'room': <%s>, 'reason': <%s>}",
		room_id, reason));
}


void report_message(Session *session, const char *room_id, const char *event_id, const char *reason) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'report-message'>, 'room': <%s>, "
		"'event-id': <%s>, 'reason': <%s>}", room_id, event_id, reason));
}


void set_shown_name(Session *session, const char *room_id, const char *name) {
	engine_send(session->engine, room_id
		? g_variant_new_parsed("{'command': <'set-room-name'>, 'room': <%s>, 'name': <%s>}", room_id, name)
		: g_variant_new_parsed("{'command': <'set-own-name'>, 'name': <%s>}", name));
}


void set_shown_picture(Session *session, const char *room_id, const char *path) {
	engine_send(session->engine, room_id
		? g_variant_new_parsed("{'command': <'set-room-picture'>, 'room': <%s>, 'path': <%s>}", room_id, path)
		: g_variant_new_parsed("{'command': <'set-own-picture'>, 'path': <%s>}", path));
}


void set_topic(Session *session, const char *room_id, const char *topic) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-room-topic'>, 'room': <%s>, 'topic': <%s>}",
		room_id, topic));
}


guint follow_devices(Session *session) {
	send_command(session, "follow-devices");
	return ++session->devices_follower;
}


void forget_devices(Session *session, guint follower) {
	if (follower == session->devices_follower)
		send_command(session, "forget-devices");
}


void sign_out_device(Session *session, const char *device, const char *password) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'sign-out-device'>, 'device': <%s>, "
		"'password': <%s>}", device, password));
}


void start_verification(Session *session, const char *device) {
	g_autoptr(CrimsonDevice) this = g_list_model_get_item(G_LIST_MODEL(session->devices), 0);
	gboolean is_this = this && this->is_this && g_str_equal(this->id, device);

	engine_send(session->engine, g_variant_new_parsed("{'command': <'start-verification'>, 'device': <%s>}",
		is_this ? "" : device));
}


void confirm_person(Session *session, const char *person, const char *name) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'confirm-person'>, 'person': <%s>, 'name': <%s>}",
		person, name));
}


void answer_verification(Session *session, gboolean is_yes) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'answer-verification'>, 'is-yes': <%b>}", is_yes));
}


void show_readers_by_name(Session *session, gboolean names_readers) {
	if (session->names_readers == names_readers)
		return;
	session->names_readers = names_readers;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'show-readers'>, 'are-named': <%b>}",
		names_readers));
}


void preview_chosen_links(Session *session) {
	const Preferences *preferences = get_preferences();

	engine_send(session->engine, g_variant_new_parsed("{'command': <'preview-links'>, 'in-open': <%b>, 'in-encrypted': <%b>, "
		"'shows-gifs': <%b>, 'shows-maps': <%b>}", preferences->previews_links,
		preferences->previews_links && preferences->previews_encrypted_links, preferences->shows_gifs,
		preferences->shows_maps));
}


void apply_voice_choices(Session *session) {
	static const char *const WAYS[] = {
		[TALK_WITH_VOICE] = "voice",
		[TALK_WHILE_HELD] = "hold-to-talk",
		[TALK_WHEN_SWITCHED] = "always",
		[TALK_UNLESS_HELD] = "hold-to-mute",
	};
	const Preferences *preferences = get_preferences();

	engine_send(session->engine, g_variant_new_parsed("{'command': <'choose-voice'>, 'removes-noise': <%b>, "
		"'evens-level': <%b>, 'way': <%s>, 'limit': <%d>}", preferences->removes_noise, preferences->evens_voice,
		WAYS[preferences->talk_way], (double)preferences->talk_limit));
}


void load_link_preview(Session *session, const char *link) {
	const LinkPreview *known = get_link_preview(session, link);

	if (known && !known->is_lost)
		return;
	LinkPreview *preview = g_new0(LinkPreview, 1);
	preview->is_loading = TRUE;
	g_hash_table_replace(session->links, g_strdup(link), preview);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'load-link'>, 'url': <%s>}", link));
}


const LinkPreview *get_link_preview(Session *session, const char *link) {
	return g_hash_table_lookup(session->links, link);
}


void show_chosen_changes(Session *session) {
	static const char *const NAMES[CHANGE_KINDS] = {
		[CHANGE_MEMBERS] = "members",
		[CHANGE_NAMES] = "names",
		[CHANGE_PICTURES] = "pictures",
		[CHANGE_CHAT] = "chat",
		[CHANGE_PINS] = "pins",
		[CHANGE_SETTINGS] = "settings",
		[CHANGE_DELETED] = "deleted",
	};
	const char *shown[CHANGE_KINDS];
	gssize count = 0;

	for (guint kind = 0; kind < CHANGE_KINDS; kind++)
		if (get_preferences()->shows_changes[kind])
			shown[count++] = NAMES[kind];
	engine_send(session->engine, g_variant_new_parsed("{'command': <'show-changes'>, 'kinds': <%@as>}",
		g_variant_new_strv(shown, count)));
}


/* An answer about the same message may still hold, so it stays until the new one is here */
static gboolean ask_about(const char *event_id, char **asked, GListStore *people) {
	gboolean is_another = g_set_str(asked, event_id);

	if (is_another)
		g_list_store_remove_all(people);
	return is_another;
}


void find_reactors(Session *session, const char *event_id) {
	ask_about(event_id, &session->reactors_of, session->reactors);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'list-reactors'>, 'event-id': <%s>}", event_id));
}


void open_account_page(Session *session) {
	send_command(session, "open-account-page");
}


void change_password(Session *session, const char *old, const char *new) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'change-password'>, 'old': <%s>, 'new': <%s>}",
		old, new));
}


void send_sticker(Session *session, const char *code, const char *reply_to) {
	if (session->open_room_id)
		engine_send(session->engine, g_variant_new_parsed("{'command': <'send-sticker'>, 'code': <%s>, "
			"'reply-to': <%s>}", code, reply_to ? reply_to : ""));
}


void load_dictionary(Session *session, const char *language, const char *address, const char *folder) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'load-dictionary'>, 'language': <%s>, "
		"'address': <%s>, 'folder': <%s>}", language, address, folder));
}


static void ask_for_gifs(Session *session) {
	session->is_finding_gifs = TRUE;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'find-gifs'>, 'text': <%s>, 'page': <%x>}",
		session->gif_search, session->gif_pages + 1));
}


void find_gifs(Session *session, const char *search) {
	if (!g_set_str(&session->gif_search, search))
		return;
	session->gif_pages = 0;
	session->has_more_gifs = session->are_gifs_lost = FALSE;
	ask_for_gifs(session);
	g_list_store_remove_all(session->gifs);
}


void find_more_gifs(Session *session) {
	if (session->has_more_gifs && !session->is_finding_gifs)
		ask_for_gifs(session);
}


void forget_lost_gifs(Session *session) {
	if (session->are_gifs_lost)
		g_clear_pointer(&session->gif_search, g_free);
}


void send_gif(Session *session, const char *code, const char *reply_to) {
	if (session->open_room_id)
		engine_send(session->engine, g_variant_new_parsed("{'command': <'send-gif'>, 'code': <%s>, 'text': <%s>, "
			"'reply-to': <%s>}", code, session->gif_search ? session->gif_search : "", reply_to ? reply_to : ""));
}


void add_sticker_file(Session *session, const char *path) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'add-sticker-file'>, 'path': <%s>}", path));
}


void add_sent_sticker(Session *session, const char *event_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'add-sent-sticker'>, 'event-id': <%s>}", event_id));
}


void set_pack_everywhere(Session *session, CrimsonPack *pack, gboolean is_everywhere) {
	pack->is_everywhere = is_everywhere;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-pack-everywhere'>, 'room': <%s>, 'key': <%s>, "
		"'is-everywhere': <%b>, 'open': <%x>}", pack->room, pack->key, is_everywhere, session->open_count));
}


void remove_sticker(Session *session, CrimsonSticker *sticker) {
	guint position;

	engine_send(session->engine, g_variant_new_parsed("{'command': <'remove-sticker'>, 'code': <%s>}", sticker->code));
	if (g_list_store_find(session->stickers, sticker, &position))
		g_list_store_remove(session->stickers, position);
}


void add_sent_emoji(Session *session, const char *event_id, const char *picture) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'add-sent-emoji'>, 'event-id': <%s>, 'picture': <%s>}",
		event_id, picture));
}


void remove_emoji(Session *session, CrimsonPack *pack, guint index) {
	const CrimsonSticker *emoji = g_ptr_array_index(pack->emoji, index);

	engine_send(session->engine, g_variant_new_parsed("{'command': <'remove-emoji'>, 'text': <%s>, 'open': <%x>}",
		emoji->code, session->open_count));
	g_ptr_array_remove_index(pack->emoji, index);
}


void set_picture_previews(Session *session, PicturePreviews previews) {
	session->picture_previews = previews;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-picture-previews'>, 'previews': <%s>}",
		PREVIEW_NAMES[previews]));
}


void set_invite_pictures(Session *session, gboolean are_shown) {
	session->shows_invite_pictures = are_shown;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-invite-pictures'>, 'are-shown': <%b>}",
		are_shown));
}


void choose_picture(Session *session, const char *event_id, gboolean is_shown) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'choose-picture'>, 'event-id': <%s>, "
		"'is-shown': <%b>}", event_id, is_shown));
}


void set_takes_invites(Session *session, gboolean takes_invites) {
	session->takes_invites = takes_invites;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-takes-invites'>, 'takes-invites': <%b>}",
		takes_invites));
}


void toggle_change_run(Session *session, const char *id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'toggle-run'>, 'id': <%s>}", id));
}


void send_notice(Session *session, const char *text) {
	report_notice(session, text, NULL);
}


void find_readers(Session *session, const char *event_id, guint most) {
	if (ask_about(event_id, &session->readers_of, session->readers))
		session->is_finding_readers = TRUE;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'find-readers'>, 'event-id': <%s>, 'most': <%x>}",
		event_id, (gint64)most));
}


void find_mentionable(Session *session, const char *room_id, const char *text) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'find-mentionable'>, 'room': <%s>, 'text': <%s>}",
		room_id, text));
}


void preview_message(Session *session, const char *room_id, const char *text) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'preview-message'>, 'room': <%s>, 'text': <%s>}",
		room_id, text));
}


void find_invitees(Session *session, const char *text) {
	/* A search field waits for a pause in the typing, and the info may close before that */
	if (!session->info_room_id)
		return;
	session->is_finding_invitees = TRUE;
	g_free(session->invitee_text);
	session->invitee_text = g_strstrip(g_strdup(text));
	engine_send(session->engine, g_variant_new_parsed("{'command': <'find-invitees'>, 'room': <%s>, 'text': <%s>}",
		session->info_room_id, text));
}


void invite_person(Session *session, const char *person) {
	if (!session->info_room_id)
		return;
	g_hash_table_replace(session->invites, g_strdup(person), GINT_TO_POINTER(INVITE_SENDING));
	refresh_invitee(session, person);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'invite'>, 'room': <%s>, 'person': <%s>}",
		session->info_room_id, person));
}


InviteState get_invite_state(Session *session, const char *person) {
	return GPOINTER_TO_INT(g_hash_table_lookup(session->invites, person));
}


const char *describe_notification_mode(NotificationMode mode) {
	const char *const TEXTS[] = {TEXT_NOTIFY_USUAL, TEXT_NOTIFY_ALL, TEXT_NOTIFY_MENTIONS, TEXT_NOTIFY_OFF};

	return TEXTS[mode];
}


NotificationMode get_notification_mode(Session *session, const char *room_id) {
	ChatNotifications *chat = g_hash_table_lookup(session->notifications.chats, room_id);

	return chat ? chat->mode : NOTIFY_USUAL;
}


void set_notification_mode(Session *session, const char *room_id, NotificationMode mode) {
	if (mode != get_notification_mode(session, room_id))
		engine_send(session->engine, g_variant_new_parsed("{'command': <'set-room-mode'>, 'room': <%s>, 'mode': <%s>}",
			room_id, MODE_NAMES[mode]));
}


void set_kind_notifies(Session *session, gboolean is_direct, gboolean notifies) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-kind-notifies'>, 'is-direct': <%b>, "
		"'notifies': <%b>}", is_direct, notifies));
}


void set_occasion_notifies(Session *session, const char *occasion, gboolean notifies) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-occasion-notifies'>, 'occasion': <%s>, "
		"'notifies': <%b>}", occasion, notifies));
}


void set_keyword(Session *session, const char *word, gboolean is_added) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-keyword'>, 'word': <%s>, 'is-added': <%b>}",
		word, is_added));
}


void mark_room_read(Session *session, const char *room_id) {
	engine_send(session->engine, g_variant_new_parsed("{'command': <'mark-room-read'>, 'room': <%s>, "
		"'is-private': <%b>}", room_id, !get_preferences()->sends_receipts));
}
