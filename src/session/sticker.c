#include "session/sticker.h"

G_DEFINE_FINAL_TYPE(CrimsonSticker, crimson_sticker, G_TYPE_OBJECT)


static void finalize_sticker(GObject *object) {
	CrimsonSticker *sticker = CRIMSON_STICKER(object);
	g_free(sticker->code);
	g_free(sticker->name);
	g_free(sticker->picture);
	g_free(sticker->whole);
	G_OBJECT_CLASS(crimson_sticker_parent_class)->finalize(object);
}


static void crimson_sticker_class_init(CrimsonStickerClass *class) {
	G_OBJECT_CLASS(class)->finalize = finalize_sticker;
}


static void crimson_sticker_init(CrimsonSticker *sticker) {
}


CrimsonSticker *crimson_sticker_new(GVariant *fields) {
	CrimsonSticker *sticker = g_object_new(CRIMSON_TYPE_STICKER, NULL);

	g_variant_lookup(fields, "code", "s", &sticker->code);
	g_variant_lookup(fields, "name", "s", &sticker->name);
	g_variant_lookup(fields, "picture", "s", &sticker->picture);
	g_variant_lookup(fields, "whole", "s", &sticker->whole);
	g_variant_lookup(fields, "is-adding", "b", &sticker->is_adding);
	return sticker;
}
