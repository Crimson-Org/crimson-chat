#include "widgets/side-scroller.h"

G_DECLARE_FINAL_TYPE(SideLayout, side_layout, CRIMSON, SIDE_LAYOUT, GtkLayoutManager)

/* GtkScrolledWindow asks for the height that its child has at an endless width, which cuts off what wraps, and leaves no
 * room for a bar that comes and goes. So this measures the child itself. The scrolled window is the first child, and
 * the bar the last */
struct _SideLayout {
	GtkLayoutManager parent_instance;
};

G_DEFINE_FINAL_TYPE(SideLayout, side_layout, GTK_TYPE_LAYOUT_MANAGER)


static GtkWidget *get_content(GtkWidget *widget) {
	GtkWidget *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(gtk_widget_get_first_child(widget)));

	return gtk_viewport_get_child(GTK_VIEWPORT(viewport));
}


/* The height of the line that the bar gets, or 0 while everything fits */
static int measure_bar_line(GtkWidget *widget, int width) {
	int least, line;

	gtk_widget_measure(get_content(widget), GTK_ORIENTATION_HORIZONTAL, -1, &least, NULL, NULL, NULL);
	if (width < 0 || width >= least)
		return 0;
	gtk_widget_measure(gtk_widget_get_last_child(widget), GTK_ORIENTATION_VERTICAL, -1, NULL, &line, NULL, NULL);
	return line;
}


static GtkSizeRequestMode get_request_mode(GtkLayoutManager *manager, GtkWidget *widget) {
	return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}


static void measure(GtkLayoutManager *manager, GtkWidget *widget, GtkOrientation orientation, int for_size,
	int *minimum, int *natural, int *minimum_baseline, int *natural_baseline) {
	GtkWidget *content = get_content(widget);
	int least, most;

	gtk_widget_measure(content, GTK_ORIENTATION_HORIZONTAL, -1, &least, &most, NULL, NULL);
	if (orientation == GTK_ORIENTATION_HORIZONTAL) {
		/* What is narrower than the bar never needs it */
		gtk_widget_measure(gtk_widget_get_last_child(widget), orientation, -1, minimum, NULL, NULL, NULL);
		*minimum = MIN(*minimum, least);
		*natural = most;
		return;
	}
	gtk_widget_measure(content, orientation, for_size < 0 ? most : MAX(for_size, least), NULL, natural, NULL, NULL);
	*minimum = *natural += measure_bar_line(widget, for_size);
}


static void allocate(GtkLayoutManager *manager, GtkWidget *widget, int width, int height, int baseline) {
	GtkWidget *scroller = gtk_widget_get_first_child(widget), *bar = gtk_widget_get_last_child(widget);
	int line = measure_bar_line(widget, width);

	gtk_widget_set_child_visible(bar, line > 0);
	gtk_widget_allocate(scroller, width, height - line, -1, NULL);
	if (line > 0) {
		graphene_point_t place = GRAPHENE_POINT_INIT(0, (float)(height - line));
		gtk_widget_allocate(bar, width, line, -1, gsk_transform_translate(NULL, &place));
	}
}


static void side_layout_class_init(SideLayoutClass *class) {
	GtkLayoutManagerClass *layout_class = GTK_LAYOUT_MANAGER_CLASS(class);

	layout_class->get_request_mode = get_request_mode;
	layout_class->measure = measure;
	layout_class->allocate = allocate;
}


static void side_layout_init(SideLayout *layout) {
}


GtkWidget *create_side_scroller(GtkWidget *child, GtkAdjustment *place) {
	GtkWidget *widget = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *scroller = gtk_scrolled_window_new();

	gtk_scrolled_window_set_hadjustment(GTK_SCROLLED_WINDOW(scroller), place);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), child);
	gtk_widget_add_css_class(scroller, "undershoot-start");
	gtk_widget_add_css_class(scroller, "undershoot-end");
	gtk_box_append(GTK_BOX(widget), scroller);
	gtk_box_append(GTK_BOX(widget), gtk_scrollbar_new(GTK_ORIENTATION_HORIZONTAL,
		gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroller))));
	gtk_widget_set_layout_manager(widget, g_object_new(side_layout_get_type(), NULL));
	return widget;
}


static gboolean scroll_along(GtkEventControllerScroll *wheel, double across, double down, GtkAdjustment *place) {
	const double STEP = 48;

	gtk_adjustment_set_value(place, gtk_adjustment_get_value(place) + (across + down) * STEP);
	return GDK_EVENT_STOP;
}


void turn_wheel_sideways(GtkWidget *widget, GtkAdjustment *place) {
	GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);

	gtk_event_controller_set_propagation_phase(wheel, GTK_PHASE_CAPTURE);
	g_signal_connect_object(wheel, "scroll", G_CALLBACK(scroll_along), place, G_CONNECT_DEFAULT);
	gtk_widget_add_controller(widget, wheel);
}
