#include "app/preferences.h"
#include "conversation/labels.h"
#include "lang/en.h"
#include "session/engine.h"
#include "session/fields.h"
#include "session/session.h"
#include "voice/call.h"
#include "voice/screen.h"

/* Between a person and their volume in the preferences, where the ID itself may hold one too */
#define VOLUME_MARK '='


void free_talker(gpointer data) {
	Talker *talker = data;

	g_object_unref(talker->person);
	g_free(talker->camera);
	g_free(talker->screen);
	g_free(talker);
}


void report_call(Session *session) {
	if (session->events->call_changed)
		session->events->call_changed(session, session->data);
}


static void end_call(Call *call) {
	call->state = CALL_NONE;
	call->is_on_camera = FALSE;
	call->connected_at = 0;
	g_clear_pointer(&call->details, g_variant_unref);
	g_ptr_array_set_size(call->talkers, 0);
}


static void end_ring(Call *call) {
	g_clear_object(&call->caller);
	g_clear_pointer(&call->ring, g_free);
}


void set_up_call(Call *call) {
	call->talkers = g_ptr_array_new_with_free_func(free_talker);
}


void forget_call(Call *call) {
	end_call(call);
	end_ring(call);
	g_clear_object(&call->room);
	g_clear_pointer(&call->problem, g_free);
	call->is_offered = FALSE;
}


gboolean is_in_call(Session *session, CrimsonRoom *room) {
	const Call *call = &session->call;

	return call->state != CALL_NONE && room && g_str_equal(call->room->id, room->id);
}


Quality find_own_quality(const Call *call) {
	if (call->state == CALL_RECONNECTING)
		return QUALITY_LOST;
	for (guint index = 0; index < call->talkers->len; index++) {
		const Talker *talker = call->talkers->pdata[index];
		if (talker->is_own)
			return talker->quality;
	}
	return QUALITY_EXCELLENT;
}


const char *describe_reach(const Talker *talker) {
	if (talker->is_own)
		return NULL;
	if (talker->reach == REACH_CONNECTING)
		return TEXT_CONNECTING;
	if (talker->reach == REACH_LOST)
		return TEXT_CANNOT_BE_HEARD;
	/* Whoever is muted sends nothing that could suffer */
	return !talker->is_muted && talker->quality <= QUALITY_POOR ? TEXT_THEIR_POOR_CONNECTION : NULL;
}


char *describe_call(const Call *call) {
	/* The others can come before the user does */
	guint count = MAX(call->talkers->len, 1);

	switch (call->state) {
	case CALL_JOINING:
		return g_strdup(TEXT_JOINING);
	case CALL_CALLING:
		return g_strdup(TEXT_CALLING);
	case CALL_CONNECTED:
		if (find_own_quality(call) <= QUALITY_POOR)
			return g_strdup(TEXT_POOR_CONNECTION);
		if (!is_among_many(call->room))
			return describe_length((g_get_monotonic_time() - call->connected_at) / G_TIME_SPAN_MILLISECOND);
		return g_strdup_printf(TEXT_IN_VOICE_CHAT(count), count);
	case CALL_RECONNECTING:
		return g_strdup(TEXT_RECONNECTING);
	default:
		return g_strdup("");
	}
}


static char **list_volumes(void) {
	return g_strsplit(get_preferences()->person_volumes, " ", -1);
}


static gboolean is_volume_of(const char *volume, const char *user) {
	gsize length = strlen(user);

	return strncmp(volume, user, length) == 0 && volume[length] == VOLUME_MARK && !strchr(volume + length + 1, VOLUME_MARK);
}


int get_person_volume(const char *user) {
	g_auto(GStrv) volumes = list_volumes();

	for (guint index = 0; volumes[index]; index++) {
		if (is_volume_of(volumes[index], user))
			return CLAMP(atoi(strrchr(volumes[index], VOLUME_MARK) + 1), 0, MOST_PERSON_VOLUME);
	}
	return USUAL_PERSON_VOLUME;
}


static void keep_person_volume(const char *user, int volume) {
	g_auto(GStrv) known = list_volumes();
	g_autoptr(GStrvBuilder) kept = g_strv_builder_new();

	for (guint index = 0; known[index]; index++) {
		if (known[index][0] && !is_volume_of(known[index], user))
			g_strv_builder_add(kept, known[index]);
	}
	if (volume != USUAL_PERSON_VOLUME)
		g_strv_builder_take(kept, g_strdup_printf("%s%c%d", user, VOLUME_MARK, volume));
	g_auto(GStrv) volumes = g_strv_builder_end(kept);
	g_free(get_preferences()->person_volumes);
	get_preferences()->person_volumes = g_strjoinv(" ", volumes);
	save_preferences();
}


