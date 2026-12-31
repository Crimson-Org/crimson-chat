#include "emoji/emoji-list.h"
#include "emoji/pack-sections.h"
#include "lang/en.h"


static const GPtrArray *get_images(const PackSections *sections, const CrimsonPack *pack) {
	return sections->is_for_emoji ? pack->emoji : pack->stickers;
}


const GPtrArray *get_pack_images(const PackSections *sections, guint index) {
	return get_images(sections, g_ptr_array_index(sections->packs, index));
}


void add_pack_sections(PackSections *sections, GArray *added) {
	const GPtrArray *offered = get_packs(sections->session, sections->room_id);

	g_clear_pointer(&sections->packs, g_ptr_array_unref);
	sections->packs = g_ptr_array_new_with_free_func(g_object_unref);
	for (guint index = 0; index < offered->len; index++) {
		CrimsonPack *pack = g_ptr_array_index(offered, index);
		if (get_images(sections, pack)->len == 0)
			continue;
		TileSection section = {.title = pack->name, .picture = pack->icon, .switch_text = TEXT_USE_EVERYWHERE,
			.is_on = pack->is_everywhere};
		if (pack->is_own)
			section = (TileSection){.title = pack->name, .icon = "starred-symbolic"};
		g_ptr_array_add(sections->packs, g_object_ref(pack));
		g_array_append_val(added, section);
	}
}


void switch_pack(PackSections *sections, guint index, gboolean is_everywhere) {
	set_pack_everywhere(sections->session, g_ptr_array_index(sections->packs, index), is_everywhere);
}


GPtrArray *make_custom_emoji(const GPtrArray *images) {
	static char *no_tones[] = {NULL}, no_words[] = "";
	GPtrArray *custom = g_ptr_array_new_full(images->len, g_free);

	for (guint index = 0; index < images->len; index++) {
		const CrimsonSticker *image = g_ptr_array_index(images, index);
		Emoji *emoji = g_new(Emoji, 1);
		*emoji = (Emoji){
			.text = image->code,
			.name = image->name,
			.codes = image->code,
			.words = no_words,
			.tones = no_tones,
			.picture = image->picture,
			.whole = image->whole,
		};
		g_ptr_array_add(custom, emoji);
	}
	return custom;
}
