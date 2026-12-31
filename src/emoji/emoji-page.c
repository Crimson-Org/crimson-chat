#include "app/preferences.h"
#include "common/widgets/spacing.h"
#include "emoji/emoji-list.h"
#include "emoji/emoji-page.h"
#include "emoji/pack-sections.h"
#include "lang/en.h"

#define COLUMNS 8
#define RECENT_SECTION 0
#define FIRST_PACK 1

typedef struct {
	Session *session;
	MediaCache *media;
	TileGrid *grid;
	PagePicked picked;
	gpointer data;
	PackSections packs;
	/* The Emoji of each pack, as a GPtrArray each */
	GPtrArray *custom;
	/* The skin tones opened by a click rather than a key */
	gboolean is_click;
} EmojiPage;


/* The emoji sent last, then the packs, then the groups of Unicode */
static void add_sections(GArray *sections, gpointer data) {
	const TileSection RECENT = {.title = TEXT_EMOJI_RECENT, .icon = "emoji-recent-symbolic", .is_untitled = TRUE};
	const TileSection GROUPS[EMOJI_GROUPS] = {
		{.title = TEXT_EMOJI_SMILEYS, .icon = "emoji-people-symbolic"},
		{.title = TEXT_EMOJI_PEOPLE, .icon = "emoji-body-symbolic"},
		{.title = TEXT_EMOJI_NATURE, .icon = "emoji-nature-symbolic"},
		{.title = TEXT_EMOJI_FOOD, .icon = "emoji-food-symbolic"},
		{.title = TEXT_EMOJI_TRAVEL, .icon = "emoji-travel-symbolic"},
		{.title = TEXT_EMOJI_ACTIVITIES, .icon = "emoji-activities-symbolic"},
		{.title = TEXT_EMOJI_OBJECTS, .icon = "emoji-objects-symbolic"},
		{.title = TEXT_EMOJI_SYMBOLS, .icon = "emoji-symbols-symbolic"},
		{.title = TEXT_EMOJI_FLAGS, .icon = "emoji-flags-symbolic"},
	};
	EmojiPage *page = data;

	g_array_append_val(sections, RECENT);
	g_ptr_array_set_size(page->custom, 0);
	if (page->media)
		add_pack_sections(&page->packs, sections);
	for (guint pack = 0; page->packs.packs && pack < page->packs.packs->len; pack++)
		g_ptr_array_add(page->custom, make_custom_emoji(get_pack_images(&page->packs, pack)));
	g_array_append_vals(sections, GROUPS, EMOJI_GROUPS);
}


/* They keep the skin tone they were sent in */
static void add_recent(EmojiPage *page) {
	const guint MOST_RECENT = 4 * COLUMNS;
	g_autoptr(GPtrArray) recent = g_ptr_array_new();

	for (char **text = page->session->recent_emoji; text && *text && recent->len < MOST_RECENT; text++) {
		const Emoji *emoji = get_emoji(*text);
		if (emoji)
			g_ptr_array_add(recent, (gpointer)emoji);
	}
	add_tiles(page->grid, RECENT_SECTION, recent);
}


/* In the user's own skin tone */
static void add_emoji(EmojiPage *page, int section, const GPtrArray *emoji) {
	g_autoptr(GPtrArray) toned = g_ptr_array_sized_new(emoji->len);

	for (guint index = 0; index < emoji->len; index++)
		g_ptr_array_add(toned, (gpointer)get_toned_emoji(g_ptr_array_index(emoji, index)));
	add_tiles(page->grid, section, toned);
}


/* The custom ones come first, since few chats have them and Unicode has something for any word */
static void add_found(EmojiPage *page, const char *search) {
	g_autoptr(GPtrArray) found = g_ptr_array_new(), unicode = find_emoji(search);

	for (guint pack = 0; pack < page->custom->len; pack++) {
		const GPtrArray *emoji = g_ptr_array_index(page->custom, pack);
		for (guint index = 0; index < emoji->len; index++)
			if (matches_emoji(g_ptr_array_index(emoji, index), search))
				g_ptr_array_add(found, g_ptr_array_index(emoji, index));
	}
	g_ptr_array_extend(found, unicode, NULL, NULL);
	add_emoji(page, NO_SECTION, found);
}


static void list_emoji(TileGrid *grid, const char *search, gpointer data) {
	EmojiPage *page = data;
	int first_group = FIRST_PACK + (int)page->custom->len;

	if (search[0]) {
		add_found(page, search);
		return;
	}
	add_recent(page);
	for (guint pack = 0; pack < page->custom->len; pack++)
		add_emoji(page, FIRST_PACK + (int)pack, g_ptr_array_index(page->custom, pack));
	for (guint group = 0; group < EMOJI_GROUPS; group++)
		add_emoji(page, first_group + (int)group, get_emoji_group(group));
}


static void switch_section(int section, gboolean is_on, gpointer data) {
	EmojiPage *page = data;

	switch_pack(&page->packs, (guint)(section - FIRST_PACK), is_on);
}


static GtkWidget *create_emoji(void) {
	GtkWidget *overlay = gtk_overlay_new(), *picture = gtk_picture_new();

	gtk_overlay_set_child(GTK_OVERLAY(overlay), gtk_label_new(NULL));
	gtk_widget_set_margin_start(picture, SPACING_SNUG);
	gtk_widget_set_margin_end(picture, SPACING_SNUG);
	gtk_widget_set_margin_top(picture, SPACING_SNUG);
	gtk_widget_set_margin_bottom(picture, SPACING_SNUG);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), picture);
	return overlay;
}