/* As the engine counts them, where 1 leaves a person as they are */
static GVariant *pack_volumes(void) {
	g_auto(GStrv) volumes = list_volumes();
	g_auto(GVariantDict) packed = G_VARIANT_DICT_INIT(NULL);

	for (guint index = 0; volumes[index]; index++) {
		char *mark = strrchr(volumes[index], VOLUME_MARK);
		if (!mark)
			continue;
		*mark = '\0';
		g_variant_dict_insert(&packed, volumes[index], "d", CLAMP(atoi(mark + 1), 0, MOST_PERSON_VOLUME) / 100.0);
	}
	return g_variant_dict_end(&packed);
}


void join_call(Session *session, CrimsonRoom *room) {
	Call *call = &session->call;

	if (is_in_call(session, room))
		return;
	/* The user agreed to show it to the people of the one before */
	stop_screen();
	end_call(call);
	end_ring(call);
	call->state = CALL_JOINING;
	call->count++;
	/* Nobody hears the user before they press the key */
	call->is_muted |= get_preferences()->talk_way == TALK_WHEN_SWITCHED;
	g_set_object(&call->room, room);
	g_clear_pointer(&call->problem, g_free);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'join-call'>, 'room': <%s>, 'call': <%x>, "
		"'is-muted': <%b>, 'volumes': <%@a{sv}>}", room->id, call->count, call->is_muted, pack_volumes()));
	report_call(session);
}


void leave_call(Session *session) {
	Call *call = &session->call;

	if (call->state == CALL_NONE)
		return;
	end_call(call);
	g_clear_object(&call->room);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'leave-call'>}"));
	report_call(session);
}


CrimsonRoom *take_ring(Session *session) {
	CrimsonRoom *caller = g_steal_pointer(&session->call.caller);

	end_ring(&session->call);
	report_call(session);
	return caller;
}


void decline_ring(Session *session) {
	Call *call = &session->call;

	if (!call->ring)
		return;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'decline-call'>, 'room': <%s>, 'ring': <%s>}",
		call->caller->id, call->ring));
	end_ring(call);
	report_call(session);
}


void mute_call(Session *session, gboolean is_muted) {
	session->call.is_muted = is_muted;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-muted'>, 'is-muted': <%b>}", is_muted));
	report_call(session);
}


void set_on_camera(Session *session, gboolean is_on_camera) {
	session->call.is_on_camera = is_on_camera;
	engine_send(session->engine, g_variant_new_parsed("{'command': <'show'>, 'scene': <'camera'>, 'is-on': <%b>}",
		is_on_camera));
	report_call(session);
}


void set_person_volume(Session *session, const char *user, int volume) {
	keep_person_volume(user, volume);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-person-volume'>, 'user': <%s>, 'volume': <%d>}",
		user, volume / 100.0));
}


void apply_voice_offer(Session *session, GVariantDict *event) {
	session->call.is_offered = read_flag(event, "is-offered");
	report_call(session);
}


static gboolean is_of_call(const Call *call, GVariantDict *event) {
	return call->state != CALL_NONE && read_number(event, "call") == call->count;
}


void apply_call_state(Session *session, GVariantDict *event) {
	Call *call = &session->call;
	g_autofree char *state = read_text(event, "state");

	if (!is_of_call(call, event))
		return;
	if (g_str_equal(state, "calling")) {
		call->state = CALL_CALLING;
	} else if (g_str_equal(state, "connected")) {
		call->state = CALL_CONNECTED;
		call->connected_at = call->connected_at ? call->connected_at : g_get_monotonic_time();
	} else if (g_str_equal(state, "reconnecting")) {
		call->state = CALL_RECONNECTING;
	} else if (g_str_equal(state, "left")) {
		end_call(call);
	} else if (g_str_equal(state, "failed")) {
		end_call(call);
		call->problem = read_text(event, "message");
	}
	report_call(session);
}


