#include "rooms/room.h"
#include "session/listed.h"


gpointer read_item_fields(GVariant *fields, ItemReader read_item) {
	gpointer item = read_item(fields);

	g_object_set_data_full(item, "fields", g_variant_ref(fields), (GDestroyNotify)g_variant_unref);
	return item;
}


static gboolean says_the_same(GListStore *list, guint position, gpointer item) {
	g_autoptr(GObject) known = g_list_model_get_item(G_LIST_MODEL(list), position);

	return g_variant_equal(g_object_get_data(known, "fields"), g_object_get_data(item, "fields"));
}


/* The engine often lists again what is already shown, and the items that stay keep their rows, which the user may be
 * clicking */
static void change_items(GListStore *list, guint position, guint removed, GPtrArray *items) {
	guint first = 0, added = items->len;

	while (first < MIN(removed, added) && says_the_same(list, position + first, items->pdata[first]))
		first++;
	while (MIN(removed, added) > first && says_the_same(list, position + removed - 1, items->pdata[added - 1])) {
		removed--;
		added--;
	}
	if (removed > first || added > first)
		g_list_store_splice(list, position + first, removed - first, items->pdata + first, added - first);
}


GPtrArray *read_items(GVariantDict *event, const char *key, ItemReader read_item) {
	g_autoptr(GVariant) found = g_variant_dict_lookup_value(event, key, G_VARIANT_TYPE("av"));
	gsize count = found ? g_variant_n_children(found) : 0;
	g_autoptr(GPtrArray) items = g_ptr_array_new_full(count, g_object_unref);

	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(found, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		g_ptr_array_add(items, read_item_fields(fields, read_item));
	}
	return g_steal_pointer(&items);
}


/* Returns whether the splice fits the list, since one that does not means the list went out of step */
static gboolean apply_splice(GListStore *store, GVariantDict *event, ItemReader read_item) {
	gint64 position = 0, removed = 0;
	g_autoptr(GPtrArray) items = read_items(event, "added", read_item);

	if (!g_variant_dict_lookup(event, "position", "x", &position)
		|| !g_variant_dict_lookup(event, "removed", "x", &removed))
		return FALSE;
	guint length = g_list_model_get_n_items(G_LIST_MODEL(store));
	if (position < 0 || removed < 0 || position + removed > length) {
		g_warning("a list went out of step with the engine at %" G_GINT64_FORMAT, position);
		return FALSE;
	}
	change_items(store, (guint)position, (guint)removed, items);
	return TRUE;
}


void apply_splices(GListStore *store, GVariantDict *event, ItemReader read_item) {
	g_autoptr(GVariant) splices = g_variant_dict_lookup_value(event, "splices", G_VARIANT_TYPE("av"));
	gsize count = splices ? g_variant_n_children(splices) : 0;

	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(splices, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		g_auto(GVariantDict) splice = G_VARIANT_DICT_INIT(fields);
		if (!apply_splice(store, &splice, read_item))
			return;
	}
}


void replace_listed(GListStore *list, GPtrArray *items) {
	change_items(list, 0, g_list_model_get_n_items(G_LIST_MODEL(list)), items);
	/* A store keeps quiet when nothing changed, and those who wait have to hear that the answer is there */
	g_list_model_items_changed(G_LIST_MODEL(list), 0, 0, 0);
}


GPtrArray *read_listed(GVariantDict *event, const char *key) {
	return read_items(event, key, (ItemReader)crimson_room_new);
}
