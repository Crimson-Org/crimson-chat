#include "app/preferences.h"
#include "common/text/numbers.h"
#include "lang/en.h"
#include "rooms/room.h"
#include "session/fields.h"
#include "session/listed.h"

G_DEFINE_FINAL_TYPE(CrimsonRoom, crimson_room, G_TYPE_OBJECT)


static void finalize_room(GObject *object) {
	CrimsonRoom *room = CRIMSON_ROOM(object);
	g_free(room->id);
	g_free(room->name);
	g_free(room->preview);
	g_free(room->draft);
	g_free(room->sender);
	g_free(room->inviter);
	g_free(room->other);
	g_free(room->topic);
	g_free(room->about);
	g_free(room->avatar);
	g_free(room->found_event);
	g_free(room->found_thread);
	g_strfreev(room->via);
	g_clear_pointer(&room->talkers, g_ptr_array_unref);
	g_free(room->address);
	G_OBJECT_CLASS(crimson_room_parent_class)->finalize(object);
}


static void crimson_room_class_init(CrimsonRoomClass *class) {
	G_OBJECT_CLASS(class)->finalize = finalize_room;
}


static void crimson_room_init(CrimsonRoom *room) {
}


static GPtrArray *read_talkers(GVariantDict *fields) {
	GPtrArray *talkers = g_variant_dict_contains(fields, "talkers") ? read_listed(fields, "talkers") : NULL;

	if (talkers && talkers->len == 0)
		g_clear_pointer(&talkers, g_ptr_array_unref);
	return talkers;
}


CrimsonRoom *crimson_room_new(GVariant *variant) {
	g_auto(GVariantDict) fields = G_VARIANT_DICT_INIT(variant);
	CrimsonRoom *room = g_object_new(CRIMSON_TYPE_ROOM, NULL);

	room->id = read_text(&fields, "id");
	room->name = read_text(&fields, "name");
	room->preview = read_text(&fields, "preview");
	room->draft = read_text(&fields, "draft");
	room->sender = read_text(&fields, "sender");
	room->inviter = read_text(&fields, "inviter");
	room->other = read_text(&fields, "other");
	room->topic = read_text(&fields, "topic");
	room->about = read_text(&fields, "about");
	room->avatar = read_text(&fields, "avatar");
	room->found_event = read_text(&fields, "found-event");
	room->found_thread = read_text(&fields, "found-thread");
	room->is_open = read_flag(&fields, "is-open");
	room->takes_links = read_flag(&fields, "takes-links");
	room->time = read_number(&fields, "time");
	room->unread = read_number(&fields, "unread");
	room->mentions = read_number(&fields, "mentions");
	room->is_own = read_flag(&fields, "is-own");
	room->is_sending = read_flag(&fields, "is-sending");
	room->failed = read_flag(&fields, "failed");
	room->is_read = read_flag(&fields, "is-read");
	room->is_direct = read_flag(&fields, "is-direct");
	room->is_saved = read_flag(&fields, "is-saved");
	room->is_favourite = read_flag(&fields, "is-favourite");
	room->is_low_priority = read_flag(&fields, "is-low-priority");
	room->is_action = read_flag(&fields, "is-action");
	room->is_marked_unread = read_flag(&fields, "is-marked-unread");
	room->is_invite = read_flag(&fields, "is-invite");
	room->is_encrypted = read_flag(&fields, "is-encrypted");
	room->is_plain = read_flag(&fields, "is-plain");
	room->is_space = read_flag(&fields, "is-space");
	room->can_invite = read_flag(&fields, "can-invite");
	room->can_add_rooms = read_flag(&fields, "can-add-rooms");
	room->members = read_number(&fields, "members");
	room->invited = read_number(&fields, "invited");
	room->is_public = read_flag(&fields, "is-public");
	room->takes_requests = read_flag(&fields, "takes-requests");
	room->is_asked = read_flag(&fields, "is-asked");
	room->can_preview = read_flag(&fields, "can-preview");
	room->via = read_texts(&fields, "via");
	room->talkers = read_talkers(&fields);
	room->address = read_text(&fields, "address");
	room->is_person = read_flag(&fields, "is-person");
	room->is_in_space = read_flag(&fields, "is-in-space");
	room->group = (MemberGroup)CLAMP(read_number(&fields, "group"), 0, MEMBER_GROUPS - 1);
	return room;
}