static Quality read_quality(GVariantDict *fields) {
	static const char *const NAMES[] = {
		[QUALITY_LOST] = "lost", [QUALITY_POOR] = "poor", [QUALITY_GOOD] = "good", [QUALITY_EXCELLENT] = "excellent",
	};
	g_autofree char *name = read_text(fields, "quality");

	for (guint quality = 0; quality < G_N_ELEMENTS(NAMES); quality++) {
		if (g_str_equal(name, NAMES[quality]))
			return quality;
	}
	return QUALITY_EXCELLENT;
}


static Talker *read_talker(GVariant *fields) {
	g_auto(GVariantDict) described = G_VARIANT_DICT_INIT(fields);
	g_autofree char *reach = read_text(&described, "reach");
	Talker *talker = g_new0(Talker, 1);

	talker->person = crimson_room_new(fields);
	talker->reach = g_str_equal(reach, "heard") ? REACH_HEARD : g_str_equal(reach, "lost") ? REACH_LOST : REACH_CONNECTING;
	talker->quality = read_quality(&described);
	talker->is_muted = read_flag(&described, "is-muted");
	talker->is_own = read_flag(&described, "is-own");
	g_variant_dict_lookup(&described, "camera", "s", &talker->camera);
	g_variant_dict_lookup(&described, "screen", "s", &talker->screen);
	return talker;
}


static gboolean was_talking(GPtrArray *talkers, const char *user) {
	for (guint index = 0; index < talkers->len; index++) {
		const Talker *talker = talkers->pdata[index];
		if (g_str_equal(talker->person->id, user))
			return talker->is_talking;
	}
	return FALSE;
}


void apply_call_people(Session *session, GVariantDict *event) {
	Call *call = &session->call;
	g_autoptr(GVariant) people = g_variant_dict_lookup_value(event, "people", G_VARIANT_TYPE("av"));
	gsize count = people ? g_variant_n_children(people) : 0;

	if (!is_of_call(call, event))
		return;
	g_autoptr(GPtrArray) before = call->talkers;
	set_up_call(call);
	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(people, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		Talker *talker = read_talker(fields);
		talker->is_talking = was_talking(before, talker->person->id);
		g_ptr_array_add(call->talkers, talker);
	}
	report_call(session);
}


void apply_call_details(Session *session, GVariantDict *event) {
	Call *call = &session->call;

	if (!is_of_call(call, event))
		return;
	g_clear_pointer(&call->details, g_variant_unref);
	call->details = g_variant_ref_sink(g_variant_dict_end(event));
	report_call(session);
}


/* The engine tells the user why */
void apply_show_failure(Session *session, GVariantDict *event) {
	g_autofree char *scene = read_text(event, "scene");

	if (!is_of_call(&session->call, event))
		return;
	if (g_str_equal(scene, "camera"))
		session->call.is_on_camera = FALSE;
	else if (g_str_equal(scene, "screen-sound"))
		stop_screen_sound();
	else
		stop_screen();
	report_call(session);
}


void apply_call_talking(Session *session, GVariantDict *event) {
	Call *call = &session->call;
	g_auto(GStrv) talking = read_texts(event, "people");

	if (!is_of_call(call, event))
		return;
	for (guint index = 0; index < call->talkers->len; index++) {
		Talker *talker = call->talkers->pdata[index];
		talker->is_talking = g_strv_contains((const char *const *)talking, talker->person->id);
	}
	report_call(session);
}


static CrimsonRoom *read_caller(GVariantDict *event) {
	g_autoptr(GVariant) chat = g_variant_dict_lookup_value(event, "chat", G_VARIANT_TYPE_VARDICT);

	return crimson_room_new(chat);
}


/* One call rings at a time, and none while the user is in a voice chat */
void apply_call_ring(Session *session, GVariantDict *event) {
	Call *call = &session->call;

	if (call->state != CALL_NONE || call->ring)
		return;
	call->caller = read_caller(event);
	call->ring = read_text(event, "ring");
	report_call(session);
}


/* Also of a call that did not ring here */
void apply_call_ring_over(Session *session, GVariantDict *event) {
	g_autofree char *ring = read_text(event, "ring");

	if (g_strcmp0(session->call.ring, ring) == 0) {
		end_ring(&session->call);
		report_call(session);
	}
	if (read_flag(event, "is-missed") && session->events->call_missed) {
		g_autoptr(CrimsonRoom) caller = read_caller(event);
		session->events->call_missed(session, caller, session->data);
	}
}
