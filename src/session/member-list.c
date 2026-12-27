#include "rooms/room.h"
#include "session/engine.h"
#include "session/listed.h"
#include "session/member-list.h"
#include "session/session.h"


MemberList *create_member_list(Session *session) {
	MemberList *list = g_new0(MemberList, 1);

	*list = (MemberList){.session = session, .number = session->member_lists->len, .text = g_strdup(""),
		.people = g_list_store_new(CRIMSON_TYPE_ROOM)};
	g_ptr_array_add(session->member_lists, list);
	return list;
}


void load_members(MemberList *list, const char *room_id) {
	if (g_strcmp0(list->room_id, room_id) == 0)
		return;
	g_autoptr(GPtrArray) nobody = g_ptr_array_new();
	g_set_str(&list->room_id, room_id);
	g_set_str(&list->text, "");
	list->is_finding = room_id != NULL;
	list->has_more = list->can_invite = list->can_edit = FALSE;
	replace_listed(list->people, nobody);
	if (room_id)
		engine_send(list->session->engine, g_variant_new_parsed("{'command': <'load-members'>, 'list': <%x>, 'room': <%s>}",
			list->number, room_id));
	else
		engine_send(list->session->engine, g_variant_new_parsed("{'command': <'forget-members'>, 'list': <%x>}",
			list->number));
}


void find_members(MemberList *list, const char *text) {
	g_autofree char *wanted = g_strstrip(g_strdup(text));

	if (!g_set_str(&list->text, wanted))
		return;
	list->is_finding = TRUE;
	list->has_more = FALSE;
	engine_send(list->session->engine, g_variant_new_parsed("{'command': <'find-members'>, 'list': <%x>, 'text': <%s>}",
		list->number, wanted));
}


void watch_members(MemberList *list, guint first, guint count) {
	g_autoptr(GStrvBuilder) ids = g_strv_builder_new();

	for (guint index = first; index < first + count; index++) {
		g_autoptr(CrimsonRoom) member = g_list_model_get_item(G_LIST_MODEL(list->people), index);
		g_strv_builder_add(ids, member->id);
	}
	g_auto(GStrv) people = g_strv_builder_end(ids);
	engine_send(list->session->engine, g_variant_new_parsed("{'command': <'watch-members'>, 'list': <%x>, 'people': <%@as>}",
		list->number, g_variant_new_strv((const char *const *)people, -1)));
}


void load_more_members(MemberList *list) {
	if (!list->has_more)
		return;
	list->has_more = FALSE;
	engine_send(list->session->engine, g_variant_new_parsed("{'command': <'more-members'>, 'list': <%x>}", list->number));
}


/* An answer about another chat or search than the last one asked for is dropped, since a newer one is on its way */
void apply_member_list(MemberList *list, GVariantDict *event) {
	const char *room = NULL, *text = NULL;

	if (!g_variant_dict_lookup(event, "room", "&s", &room) || !g_variant_dict_lookup(event, "text", "&s", &text)
		|| g_strcmp0(room, list->room_id) != 0 || !g_str_equal(text, list->text))
		return;
	list->is_finding = FALSE;
	g_variant_dict_lookup(event, "has-more", "b", &list->has_more);
	g_variant_dict_lookup(event, "can-invite", "b", &list->can_invite);
	g_variant_dict_lookup(event, "can-edit", "b", &list->can_edit);
	g_autoptr(GPtrArray) people = read_listed(event, "members");
	replace_listed(list->people, people);
}
