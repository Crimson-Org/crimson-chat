#include <adwaita.h>

#include "emoji/pack-sections.h"
#include "emoji/sticker-page.h"
#include "emoji/sticker-tile.h"
#include "lang/en.h"
#include "widgets/picture-dialog.h"

#define OWN_SECTION 0
#define FIRST_PACK 1

typedef struct {
	Session *session;
	MediaCache *media;
	TileGrid *grid;
	/* Keeps the user's own stickers of the grid while the session replaces them */
	GPtrArray *own;
	PackSections packs;
	PagePicked picked;
	gpointer data;
} StickerPage;


static void add_sections(GArray *sections, gpointer data) {
	StickerPage *page = data;
	TileSection own = {.title = TEXT_MY_STICKERS, .icon = "starred-symbolic"};

	g_array_append_val(sections, own);
	add_pack_sections(&page->packs, sections);
	g_array_index(sections, TileSection, OWN_SECTION).is_untitled = page->packs.packs->len == 0;
}


static void switch_section(int section, gboolean is_on, gpointer data) {
	StickerPage *page = data;

	switch_pack(&page->packs, (guint)(section - FIRST_PACK), is_on);
}


/* What a search finds shows together, whichever pack has it */
static void add_stickers(const GPtrArray *stickers, const char *search, GPtrArray *found) {
	for (guint index = 0; index < stickers->len; index++) {
		CrimsonSticker *sticker = g_ptr_array_index(stickers, index);
		if (g_str_match_string(search, sticker->name, TRUE))
			g_ptr_array_add(found, sticker);
	}
}


static void list_stickers(TileGrid *grid, const char *search, gpointer data) {
	StickerPage *page = data;
	g_autoptr(GPtrArray) last = page->own, found = g_ptr_array_new();

	page->own = copy_stickers(page->session->stickers);
	if (search[0]) {
		add_stickers(page->own, search, found);
		for (guint pack = 0; pack < page->packs.packs->len; pack++)
			add_stickers(get_pack_images(&page->packs, pack), search, found);
		add_tiles(grid, NO_SECTION, found);
		return;
	}
	add_tiles(grid, OWN_SECTION, page->own);
	for (guint pack = 0; pack < page->packs.packs->len; pack++)
		add_tiles(grid, FIRST_PACK + (int)pack, get_pack_images(&page->packs, pack));
}


static void fill_sticker(GtkWidget *button, GtkWidget *content, gpointer tile, gpointer data) {
	StickerPage *page = data;

	show_sticker_tile(page->media, button, content, tile);
}


static void pick_sticker(GtkWidget *button, gpointer tile, gboolean is_click, gpointer data) {
	StickerPage *page = data;
	const CrimsonSticker *sticker = tile;

	if (!sticker->is_adding)
		page->picked(page->grid, sticker->code, is_click, page->data);
}


static void follow_stickers(GListModel *stickers, guint position, guint removed, guint added, GtkWidget *grid) {
	StickerPage *page = g_object_get_data(G_OBJECT(grid), "sticker-page");

	if (gtk_widget_get_mapped(grid))
		list_tiles_again(page->grid);
}


static void click_remove(GtkButton *button, StickerPage *page) {
	g_autoptr(CrimsonSticker) sticker = g_object_ref(g_object_get_data(G_OBJECT(button), "sticker"));

	gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER)));
	remove_sticker(page->session, sticker);
}


static void ask_to_remove(GtkWidget *button, gpointer tile, gboolean is_click, gpointer data) {
	StickerPage *page = data;
	CrimsonSticker *sticker = tile;
	GtkWidget *popover, *remove;

	/* Only the user's own can go */
	if (sticker->is_adding || !g_ptr_array_find(page->own, sticker, NULL))
		return;
	popover = gtk_popover_new();
	remove = gtk_button_new_with_label(TEXT_REMOVE_STICKER);
	gtk_widget_add_css_class(remove, "flat");
	g_object_set_data_full(G_OBJECT(remove), "sticker", g_object_ref(sticker), g_object_unref);
	g_signal_connect(remove, "clicked", G_CALLBACK(click_remove), page);
	gtk_popover_set_child(GTK_POPOVER(popover), remove);
	open_over_tile(page->grid, button, popover);
}


/* The panel closed for the dialog, and comes back to show the new sticker */
static void use_chosen_picture(GObject *dialog, GAsyncResult *result, gpointer data) {
	StickerPage *page = data;
	g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(dialog), result, NULL);
	g_autofree char *path = file ? g_file_get_path(file) : NULL;

	if (path) {
		add_sticker_file(page->session, path);
		gtk_menu_button_popup(GTK_MENU_BUTTON(gtk_widget_get_ancestor(get_tile_grid_widget(page->grid),
			GTK_TYPE_MENU_BUTTON)));
	} else if (file) {
		send_notice(page->session, TEXT_FILE_UNREADABLE);
	}
}


static void click_add(GtkButton *button, StickerPage *page) {
	/* Those that the engine reads */
	static const char *const KINDS[] = {"image/png", "image/jpeg", "image/webp", "image/gif", "image/tiff"};
	g_autoptr(GtkFileFilter) pictures = gtk_file_filter_new();

	for (guint index = 0; index < G_N_ELEMENTS(KINDS); index++)
		gtk_file_filter_add_mime_type(pictures, KINDS[index]);
	gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER)));
	ask_for_picture(GTK_WIDGET(button), pictures, use_chosen_picture, page);
}


static GtkWidget *create_add_button(StickerPage *page) {
	GtkWidget *add = gtk_button_new(), *content = adw_button_content_new();

	adw_button_content_set_icon_name(ADW_BUTTON_CONTENT(content), "list-add-symbolic");
	adw_button_content_set_label(ADW_BUTTON_CONTENT(content), TEXT_ADD_STICKER);
	gtk_button_set_child(GTK_BUTTON(add), content);
	gtk_widget_add_css_class(add, "flat");
	gtk_widget_set_focus_on_click(add, FALSE);
	g_signal_connect(add, "clicked", G_CALLBACK(click_add), page);
	return add;
}


static void free_page(gpointer data) {
	StickerPage *page = data;

	g_ptr_array_unref(page->own);
	g_clear_pointer(&page->packs.packs, g_ptr_array_unref);
	g_free(page);
}


static const char *describe_empty(gboolean is_search, gpointer data) {
	return is_search ? TEXT_NO_STICKERS_FOUND : TEXT_NO_STICKERS;
}


GtkWidget *create_sticker_page(Session *session, MediaCache *media, PagePicked picked, gpointer data) {
	const TileKind KIND = {.columns = 4, .css_class = "sticker", .search_hint = TEXT_SEARCH_STICKERS,
		.describe_empty = describe_empty, .add_sections = add_sections, .list = list_stickers, .create = create_sticker_tile,
		.fill = fill_sticker, .pick = pick_sticker, .ask = ask_to_remove, .preview = preview_sticker,
		.switch_section = switch_section};
	StickerPage *page = g_new0(StickerPage, 1);

	page->session = session;
	page->media = media;
	page->picked = picked;
	page->data = data;
	page->own = g_ptr_array_new();
	page->packs = (PackSections){.session = session};
	page->grid = create_tile_grid(&KIND, media, page);
	add_tile_action(page->grid, create_add_button(page));
	GtkWidget *grid = get_tile_grid_widget(page->grid);
	g_object_set_data_full(G_OBJECT(grid), "sticker-page", page, free_page);
	g_signal_connect_object(session->stickers, "items-changed", G_CALLBACK(follow_stickers), grid, 0);
	return grid;
}