static void fill_emoji(GtkWidget *button, GtkWidget *overlay, gpointer tile, gpointer data) {
	EmojiPage *page = data;
	const Emoji *emoji = tile;
	GtkWidget *label = gtk_overlay_get_child(GTK_OVERLAY(overlay)), *picture = gtk_widget_get_last_child(overlay);

	if (page->media)
		show_cached_media(page->media, picture, emoji && emoji->picture ? emoji->picture : "");
	if (!emoji)
		return;
	g_autofree char *description = describe_emoji(emoji);
	gtk_label_set_text(GTK_LABEL(label), emoji->picture ? "" : emoji->text);
	gtk_widget_set_tooltip_text(button, description);
	gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, emoji->name, -1);
}


static void preview_emoji(gpointer tile, TilePreview *preview) {
	const int SIDE = 160;
	const Emoji *emoji = tile;

	*preview = (TilePreview){emoji->picture ? NULL : emoji->text, emoji->picture, emoji->whole, SIDE};
}


static void choose_skin_tone(EmojiPage *page, int tone) {
	if (get_preferences()->skin_tone == tone)
		return;
	get_preferences()->skin_tone = tone;
	save_preferences();
	list_tiles_again(page->grid);
}


static void click_tone(GtkButton *button, EmojiPage *page) {
	g_autofree char *toned = g_strdup(gtk_button_get_label(button));

	choose_skin_tone(page, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "tone")));
	gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER)));
	page->picked(page->grid, toned, page->is_click, page->data);
}


static void ask_for_tone(EmojiPage *page, GtkWidget *button, const Emoji *emoji, gboolean is_click) {
	GtkWidget *popover = gtk_popover_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	for (int tone = 0; tone < SKIN_TONES; tone++) {
		GtkWidget *choice = gtk_button_new_with_label(emoji->tones[tone]);
		g_object_set_data(G_OBJECT(choice), "tone", GINT_TO_POINTER(tone));
		gtk_widget_add_css_class(choice, "flat");
		gtk_widget_add_css_class(choice, "emoji");
		g_signal_connect(choice, "clicked", G_CALLBACK(click_tone), page);
		gtk_box_append(GTK_BOX(box), choice);
	}
	gtk_popover_set_child(GTK_POPOVER(popover), box);
	page->is_click = is_click;
	open_over_tile(page->grid, button, popover);
}


static gboolean has_text(gconstpointer emoji, gconstpointer text) {
	return g_str_equal(((const Emoji *)emoji)->text, text);
}


/* Where My Emoji have the one of this text, whose pack and index the caller gets */
static gboolean find_own(EmojiPage *page, const char *text, guint *pack, guint *index) {
	for (*pack = 0; *pack < page->custom->len; ++*pack)
		if (((CrimsonPack *)g_ptr_array_index(page->packs.packs, *pack))->is_own
			&& g_ptr_array_find_with_equal_func(g_ptr_array_index(page->custom, *pack), text, has_text, index))
			return TRUE;
	return FALSE;
}


/* The tiles show it until they are listed again */
static void remove_own(const char *text, gpointer data) {
	EmojiPage *page = data;
	guint pack, index;

	if (!find_own(page, text, &pack, &index))
		return;
	g_autoptr(CrimsonSticker) sticker = g_object_ref(g_ptr_array_index(get_pack_images(&page->packs, pack), index));
	g_autofree Emoji *emoji = g_ptr_array_steal_index(g_ptr_array_index(page->custom, pack), index);
	remove_emoji(page->session, g_ptr_array_index(page->packs.packs, pack), index);
	list_tiles_again(page->grid);
}


/* A right click offers the skin tones of an emoji, and takes one of the user's own away */
static void ask_about_emoji(GtkWidget *button, gpointer tile, gboolean is_click, gpointer data) {
	EmojiPage *page = data;
	const Emoji *emoji = tile;
	guint pack, index;

	if (emoji->tones[0])
		ask_for_tone(page, button, emoji, is_click);
	else if (find_own(page, emoji->text, &pack, &index))
		offer_over_tile(page->grid, button, TEXT_REMOVE_EMOJI, emoji->text, remove_own, page);
}


/* The first emoji with skin tones asks which one to use from then on */
static void pick_emoji(GtkWidget *button, gpointer tile, gboolean is_click, gpointer data) {
	EmojiPage *page = data;
	const Emoji *emoji = tile;

	if (emoji->tones[0] && get_preferences()->skin_tone == NO_SKIN_TONE)
		ask_for_tone(page, button, emoji, is_click);
	else
		page->picked(page->grid, emoji->text, is_click, page->data);
}


static void free_page(gpointer data) {
	EmojiPage *page = data;

	g_ptr_array_unref(page->custom);
	g_clear_pointer(&page->packs.packs, g_ptr_array_unref);
	g_free(page);
}


static const char *describe_empty(gboolean is_search, gpointer data) {
	return TEXT_NO_EMOJI;
}


GtkWidget *create_emoji_page(Session *session, MediaCache *media, const char *room_id, PagePicked picked, gpointer data) {
	const TileKind KIND = {.columns = COLUMNS, .css_class = "emoji", .search_hint = TEXT_SEARCH_EMOJI,
		.describe_empty = describe_empty, .add_sections = add_sections, .list = list_emoji, .create = create_emoji,
		.fill = fill_emoji, .pick = pick_emoji, .ask = ask_about_emoji, .preview = preview_emoji,
		.switch_section = switch_section};
	EmojiPage *page = g_new0(EmojiPage, 1);

	page->session = session;
	page->media = media;
	page->picked = picked;
	page->data = data;
	page->packs = (PackSections){.session = session, .room_id = room_id, .is_for_emoji = TRUE};
	page->custom = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
	page->grid = create_tile_grid(&KIND, media, page);
	GtkWidget *widget = get_tile_grid_widget(page->grid);
	g_object_set_data_full(G_OBJECT(widget), "emoji-page", page, free_page);
	return widget;
}
