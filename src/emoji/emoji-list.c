#include <pango/pangocairo.h>

#include "app/preferences.h"
#include "emoji/emoji-list.h"
#include "session/engine.h"

static struct {
	GThread *loading;
	GPtrArray *groups[EMOJI_GROUPS];
	/* The text of each emoji and of its skin tones, to its Emoji */
	GHashTable *by_text;
} list;


static int measure_emoji(PangoLayout *layout, const char *text) {
	PangoRectangle room;

	pango_layout_set_text(layout, text, -1);
	pango_layout_get_extents(layout, NULL, &room);
	return room.width;
}


/* A font that lacks an emoji made of several shows each of them, side by side */
static gboolean can_show(PangoLayout *layout, const char *text, int width) {
	return measure_emoji(layout, text) < width * 3 / 2 && pango_layout_get_unknown_glyphs_count(layout) == 0;
}


/* The list lasts as long as the app, so nothing frees its emoji */
static void add_emoji(GPtrArray *group, Emoji *emoji) {
	g_ptr_array_add(group, emoji);
	g_hash_table_insert(list.by_text, emoji->text, emoji);
	for (char **tone = emoji->tones; *tone; tone++) {
		if (g_str_equal(*tone, emoji->text))
			continue;
		Emoji *toned = g_new(Emoji, 1);
		*toned = *emoji;
		toned->text = *tone;
		g_hash_table_insert(list.by_text, toned->text, toned);
	}
}


static gpointer load_list(gpointer data) {
	g_autoptr(GVariant) groups = emoji_list();
	g_autoptr(PangoContext) fonts = pango_font_map_create_context(pango_cairo_font_map_get_default());
	g_autoptr(PangoLayout) layout = pango_layout_new(fonts);
	int width = measure_emoji(layout, "🙂");

	list.by_text = g_hash_table_new(g_str_hash, g_str_equal);
	for (guint index = 0; index < EMOJI_GROUPS; index++) {
		g_autoptr(GVariant) group = g_variant_get_child_value(groups, index);
		GVariantIter iter;
		Emoji emoji = {0};
		list.groups[index] = g_ptr_array_new();
		g_variant_iter_init(&iter, group);
		while (g_variant_iter_next(&iter, "(ssss^as)", &emoji.text, &emoji.name, &emoji.codes, &emoji.words,
			&emoji.tones)) {
			if (can_show(layout, emoji.text, width)) {
				add_emoji(list.groups[index], g_memdup2(&emoji, sizeof emoji));
				continue;
			}
			g_free(emoji.text);
			g_free(emoji.name);
			g_free(emoji.codes);
			g_free(emoji.words);
			g_strfreev(emoji.tones);
		}
	}
	return NULL;
}


void start_emoji_list(void) {
	if (!list.loading && !list.by_text)
		list.loading = g_thread_new("emoji-list", load_list, NULL);
}


static void wait_for_list(void) {
	start_emoji_list();
	if (list.loading)
		g_thread_join(g_steal_pointer(&list.loading));
}


const GPtrArray *get_emoji_group(guint group) {
	wait_for_list();
	return list.groups[group];
}


gboolean matches_emoji(const Emoji *emoji, const char *search) {
	return g_str_match_string(search, emoji->name, TRUE) || g_str_match_string(search, emoji->codes, TRUE)
		|| g_str_match_string(search, emoji->words, TRUE);
}


static gboolean has_whole_words(const char *text, const char *const *words) {
	g_auto(GStrv) held = g_str_tokenize_and_fold(text, NULL, NULL);

	while (*words && g_strv_contains((const char *const *)held, *words))
		words++;
	return !*words;
}


/* Those with the word in their name or as their code come first, then those that it only describes, and last those with a
 * longer word */
GPtrArray *find_emoji(const char *search) {
	g_auto(GStrv) words = g_str_tokenize_and_fold(search, NULL, NULL);
	const char *const *typed = (const char *const *)words;
	GPtrArray *found = g_ptr_array_new();
	g_autoptr(GPtrArray) described = g_ptr_array_new(), begun = g_ptr_array_new();

	wait_for_list();
	for (guint group = 0; group < EMOJI_GROUPS; group++) {
		for (guint index = 0; index < list.groups[group]->len; index++) {
			Emoji *emoji = g_ptr_array_index(list.groups[group], index);
			if (!matches_emoji(emoji, search))
				continue;
			gboolean is_named = has_whole_words(emoji->name, typed) || has_whole_words(emoji->codes, typed);
			g_ptr_array_add(is_named ? found : has_whole_words(emoji->words, typed) ? described : begun, emoji);
		}
	}
	g_ptr_array_extend(found, described, NULL, NULL);
	g_ptr_array_extend(found, begun, NULL, NULL);
	return found;
}


const Emoji *get_emoji(const char *text) {
	wait_for_list();
	return g_hash_table_lookup(list.by_text, text);
}


const Emoji *get_toned_emoji(const Emoji *emoji) {
	int tone = get_preferences()->skin_tone;

	return tone != NO_SKIN_TONE && emoji->tones[0] ? get_emoji(emoji->tones[tone]) : emoji;
}


/* Signs alone find nothing but a code that has them, so a typed smiley such as :-D stays as it is */
EmojiMatch match_emoji_code(const Emoji *emoji, const char *typed) {
	size_t length = strlen(typed);
	EmojiMatch best = EMOJI_MATCHES;

	for (const char *code = emoji->codes; *code; code += strspn(code, " ")) {
		code += *code == ':';
		if (g_ascii_strncasecmp(code, typed, length) == 0) {
			if (strchr(" :", code[length]))
				return EMOJI_WHOLE_CODE;
			best = EMOJI_CODE_START;
		}
		code += strcspn(code, " ");
	}
	if (best == EMOJI_MATCHES && g_unichar_isalnum(g_utf8_get_char(typed)) && matches_emoji(emoji, typed))
		return EMOJI_WORD_START;
	return best;
}


char *write_emoji_code(const Emoji *emoji) {
	if (emoji->picture)
		return g_strdup(emoji->text);
	return emoji->codes[0] ? g_strdup_printf(":%.*s:", (int)strcspn(emoji->codes, " "), emoji->codes) : NULL;
}


char *describe_emoji(const Emoji *emoji) {
	g_autofree char *code = write_emoji_code(emoji);

	return code ? g_strdup_printf("%s\n%s", code, emoji->name) : g_strdup(emoji->name);
}
