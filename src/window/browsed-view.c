#include <adwaita.h>

#include "common/widgets/loading.h"
#include "window/browsed-view.h"

typedef struct {
	Session *session;
	GListModel *messages;
	GtkWidget *pages;
	GtkAdjustment *scroll;
	guint shown;
} BrowsedView;


static void load_near_end(BrowsedView *view) {
	const double SCREENS_AHEAD = 1.0;
	double page = gtk_adjustment_get_page_size(view->scroll);
	double below = gtk_adjustment_get_upper(view->scroll) - gtk_adjustment_get_value(view->scroll) - page;

	if (gtk_widget_get_mapped(view->pages) && !view->session->has_all_browsed && below <= page * SCREENS_AHEAD)
		browse_more(view->session);
}


static void follow_scroll(GtkAdjustment *scroll, BrowsedView *view) {
	load_near_end(view);
}


static void follow_map(GtkWidget *pages, BrowsedView *view) {
	load_near_end(view);
}


static gboolean load_after_layout(gpointer pages) {
	load_near_end(g_object_get_data(G_OBJECT(pages), "browsed-view"));
	return G_SOURCE_REMOVE;
}


/* A view that grew asks for more once its new rows have their height, which the drawing of the frame gives them */
static void follow_browsed(GListModel *browsed, guint position, guint removed, guint added, GtkWidget *pages) {
	BrowsedView *view = g_object_get_data(G_OBJECT(pages), "browsed-view");
	guint count = g_list_model_get_n_items(view->messages);
	gboolean has_grown = count > view->shown;

	view->shown = count;
	gtk_stack_set_visible_child_name(GTK_STACK(pages), count > 0 ? "list"
		: view->session->has_all_browsed ? "none" : "loading");
	if (has_grown)
		g_idle_add_full(G_PRIORITY_LOW, load_after_layout, g_object_ref(pages), g_object_unref);
	else
		load_near_end(view);
}


static void free_view(gpointer data) {
	BrowsedView *view = data;

	g_signal_handlers_disconnect_by_data(view->scroll, view);
	g_object_unref(view->messages);
	g_object_unref(view->scroll);
	g_free(view);
}


GtkWidget *create_browsed_view(Session *session, GListModel *messages, GtkWidget *scroller, const char *none) {
	BrowsedView *view = g_new0(BrowsedView, 1);
	GtkWidget *pages = gtk_stack_new();
	GtkWidget *spinner = create_loading_spinner();
	GtkWidget *empty = adw_status_page_new();

	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
	adw_status_page_set_title(ADW_STATUS_PAGE(empty), none);
	gtk_widget_add_css_class(empty, "compact");
	gtk_stack_add_named(GTK_STACK(pages), spinner, "loading");
	gtk_stack_add_named(GTK_STACK(pages), scroller, "list");
	gtk_stack_add_named(GTK_STACK(pages), empty, "none");
	view->session = session;
	view->messages = g_object_ref(messages);
	view->pages = pages;
	view->scroll = g_object_ref(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)));
	g_object_set_data_full(G_OBJECT(pages), "browsed-view", view, free_view);
	g_signal_connect_object(session->browsed, "items-changed", G_CALLBACK(follow_browsed), pages, G_CONNECT_DEFAULT);
	g_signal_connect(view->scroll, "value-changed", G_CALLBACK(follow_scroll), view);
	g_signal_connect(view->scroll, "changed", G_CALLBACK(follow_scroll), view);
	g_signal_connect(pages, "map", G_CALLBACK(follow_map), view);
	return pages;
}