const char *describe_kind(CrimsonRoom *room) {
	if (room->is_direct)
		return TEXT_DIRECT_CHAT;
	if (room->is_space)
		return TEXT_SPACE;
	if (!is_group(room))
		return TEXT_ONLY_YOU;
	return room->is_open ? TEXT_PUBLIC_ROOM : TEXT_ROOM;
}


const char *describe_encryption(CrimsonRoom *room) {
	return room->is_encrypted ? TEXT_ENCRYPTED : TEXT_NOT_ENCRYPTED;
}


const char *name_member_group(MemberGroup group) {
	const char *const NAMES[MEMBER_GROUPS] = {
		[MEMBERS_ASKING] = TEXT_MEMBERS_ASKING,
		[MEMBERS_ADMINS] = TEXT_MEMBERS_ADMINS,
		[MEMBERS_MODERATORS] = TEXT_MEMBERS_MODERATORS,
		[MEMBERS_OTHERS] = TEXT_MEMBERS_TITLE,
		[MEMBERS_INVITED] = TEXT_MEMBERS_INVITED,
		[MEMBERS_BANNED] = TEXT_MEMBERS_BANNED,
	};

	return NAMES[group];
}


const char *find_color_id(CrimsonRoom *room) {
	return room->other[0] ? room->other : room->id;
}


gboolean is_only_user(CrimsonRoom *room) {
	return room->members == 1 && !room->invited;
}


gboolean is_group(CrimsonRoom *room) {
	return !room->is_direct && !(room->is_saved && is_only_user(room));
}


gboolean is_among_many(CrimsonRoom *room) {
	const gint64 BOTH_PEOPLE = 2;

	return !room->is_direct || room->members > BOTH_PEOPLE;
}


gboolean shows_readers(CrimsonRoom *room) {
	SeenSign sign = get_preferences()->seen_sign;

	return sign == SEEN_PICTURES || (sign == SEEN_PICTURES_IN_ROOMS && is_among_many(room));
}


gboolean is_unused(CrimsonRoom *room) {
	return !room->id[0];
}


char *describe_members(CrimsonRoom *room) {
	g_autofree char *count = format_count(room->members);
	g_autofree char *joined = g_strdup_printf(TEXT_MEMBERS((gulong)room->members), count);

	return room->invited ? g_strdup_printf(TEXT_MEMBERS_AND_INVITED((gulong)room->invited), joined, (guint)room->invited)
		: g_steal_pointer(&joined);
}


char *describe_find(CrimsonRoom *room) {
	g_autofree char *members = describe_members(room);

	return g_strdup_printf("%s - %s", describe_kind(room), members);
}


char *name_typing(GPtrArray *people) {
	g_autoptr(GString) names = g_string_new(NULL);
	CrimsonRoom *last = g_ptr_array_index(people, people->len - 1);

	if (people->len == 1)
		return g_strdup_printf(TEXT_ONE_TYPING, last->name);
	for (guint index = 0; index < people->len - 1; index++) {
		CrimsonRoom *person = g_ptr_array_index(people, index);
		g_string_append_printf(names, index > 0 ? ", %s" : "%s", person->name);
	}
	return g_strdup_printf(TEXT_SOME_TYPING, names->str, last->name);
}


char *describe_typing(GPtrArray *people, gboolean is_direct) {
	if (is_direct)
		return g_strdup(TEXT_TYPING);
	return people->len > 2 ? g_strdup_printf(TEXT_MANY_TYPING(people->len), people->len) : name_typing(people);
}


