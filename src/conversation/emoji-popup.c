#include "common/widgets/spacing.h"
#include "conversation/emoji-popup.h"
#include "emoji/emoji-list.h"
#include "emoji/pack-sections.h"

#define MOST_OFFERS 8

typedef struct {
	Session *session;
	MediaCache *media;
	const char *room_id;
} EmojiSource;


static GtkWidget *create_offer(EmojiSource *source, const Emoji *emoji) {
	const int LONGEST_NAME = 24;
	g_autofree char *code = write_emoji_code(emoji);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkWidget *name = gtk_label_new(emoji->name), *symbol;

	if (emoji->picture) {
		symbol = create_icon_picture(source->media, emoji->picture);
	} else {
		symbol = gtk_label_new(emoji->text);
		gtk_widget_add_css_class(symbol, "emoji-offer");
	}
	gtk_box_append(GTK_BOX(box), symbol);
	if (code)
		gtk_box_append(GTK_BOX(box), gtk_label_new(code));
	gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
	gtk_label_set_max_width_chars(GTK_LABEL(name), LONGEST_NAME);
	gtk_widget_add_css_class(name, "dim-label");
	gtk_box_append(GTK_BOX(box), name);
	return box;
}


static void offer(WordPopup *popup, EmojiSource *source, const Emoji *emoji, gboolean is_whole) {
	if (count_words(popup) < MOST_OFFERS)
		add_word(popup, create_offer(source, emoji), emoji->text, is_whole);
}


static void offer_recent(WordPopup *popup, EmojiSource *source) {
	for (char **text = source->session->recent_emoji; text && *text; text++) {
		const Emoji *emoji = get_emoji(*text);
		if (emoji)
			offer(popup, source, emoji, FALSE);
	}
	if (count_words(popup) > 0)
		return;
	/* A new user has sent none yet */
	const GPtrArray *smileys = get_emoji_group(0);
	for (guint index = 0; index < MIN(smileys->len, MOST_OFFERS); index++)
		offer(popup, source, g_ptr_array_index(smileys, index), FALSE);
}


static void sort_out(const GPtrArray *emoji, const char *typed, GPtrArray *matches[EMOJI_MATCHES]) {
	for (guint index = 0; index < emoji->len; index++) {
		EmojiMatch match = match_emoji_code(g_ptr_array_index(emoji, index), typed);
		if (match != EMOJI_MATCHES)
			g_ptr_array_add(matches[match], g_ptr_array_index(emoji, index));
	}
}


/* Those of the packs come before those of Unicode that match as well, so the name of a custom emoji means that one */
static void offer_found(WordPopup *popup, EmojiSource *source, const char *typed) {
	const GPtrArray *packs = get_packs(source->session, source->room_id);
	g_autoptr(GPtrArray) custom = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
	GPtrArray *matches[EMOJI_MATCHES];

	for (int match = 0; match < EMOJI_MATCHES; match++)
		matches[match] = g_ptr_array_new();
	for (guint pack = 0; pack < packs->len; pack++) {
		const CrimsonPack *offered = g_ptr_array_index(packs, pack);
		GPtrArray *emoji = make_custom_emoji(offered->emoji);
		g_ptr_array_add(custom, emoji);
		sort_out(emoji, typed, matches);
	}
	for (guint group = 0; group < EMOJI_GROUPS; group++)
		sort_out(get_emoji_group(group), typed, matches);
	for (int match = 0; match < EMOJI_MATCHES; match++) {
		for (guint index = 0; index < matches[match]->len; index++)
			offer(popup, source, get_toned_emoji(g_ptr_array_index(matches[match], index)), match == EMOJI_WHOLE_CODE);
		g_ptr_array_unref(matches[match]);
	}
}


static void list_offers(WordPopup *popup, const char *typed, gpointer data) {
	clear_words(popup);
	if (typed[0])
		offer_found(popup, data, typed);
	else
		offer_recent(popup, data);
	show_words(popup);
}


WordPopup *create_emoji_popup(Session *session, MediaCache *media, GtkTextView *field, const char *room_id) {
	static const WordKind KIND = {.mark = ':', .letters_to_choose = 2, .list = list_offers};
	EmojiSource *source = g_new(EmojiSource, 1);

	*source = (EmojiSource){session, media, room_id};
	WordPopup *popup = create_word_popup(&KIND, field, source);
	g_object_set_data_full(G_OBJECT(get_word_popover(popup)), "emoji-source", source, g_free);
	return popup;
}
