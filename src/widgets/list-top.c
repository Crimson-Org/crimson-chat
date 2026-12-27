#include "common/widgets/smooth-scroll.h"
#include "widgets/list-top.h"

struct ListTop {
	GtkListView *view;
	GListModel *rows;
	GtkAdjustment *scroll;
	/* The list stays at its top until the user scrolls */
	gboolean is_held;
	/* It was filled anew, and the user has not touched it since */
	gboolean is_fresh;
	guint timer;
};


static void hold_top(ListTop *top) {
	top->is_held = TRUE;
	gtk_adjustment_set_value(top->scroll, gtk_adjustment_get_lower(top->scroll));
}


void go_to_list_top(ListTop *top) {
	top->is_fresh = TRUE;
	hold_top(top);
}


void leave_list_top(ListTop *top) {
	top->is_held = FALSE;
	top->is_fresh = FALSE;
}


static gboolean return_to_top(gpointer data) {
	ListTop *top = data;
	/* The keyboard would enter a new list at the row that came first, even when others came above it since */
	GtkListScrollFlags flags = top->is_fresh ? GTK_LIST_SCROLL_FOCUS : GTK_LIST_SCROLL_NONE;

	top->timer = 0;
	if (g_list_model_get_n_items(top->rows) > 0)
		gtk_list_view_scroll_to(top->view, 0, flags, NULL);
	hold_top(top);
	return G_SOURCE_REMOVE;
}


/* The models of a list each take in a change in turn, and rows read before the last of them is done may be missing. So
 * this waits until all are, which is still before the next frame */
static void return_soon(ListTop *top) {
	if (!top->timer)
		top->timer = g_idle_add_full(G_PRIORITY_HIGH_IDLE, return_to_top, top, NULL);
}


/* A view that fills up goes to its first row before it knows how high the heading over that is. It does not hear this
 * value, as it lays its rows out just now, so it is told again once it has */
static void follow_layout(GtkAdjustment *scroll, ListTop *top) {
	if (!top->is_held || gtk_adjustment_get_value(scroll) <= gtk_adjustment_get_lower(scroll))
		return;
	gtk_adjustment_set_value(scroll, gtk_adjustment_get_lower(scroll));
	return_soon(top);
}


static void follow_rows(GListModel *rows, guint position, guint removed, guint added, ListTop *top) {
	if (added > 0 && gtk_adjustment_get_value(top->scroll) <= gtk_adjustment_get_lower(top->scroll))
		return_soon(top);
}


/* The user may move the list in whichever way */
static gboolean let_user_scroll(GtkEventControllerLegacy *controller, GdkEvent *event, ListTop *top) {
	GdkEventType type = gdk_event_get_event_type(event);

	if (type == GDK_SCROLL || type == GDK_BUTTON_PRESS || type == GDK_TOUCH_BEGIN || type == GDK_KEY_PRESS)
		leave_list_top(top);
	return GDK_EVENT_PROPAGATE;
}


static void free_list_top(gpointer data) {
	ListTop *top = data;

	g_clear_handle_id(&top->timer, g_source_remove);
	g_signal_handlers_disconnect_by_data(top->scroll, top);
	g_signal_handlers_disconnect_by_data(top->rows, top);
	g_object_unref(top->scroll);
	g_object_unref(top->rows);
	g_object_unref(top->view);
	g_free(top);
}


ListTop *hold_list_top(GtkScrolledWindow *scroller, GtkListView *view) {
	ListTop *top = g_new0(ListTop, 1);
	GtkEventController *input = gtk_event_controller_legacy_new();
	GtkEventController *focus = gtk_event_controller_focus_new();

	top->view = g_object_ref(view);
	top->rows = g_object_ref(G_LIST_MODEL(gtk_list_view_get_model(view)));
	top->scroll = g_object_ref(gtk_scrolled_window_get_vadjustment(scroller));
	/* Rows as high together as the ones before only change the value */
	g_signal_connect(top->scroll, "changed", G_CALLBACK(follow_layout), top);
	g_signal_connect(top->scroll, "value-changed", G_CALLBACK(follow_layout), top);
	g_signal_connect(top->rows, "items-changed", G_CALLBACK(follow_rows), top);
	/* The wheel goes to what was added last first, and the smooth scrolling keeps it */
	add_smooth_scrolling(scroller);
	lengthen_wheel_steps(scroller);
	gtk_event_controller_set_propagation_phase(input, GTK_PHASE_CAPTURE);
	g_signal_connect(input, "event", G_CALLBACK(let_user_scroll), top);
	gtk_widget_add_controller(GTK_WIDGET(scroller), input);
	/* The keyboard may come in at a row further down */
	g_signal_connect_swapped(focus, "enter", G_CALLBACK(leave_list_top), top);
	gtk_widget_add_controller(GTK_WIDGET(scroller), focus);
	g_object_set_data_full(G_OBJECT(scroller), "list-top", top, free_list_top);
	return top;
}
