#include "wall/chat-wall.h"
#include "wall/message-colors.h"
#include "wall/tinted.h"
#include "widgets/css-class.h"

struct _CrimsonTinted {
	GtkWidget parent_instance;
	GtkWidget *child;
	TintPlace place;
	gboolean is_shown;
	/* What moves the frame over the wall, while it is on one: how far its list scrolled, and how wide the list is */
	GtkAdjustment *scrolling, *width;
};

G_DEFINE_FINAL_TYPE(CrimsonTinted, crimson_tinted, GTK_TYPE_WIDGET)

/* The frames that show */
static GHashTable *mapped;


/* The words of a message wrap, so its height depends on its width */
static GtkSizeRequestMode crimson_tinted_get_request_mode(GtkWidget *widget) {
	return gtk_widget_get_request_mode(CRIMSON_TINTED(widget)->child);
}


/* A wider text can be the higher one, such as when the time gets a line of its own, so GTK's search for the width that
 * fits a height finds one that is too wide */
static void crimson_tinted_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum,
	int *natural, int *minimum_baseline, int *natural_baseline) {
	gtk_widget_measure(CRIMSON_TINTED(widget)->child, orientation, orientation == GTK_ORIENTATION_HORIZONTAL ? -1 : for_size,
		minimum, natural, NULL, NULL);
}


static void crimson_tinted_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
	gtk_widget_allocate(CRIMSON_TINTED(widget)->child, width, height, -1, NULL);
}


/* The colors run from the bottom to the top of the whole wall, of which only this area shows */
static void draw_tint(GtkWidget *widget, GtkSnapshot *snapshot) {
	GtkWidget *wall = gtk_widget_get_ancestor(widget, CRIMSON_TYPE_CHAT_WALL);
	const MessageColors colors = read_message_colors();
	graphene_rect_t whole, area;
	graphene_point_t bottom, top;

	if (!wall || !gtk_widget_compute_bounds(wall, widget, &whole) || !gtk_widget_compute_bounds(widget, widget, &area))
		return;
	graphene_rect_get_bottom_left(&whole, &bottom);
	graphene_rect_get_top_left(&whole, &top);
	gtk_snapshot_append_linear_gradient(snapshot, &area, &bottom, &top, colors.stops, MESSAGE_COLORS);
}


static void crimson_tinted_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
	CrimsonTinted *tinted = CRIMSON_TINTED(widget);

	if (tinted->is_shown && tinted->place == TINT_BEHIND)
		draw_tint(widget, snapshot);
	if (!tinted->is_shown || tinted->place == TINT_BEHIND) {
		gtk_widget_snapshot_child(widget, tinted->child, snapshot);
	} else {
		gtk_snapshot_push_mask(snapshot, GSK_MASK_MODE_ALPHA);
		gtk_widget_snapshot_child(widget, tinted->child, snapshot);
		gtk_snapshot_pop(snapshot);
		draw_tint(widget, snapshot);
		gtk_snapshot_pop(snapshot);
	}
}


static void follow_place(CrimsonTinted *tinted) {
	if (tinted->is_shown)
		gtk_widget_queue_draw(GTK_WIDGET(tinted));
}


/* The frame lies elsewhere on the wall once its list scrolled, and once what is in the list or the list itself changed
 * its size */
static void crimson_tinted_map(GtkWidget *widget) {
	CrimsonTinted *tinted = CRIMSON_TINTED(widget);
	GtkWidget *scroller = gtk_widget_get_ancestor(widget, GTK_TYPE_SCROLLED_WINDOW);

	GTK_WIDGET_CLASS(crimson_tinted_parent_class)->map(widget);
	if (!mapped)
		mapped = g_hash_table_new(NULL, NULL);
	g_hash_table_add(mapped, tinted);
	if (!scroller)
		return;
	tinted->scrolling = g_object_ref(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)));
	g_signal_connect_swapped(tinted->scrolling, "value-changed", G_CALLBACK(follow_place), tinted);
	g_signal_connect_swapped(tinted->scrolling, "changed", G_CALLBACK(follow_place), tinted);
	tinted->width = g_object_ref(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroller)));
	g_signal_connect_swapped(tinted->width, "changed", G_CALLBACK(follow_place), tinted);
}


static void crimson_tinted_unmap(GtkWidget *widget) {
	CrimsonTinted *tinted = CRIMSON_TINTED(widget);

	g_hash_table_remove(mapped, tinted);
	if (tinted->scrolling) {
		g_signal_handlers_disconnect_by_data(tinted->scrolling, tinted);
		g_signal_handlers_disconnect_by_data(tinted->width, tinted);
	}
	g_clear_object(&tinted->scrolling);
	g_clear_object(&tinted->width);
	GTK_WIDGET_CLASS(crimson_tinted_parent_class)->unmap(widget);
}


static void crimson_tinted_dispose(GObject *object) {
	g_clear_pointer(&CRIMSON_TINTED(object)->child, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_tinted_parent_class)->dispose(object);
}


static void crimson_tinted_class_init(CrimsonTintedClass *class) {
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(class);

	widget_class->get_request_mode = crimson_tinted_get_request_mode;
	widget_class->measure = crimson_tinted_measure;
	widget_class->size_allocate = crimson_tinted_size_allocate;
	widget_class->snapshot = crimson_tinted_snapshot;
	widget_class->map = crimson_tinted_map;
	widget_class->unmap = crimson_tinted_unmap;
	G_OBJECT_CLASS(class)->dispose = crimson_tinted_dispose;
}


static void crimson_tinted_init(CrimsonTinted *tinted) {
}


void show_tint(CrimsonTinted *tinted, gboolean is_shown) {
	if (tinted->is_shown == is_shown)
		return;
	tinted->is_shown = is_shown;
	set_css_class(GTK_WIDGET(tinted), "tinted", is_shown);
	if (tinted->place == TINT_BEHIND)
		gtk_widget_set_overflow(GTK_WIDGET(tinted), is_shown ? GTK_OVERFLOW_HIDDEN : GTK_OVERFLOW_VISIBLE);
	gtk_widget_queue_draw(GTK_WIDGET(tinted));
}


GtkWidget *create_tinted(GtkWidget *child, TintPlace place) {
	CrimsonTinted *tinted = g_object_new(CRIMSON_TYPE_TINTED, NULL);

	tinted->child = child;
	tinted->place = place;
	gtk_widget_set_parent(child, GTK_WIDGET(tinted));
	return GTK_WIDGET(tinted);
}


void redraw_tints(void) {
	GHashTableIter iter;
	gpointer tinted;

	if (!mapped)
		return;
	g_hash_table_iter_init(&iter, mapped);
	while (g_hash_table_iter_next(&iter, &tinted, NULL))
		follow_place(tinted);
}