/* The two nearest days have names, and every other day its date in the user's own format */
char *describe_day(gint64 milliseconds) {
	g_autoptr(GDateTime) time = g_date_time_new_from_unix_local(milliseconds / 1000);
	g_autoptr(GDateTime) now = g_date_time_new_now_local();
	g_autoptr(GDateTime) yesterday = g_date_time_add_days(now, -1);
	g_autofree char *day = g_date_time_format(time, "%F");
	g_autofree char *today_day = g_date_time_format(now, "%F");
	g_autofree char *yesterday_day = g_date_time_format(yesterday, "%F");

	if (g_str_equal(day, today_day))
		return g_strdup(TEXT_TODAY);
	if (g_str_equal(day, yesterday_day))
		return g_strdup(TEXT_YESTERDAY);
	if (g_date_time_get_year(time) == g_date_time_get_year(now))
		return g_date_time_format(time, TEXT_DAY);
	return g_date_time_format(time, TEXT_DAY_OF_YEAR);
}


char *describe_time(gint64 milliseconds) {
	if (milliseconds <= 0)
		return g_strdup("");
	g_autoptr(GDateTime) time = g_date_time_new_from_unix_local(milliseconds / 1000);
	g_autoptr(GDateTime) now = g_date_time_new_now_local();
	GTimeSpan age = g_date_time_difference(now, time);
	gboolean is_today = g_date_time_get_day_of_year(now) == g_date_time_get_day_of_year(time)
		&& g_date_time_get_year(now) == g_date_time_get_year(time);

	if (is_today)
		return g_date_time_format(time, "%H:%M");
	if (age < 6 * G_TIME_SPAN_DAY)
		return g_date_time_format(time, "%a");
	return g_date_time_format(time,
		g_date_time_get_year(now) == g_date_time_get_year(time) ? TEXT_SHORT_DAY : TEXT_SHORT_DAY_OF_YEAR);
}


char *describe_seen(gint64 milliseconds) {
	const gint64 MINUTE = 60 * 1000;
	gint64 ago = g_get_real_time() / 1000 - milliseconds;
	g_autoptr(GDateTime) seen = g_date_time_new_from_unix_local(milliseconds / 1000);
	g_autofree char *clock = g_date_time_format(seen, "%H:%M");
	g_autofree char *day = describe_day(milliseconds);

	if (ago < MINUTE)
		return g_strdup(TEXT_SEEN_JUST_NOW);
	if (ago < 60 * MINUTE)
		return g_strdup_printf(TEXT_SEEN_MINUTES_AGO, (int)(ago / MINUTE));
	if (g_str_equal(day, TEXT_TODAY))
		return g_strdup_printf(TEXT_SEEN_TODAY, clock);
	if (g_str_equal(day, TEXT_YESTERDAY))
		return g_strdup_printf(TEXT_SEEN_YESTERDAY, clock);
	return g_strdup_printf(TEXT_SEEN_ON, day);
}


char *read_person_link(const char *link) {
	const char *PREFIXES[] = {"https://matrix.to/#/", "matrix:u/"};

	for (guint index = 0; index < G_N_ELEMENTS(PREFIXES); index++) {
		if (!g_str_has_prefix(link, PREFIXES[index]))
			continue;
		const char *start = link + strlen(PREFIXES[index]);
		g_autofree char *id = g_uri_unescape_segment(start, start + strcspn(start, "?/"), NULL);
		if (id && index == 0)
			return id[0] == '@' ? g_steal_pointer(&id) : NULL;
		return id ? g_strconcat("@", id, NULL) : NULL;
	}
	return NULL;
}


CrimsonRoom *crimson_person_new(const char *id, const char *name, const char *avatar) {
	g_autoptr(GVariant) fields = g_variant_ref_sink(g_variant_new_parsed("{'id': <%s>, 'name': <%s>, 'preview': <%s>, "
		"'avatar': <%s>, 'is-person': <true>}", id, name, id, avatar));

	return crimson_room_new(fields);
}


CrimsonRoom *find_room(GListModel *rooms, const char *id) {
	guint count = id ? g_list_model_get_n_items(rooms) : 0;

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonRoom) room = g_list_model_get_item(rooms, index);
		if (g_str_equal(room->id, id))
			return g_steal_pointer(&room);
	}
	return NULL;
}
