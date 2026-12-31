#include "session/pack.h"

G_DEFINE_FINAL_TYPE(CrimsonPack, crimson_pack, G_TYPE_OBJECT)


static void finalize_pack(GObject *object) {
	CrimsonPack *pack = CRIMSON_PACK(object);
	g_free(pack->room);
	g_free(pack->key);
	g_free(pack->name);
	g_free(pack->icon);
	g_ptr_array_unref(pack->stickers);
	g_ptr_array_unref(pack->emoji);
	G_OBJECT_CLASS(crimson_pack_parent_class)->finalize(object);
}


static void crimson_pack_class_init(CrimsonPackClass *class) {
	G_OBJECT_CLASS(class)->finalize = finalize_pack;
}


static void crimson_pack_init(CrimsonPack *pack) {
	pack->stickers = g_ptr_array_new_with_free_func(g_object_unref);
	pack->emoji = g_ptr_array_new_with_free_func(g_object_unref);
}


static void read_images(GVariant *fields, const char *key, GPtrArray *images) {
	g_autoptr(GVariant) found = g_variant_lookup_value(fields, key, G_VARIANT_TYPE("av"));
	gsize count = found ? g_variant_n_children(found) : 0;

	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(found, index);
		g_autoptr(GVariant) image = g_variant_get_variant(boxed);
		g_ptr_array_add(images, crimson_sticker_new(image));
	}
}


CrimsonPack *crimson_pack_new(GVariant *fields) {
	CrimsonPack *pack = g_object_new(CRIMSON_TYPE_PACK, NULL);

	g_variant_lookup(fields, "room", "s", &pack->room);
	g_variant_lookup(fields, "key", "s", &pack->key);
	g_variant_lookup(fields, "name", "s", &pack->name);
	g_variant_lookup(fields, "icon", "s", &pack->icon);
	g_variant_lookup(fields, "is-everywhere", "b", &pack->is_everywhere);
	g_variant_lookup(fields, "is-own", "b", &pack->is_own);
	read_images(fields, "stickers", pack->stickers);
	read_images(fields, "emoji", pack->emoji);
	return pack;
}
