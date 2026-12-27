#include <adwaita.h>

#include "emoji/sticker-tile.h"
#include "emoji/tile-preview.h"

/* A popover always lies over its window. So the layer shows a live picture of it to darken, while the popover itself fades
 * away and goes on to follow the pointer */
typedef struct {
	GtkWidget *host, *under, *panel, *picture, *front;
	AdwAnimation *fade;
	gboolean is_open;
} PreviewLayer;


static PreviewLayer *find_layer(GtkWidget *widget) {
	PreviewLayer *layer = NULL;

	for (; widget && !layer; widget = gtk_widget_get_parent(widget))
		layer = g_object_get_data(G_OBJECT(widget), "preview-layer");
	return layer;
}


static void free_layer(gpointer data) {
	PreviewLayer *layer = data;

	g_object_unref(layer->fade);
	g_free(layer);
}


static void follow_fade(AdwAnimation *fade, PreviewLayer *layer) {
	if (layer->is_open)
		return;
	gtk_widget_set_visible(layer->under, FALSE);
	gtk_widget_set_visible(layer->front, FALSE);
	gtk_picture_set_paintable(GTK_PICTURE(layer->picture), NULL);
	adw_bin_set_child(ADW_BIN(layer->front), NULL);
}


/* Puts the picture of what is in the popover where that lies over the window */
static void show_panel(PreviewLayer *layer, GtkWidget *popover) {
	GtkWidget *content = gtk_popover_get_child(GTK_POPOVER(popover)), *box = gtk_widget_get_parent(content);
	g_autoptr(GdkPaintable) live = gtk_widget_paintable_new(content);
	GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(popover));
	double x, y, window_x, window_y;
	graphene_rect_t bounds;

	if (!gtk_widget_compute_bounds(box, popover, &bounds))
		return;
	gtk_native_get_surface_transform(GTK_NATIVE(popover), &x, &y);
	gtk_native_get_surface_transform(GTK_NATIVE(gtk_widget_get_root(popover)), &window_x, &window_y);
	for (; GDK_IS_POPUP(surface); surface = gdk_popup_get_parent(GDK_POPUP(surface))) {
		x += gdk_popup_get_position_x(GDK_POPUP(surface));
		y += gdk_popup_get_position_y(GDK_POPUP(surface));
	}
	gtk_picture_set_paintable(GTK_PICTURE(layer->picture), live);
	gtk_widget_set_size_request(layer->panel, (int)bounds.size.width, (int)bounds.size.height);
	gtk_fixed_move(GTK_FIXED(layer->under), layer->panel, x - window_x + bounds.origin.x, y - window_y + bounds.origin.y);
	gtk_widget_set_visible(layer->under, TRUE);
}


static void fade_front(PreviewLayer *layer, GtkWidget *popover, gboolean is_open) {
	if (layer->is_open == is_open)
		return;
	layer->is_open = is_open;
	if (is_open) {
		show_panel(layer, popover);
		gtk_widget_add_css_class(popover, "invisible");
	} else {
		gtk_widget_remove_css_class(popover, "invisible");
	}
	gtk_widget_set_visible(layer->front, TRUE);
	adw_timed_animation_set_value_from(ADW_TIMED_ANIMATION(layer->fade), gtk_widget_get_opacity(layer->front));
	adw_timed_animation_set_value_to(ADW_TIMED_ANIMATION(layer->fade), is_open ? 1 : 0);
	adw_animation_play(layer->fade);
}


/* The picture fills what the margins leave it, whatever size it has */
static GtkWidget *create_content(PreviewLayer *layer, MediaCache *media, const TilePreview *preview) {
	const int EDGE = 24;
	GtkWidget *content;

	if (preview->text) {
		content = gtk_label_new(preview->text);
		gtk_widget_add_css_class(content, "preview-emoji");
		return content;
	}
	int beside = MAX(EDGE, (gtk_widget_get_width(layer->host) - preview->side) / 2);
	int above = MAX(EDGE, (gtk_widget_get_height(layer->host) - preview->side) / 2);
	content = create_sticker_tile();
	gtk_widget_set_margin_start(content, beside);
	gtk_widget_set_margin_end(content, beside);
	gtk_widget_set_margin_top(content, above);
	gtk_widget_set_margin_bottom(content, above);
	show_media_over(media, get_tile_picture(content), preview->whole, preview->picture);
	return content;
}


void show_tile_preview(GtkWidget *popover, MediaCache *media, const TilePreview *preview) {
	PreviewLayer *layer = find_layer(popover);

	if (!layer)
		return;
	adw_bin_set_child(ADW_BIN(layer->front), create_content(layer, media, preview));
	fade_front(layer, popover, TRUE);
}


void fade_tile_preview(GtkWidget *popover) {
	PreviewLayer *layer = find_layer(popover);

	if (layer)
		fade_front(layer, popover, FALSE);
}


GtkWidget *create_preview_layer(GtkWidget *content) {
	const guint FADE_MILLISECONDS = 150;
	PreviewLayer *layer = g_new0(PreviewLayer, 1);

	layer->host = gtk_overlay_new();
	layer->under = gtk_fixed_new();
	layer->panel = adw_bin_new();
	layer->picture = gtk_picture_new();
	layer->front = adw_bin_new();
	gtk_widget_add_css_class(layer->panel, "preview-panel");
	adw_bin_set_child(ADW_BIN(layer->panel), layer->picture);
	gtk_fixed_put(GTK_FIXED(layer->under), layer->panel, 0, 0);
	gtk_widget_set_visible(layer->under, FALSE);
	gtk_widget_set_can_target(layer->under, FALSE);
	gtk_widget_add_css_class(layer->front, "preview-front");
	gtk_widget_set_opacity(layer->front, 0);
	gtk_widget_set_visible(layer->front, FALSE);
	gtk_widget_set_can_target(layer->front, FALSE);
	gtk_overlay_set_child(GTK_OVERLAY(layer->host), content);
	gtk_overlay_add_overlay(GTK_OVERLAY(layer->host), layer->under);
	gtk_overlay_add_overlay(GTK_OVERLAY(layer->host), layer->front);
	layer->fade = adw_timed_animation_new(layer->front, 0, 1, FADE_MILLISECONDS,
		adw_property_animation_target_new(G_OBJECT(layer->front), "opacity"));
	g_signal_connect(layer->fade, "done", G_CALLBACK(follow_fade), layer);
	g_object_set_data_full(G_OBJECT(layer->host), "preview-layer", layer, free_layer);
	return layer->host;
}
