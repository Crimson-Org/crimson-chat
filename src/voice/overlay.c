#include <gdk/wayland/gdkwayland.h>
#include <gtk4-layer-shell.h>

#include "app/preferences.h"
#include "voice/covered-screen.h"
#include "voice/overlay-list.h"
#include "voice/overlay.h"

struct Overlay {
	Session *session;
	/* NULL until the first voice chat */
	GtkWindow *window;
	GtkWidget *list;
	/* The one that a game or another window covers, or NULL */
	GdkMonitor *screen;
};


gboolean has_overlay(void) {
	return GDK_IS_WAYLAND_DISPLAY(gdk_display_get_default()) && gtk_layer_is_supported()
		&& can_find_covered_screen();
}


static void place_at(Overlay *overlay, GtkLayerShellEdge edge, gboolean is_there) {
	gtk_layer_set_anchor(overlay->window, edge, is_there);
	gtk_layer_set_margin(overlay->window, edge, is_there ? get_overlay_distance() : 0);
}


static void place(Overlay *overlay) {
	place_at(overlay, GTK_LAYER_SHELL_EDGE_LEFT, get_overlay_column() == GTK_ALIGN_START);
	place_at(overlay, GTK_LAYER_SHELL_EDGE_RIGHT, get_overlay_column() == GTK_ALIGN_END);
	place_at(overlay, GTK_LAYER_SHELL_EDGE_TOP, get_overlay_line() == GTK_ALIGN_START);
	place_at(overlay, GTK_LAYER_SHELL_EDGE_BOTTOM, get_overlay_line() == GTK_ALIGN_END);
	if (gtk_layer_get_monitor(overlay->window) != overlay->screen)
		gtk_layer_set_monitor(overlay->window, overlay->screen);
}


static void show_window(Overlay *overlay) {
	gboolean is_wanted = get_preferences()->shows_overlay && overlay->session->call.state != CALL_NONE
		&& gtk_widget_get_visible(overlay->list) && overlay->screen;

	if (is_wanted)
		place(overlay);
	gtk_widget_set_visible(GTK_WIDGET(overlay->window), is_wanted);
}


static void follow_list(GtkWidget *list, gpointer data) {
	show_window(data);
}


static void follow_screen(GdkMonitor *screen, gpointer data) {
	Overlay *overlay = data;

	g_set_object(&overlay->screen, screen);
	show_window(overlay);
}


static void let_clicks_through(GtkWidget *window, gpointer data) {
	cairo_region_t *nothing = cairo_region_create();

	gdk_surface_set_input_region(gtk_native_get_surface(GTK_NATIVE(window)), nothing);
	cairo_region_destroy(nothing);
}


static void create_window(Overlay *overlay) {
	overlay->window = GTK_WINDOW(gtk_window_new());
	gtk_widget_add_css_class(GTK_WIDGET(overlay->window), "overlay-window");
	gtk_window_set_decorated(overlay->window, FALSE);
	gtk_layer_init_for_window(overlay->window);
	gtk_layer_set_namespace(overlay->window, "voice-chat");
	gtk_layer_set_layer(overlay->window, GTK_LAYER_SHELL_LAYER_OVERLAY);
	g_signal_connect(overlay->window, "realize", G_CALLBACK(let_clicks_through), NULL);
	overlay->list = create_overlay_list(FALSE, follow_list, overlay);
	gtk_window_set_child(overlay->window, overlay->list);
	watch_covered_screen(follow_screen, overlay);
}


void show_overlay(Overlay *overlay) {
	if (!has_overlay())
		return;
	if (!overlay->window && overlay->session->call.state == CALL_NONE)
		return;
	if (!overlay->window)
		create_window(overlay);
	show_overlay_people(overlay->list, overlay->session->call.talkers);
}


Overlay *create_overlay(Session *session) {
	Overlay *overlay = g_new0(Overlay, 1);

	overlay->session = session;
	return overlay;
}
