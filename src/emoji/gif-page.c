#include "emoji/gif-page.h"
#include "emoji/sticker-tile.h"
#include "lang/en.h"

typedef struct {
	Session *session;
	MediaCache *media;
	TileGrid *grid;
	/* Keeps the GIFs of the grid while the session replaces them */
	GPtrArray *gifs;
	PagePicked picked;
	gpointer data;
} GifPage;


static void add_sections(GArray *sections, gpointer data) {}


static void list_gifs(TileGrid *grid, const char *search, gpointer data) {
	GifPage *page = data;

	find_gifs(page->session, search);
	g_autoptr(GPtrArray) last = page->gifs;
	page->gifs = copy_stickers(page->session->gifs);
	add_tiles(grid, NO_SECTION, page->gifs);
}


static const char *describe_empty(gboolean is_search, gpointer data) {
	GifPage *page = data;

	if (page->session->is_finding_gifs)
		return NULL;
	return page->session->are_gifs_lost ? TEXT_GIFS_LOST : TEXT_NO_GIFS_FOUND;
}


static void show_more(gpointer data) {
	GifPage *page = data;

	find_more_gifs(page->session);
}


static void fill_gif(GtkWidget *button, GtkWidget *content, gpointer tile, gpointer data) {
	GifPage *page = data;

	show_sticker_tile(page->media, button, content, tile);
}


static void pick_gif(GtkWidget *button, gpointer tile, gboolean is_click, gpointer data) {
	GifPage *page = data;
	const CrimsonSticker *gif = tile;

	page->picked(page->grid, gif->code, is_click, page->data);
}


static void follow_gifs(GListModel *gifs, guint position, guint removed, guint added, GtkWidget *grid) {
	GifPage *page = g_object_get_data(G_OBJECT(grid), "gif-page");

	if (gtk_widget_get_mapped(grid))
		list_tiles_again(page->grid);
}


static void free_page(gpointer data) {
	GifPage *page = data;

	g_ptr_array_unref(page->gifs);
	g_free(page);
}


/* The next opening tries again */
static void forget_failure(GtkWidget *grid, GifPage *page) {
	forget_lost_gifs(page->session);
}


GtkWidget *create_gif_page(Session *session, MediaCache *media, PagePicked picked, gpointer data) {
	const TileKind KIND = {.columns = 3, .css_class = "gif", .search_hint = TEXT_SEARCH_GIFS,
		.describe_empty = describe_empty, .add_sections = add_sections, .list = list_gifs, .create = create_sticker_tile,
		.fill = fill_gif, .pick = pick_gif, .preview = preview_sticker,
		.show_more = show_more};
	GifPage *page = g_new0(GifPage, 1);

	*page = (GifPage){.session = session, .media = media, .gifs = g_ptr_array_new(), .picked = picked, .data = data};
	page->grid = create_tile_grid(&KIND, media, page);
	GtkWidget *grid = get_tile_grid_widget(page->grid), *source = gtk_label_new(TEXT_GIF_SOURCE);
	gtk_widget_add_css_class(source, "dim-label");
	gtk_widget_add_css_class(source, "caption");
	add_tile_action(page->grid, source);
	g_object_set_data_full(G_OBJECT(grid), "gif-page", page, free_page);
	g_signal_connect(grid, "unmap", G_CALLBACK(forget_failure), page);
	g_signal_connect_object(session->gifs, "items-changed", G_CALLBACK(follow_gifs), grid, 0);
	return grid;
}
