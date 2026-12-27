#include "common/widgets/loading.h"
#include "emoji/sticker-tile.h"


GtkWidget *create_sticker_tile(void) {
	const float MIDDLE = 0.5f;
	GtkWidget *overlay = gtk_overlay_new(), *picture = gtk_picture_new();
	/* The box of the picture takes its shape, so its round corners are the picture's own */
	GtkWidget *frame = gtk_aspect_frame_new(MIDDLE, MIDDLE, 1, TRUE);

	gtk_widget_set_overflow(picture, GTK_OVERFLOW_HIDDEN);
	gtk_aspect_frame_set_child(GTK_ASPECT_FRAME(frame), picture);
	gtk_overlay_set_child(GTK_OVERLAY(overlay), frame);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), create_loading_spinner());
	gtk_widget_set_visible(gtk_widget_get_last_child(overlay), FALSE);
	return overlay;
}


GtkWidget *get_tile_picture(GtkWidget *tile) {
	return gtk_aspect_frame_get_child(GTK_ASPECT_FRAME(gtk_overlay_get_child(GTK_OVERLAY(tile))));
}


void show_sticker_tile(MediaCache *media, GtkWidget *button, GtkWidget *tile, const CrimsonSticker *sticker) {
	GtkWidget *picture = get_tile_picture(tile), *spinner = gtk_widget_get_last_child(tile);
	gboolean is_adding = sticker && sticker->is_adding;

	show_cached_media(media, picture, sticker ? sticker->picture : "");
	gtk_widget_set_opacity(picture, is_adding ? 0.3 : 1);
	gtk_widget_set_visible(spinner, is_adding);
	if (!sticker)
		return;
	gtk_widget_set_tooltip_text(button, sticker->name);
	gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, sticker->name, -1);
}


void preview_sticker(gpointer data, TilePreview *preview) {
	const int SIDE = 480;
	const CrimsonSticker *sticker = data;

	*preview = (TilePreview){.picture = sticker->picture, .whole = sticker->whole, .side = SIDE};
}


GPtrArray *copy_stickers(GListStore *stickers) {
	GPtrArray *copy = g_ptr_array_new_with_free_func(g_object_unref);

	for (guint index = 0; index < g_list_model_get_n_items(G_LIST_MODEL(stickers)); index++)
		g_ptr_array_add(copy, g_list_model_get_item(G_LIST_MODEL(stickers), index));
	return copy;
}
