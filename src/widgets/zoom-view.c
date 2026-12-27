#include <math.h>

#include <adwaita.h>

#include "widgets/hand-moves.h"
#include "widgets/zoom-view.h"

#define ZOOM_PER_STEP 1.25
#define QUARTER_TURN 90

struct _CrimsonZoomView {
	GtkWidget parent_instance;
	GtkWidget *child;
	int width, height;
	/* How much larger the child is than when it fits, and how far it is turned, in degrees, which both glide to their
	 * goals */
	double zoom, zoom_goal, angle, angle_goal;
	/* Where the middle of the child is, and the point that stays in place while it zooms, both from the middle of the
	 * view */
	double x, y, anchor_x, anchor_y;
	gint64 glide_time;
	guint glide;
};

G_DEFINE_FINAL_TYPE(CrimsonZoomView, crimson_zoom_view, GTK_TYPE_WIDGET)


/* The size the child has before it is scaled. What the sender says about it holds its place until it loads, and a
 * small preview may show first, so the larger one counts. One that is still unknown takes all the room */
static void measure_child(CrimsonZoomView *view, int *width, int *height) {
	GdkPaintable *shown = GTK_IS_PICTURE(view->child) ? gtk_picture_get_paintable(GTK_PICTURE(view->child)) : NULL;
	int least_width, least_height;

	*width = MAX(view->width, shown ? gdk_paintable_get_intrinsic_width(shown) : 0);
	*height = MAX(view->height, shown ? gdk_paintable_get_intrinsic_height(shown) : 0);
	if (*width <= 0 || *height <= 0) {
		*width = gtk_widget_get_width(GTK_WIDGET(view));
		*height = gtk_widget_get_height(GTK_WIDGET(view));
	}
	gtk_widget_measure(view->child, GTK_ORIENTATION_HORIZONTAL, -1, &least_width, NULL, NULL, NULL);
	*width = MAX(*width, least_width);
	gtk_widget_measure(view->child, GTK_ORIENTATION_VERTICAL, *width, &least_height, NULL, NULL, NULL);
	*height = MAX(*height, least_height);
}


/* The room a turned child takes up, before it is scaled */
static void measure_turned(CrimsonZoomView *view, double *width, double *height) {
	double turned = view->angle * G_PI / 180, across = fabs(cos(turned)), along = fabs(sin(turned));
	int child_width, child_height;

	measure_child(view, &child_width, &child_height);
	*width = MAX(child_width * across + child_height * along, 1);
	*height = MAX(child_width * along + child_height * across, 1);
}


static double read_scale(CrimsonZoomView *view) {
	double width, height;

	measure_turned(view, &width, &height);
	double fitting = MIN(gtk_widget_get_width(GTK_WIDGET(view)) / width, gtk_widget_get_height(GTK_WIDGET(view)) / height);
	return MIN(fitting, 1) * view->zoom;
}


/* Some of the child always covers the middle of the view, so it never gets lost */
static void place_child(CrimsonZoomView *view, double x, double y) {
	double width, height, scale = read_scale(view);

	measure_turned(view, &width, &height);
	view->x = CLAMP(x, -width * scale / 2, width * scale / 2);
	view->y = CLAMP(y, -height * scale / 2, height * scale / 2);
	gtk_widget_queue_allocate(GTK_WIDGET(view));
}


static void set_zoom(CrimsonZoomView *view, double zoom) {
	double growth = zoom / view->zoom;

	view->zoom = zoom;
	place_child(view, view->anchor_x + (view->x - view->anchor_x) * growth,
		view->anchor_y + (view->y - view->anchor_y) * growth);
}


/* Covers the same share of the way that is left in the same time at any frame rate, so more steps of the wheel only
 * move the goal and the glide never starts over */
static gboolean glide_on(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
	const double GLIDE_MICROSECONDS = 55000, CLOSE_ENOUGH = 0.002;
	CrimsonZoomView *view = CRIMSON_ZOOM_VIEW(widget);
	gint64 now = gdk_frame_clock_get_frame_time(clock);
	double share = 1 - exp(-(double)(now - view->glide_time) / GLIDE_MICROSECONDS);
	double zoom_left = log(view->zoom_goal / view->zoom), angle_left = view->angle_goal - view->angle;
	gboolean is_there = !adw_get_enable_animations(widget)
		|| (fabs(zoom_left) < CLOSE_ENOUGH && fabs(angle_left) < CLOSE_ENOUGH * QUARTER_TURN);

	view->glide_time = now;
	view->angle = is_there ? view->angle_goal : view->angle + angle_left * share;
	set_zoom(view, is_there ? view->zoom_goal : view->zoom * exp(zoom_left * share));
	if (is_there)
		view->glide = 0;
	return is_there ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}


static void start_glide(CrimsonZoomView *view) {
	if (view->glide)
		return;
	view->glide_time = gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(GTK_WIDGET(view)));
	view->glide = gtk_widget_add_tick_callback(GTK_WIDGET(view), glide_on, NULL, NULL);
}


static double limit_zoom(double zoom) {
	const double SMALLEST = 0.25, LARGEST = 32;

	return CLAMP(zoom, SMALLEST, LARGEST);
}


/* The point is from the top left of the view, as events tell it */
static void set_anchor(CrimsonZoomView *view, double x, double y) {
	view->anchor_x = x - gtk_widget_get_width(GTK_WIDGET(view)) / 2.0;
	view->anchor_y = y - gtk_widget_get_height(GTK_WIDGET(view)) / 2.0;
}


static void zoom_by(CrimsonZoomView *view, double steps) {
	view->zoom_goal = limit_zoom(view->zoom_goal * pow(ZOOM_PER_STEP, steps));
	start_glide(view);
}


static void drag_child(GtkWidget *widget, double right, double down) {
	CrimsonZoomView *view = CRIMSON_ZOOM_VIEW(widget);

	place_child(view, view->x + right, view->y + down);
}


static void scroll_child(GtkWidget *widget, double steps, double x, double y) {
	CrimsonZoomView *view = CRIMSON_ZOOM_VIEW(widget);

	set_anchor(view, x, y);
	zoom_by(view, steps);
}


static void pinch_child(GtkWidget *widget, double growth, double x, double y) {
	CrimsonZoomView *view = CRIMSON_ZOOM_VIEW(widget);

	set_anchor(view, x, y);
	view->zoom_goal = limit_zoom(view->zoom_goal * growth);
	set_zoom(view, view->zoom_goal);
}


static void allocate_child(GtkWidget *widget, int width, int height, int baseline) {
	CrimsonZoomView *view = CRIMSON_ZOOM_VIEW(widget);
	int child_width, child_height;
	float scale = (float)read_scale(view);
	GskTransform *place = gsk_transform_translate(NULL,
		&GRAPHENE_POINT_INIT((float)(width / 2.0 + view->x), (float)(height / 2.0 + view->y)));

	measure_child(view, &child_width, &child_height);
	place = gsk_transform_rotate(place, (float)view->angle);
	place = gsk_transform_scale(place, scale, scale);
	place = gsk_transform_translate(place, &GRAPHENE_POINT_INIT((float)-child_width / 2, (float)-child_height / 2));
	gtk_widget_allocate(view->child, child_width, child_height, -1, place);
}


/* The view takes what room there is, however large its child */
static void measure_view(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
	int *minimum_baseline, int *natural_baseline) {
	*minimum = *natural = 0;
}


static void dispose_view(GObject *object) {
	g_clear_pointer(&CRIMSON_ZOOM_VIEW(object)->child, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_zoom_view_parent_class)->dispose(object);
}


static void crimson_zoom_view_class_init(CrimsonZoomViewClass *class) {
	G_OBJECT_CLASS(class)->dispose = dispose_view;
	GTK_WIDGET_CLASS(class)->measure = measure_view;
	GTK_WIDGET_CLASS(class)->size_allocate = allocate_child;
}


static void crimson_zoom_view_init(CrimsonZoomView *view) {
	static const HandMoves MOVES = {drag_child, scroll_child, pinch_child};

	view->zoom = view->zoom_goal = 1;
	gtk_widget_set_overflow(GTK_WIDGET(view), GTK_OVERFLOW_HIDDEN);
	gtk_widget_set_focusable(GTK_WIDGET(view), TRUE);
	follow_hand_moves(GTK_WIDGET(view), &MOVES);
}


GtkWidget *crimson_zoom_view_new(GtkWidget *child, int width, int height) {
	CrimsonZoomView *view = g_object_new(CRIMSON_TYPE_ZOOM_VIEW, NULL);

	view->child = child;
	view->width = width;
	view->height = height;
	gtk_widget_set_parent(child, GTK_WIDGET(view));
	if (GTK_IS_PICTURE(child))
		g_signal_connect_object(child, "notify::paintable", G_CALLBACK(gtk_widget_queue_allocate), view, G_CONNECT_SWAPPED);
	return GTK_WIDGET(view);
}


void crimson_zoom_view_trust_child(CrimsonZoomView *view) {
	view->width = view->height = 0;
	gtk_widget_queue_allocate(GTK_WIDGET(view));
}


void crimson_zoom_view_zoom(CrimsonZoomView *view, double steps) {
	view->anchor_x = view->anchor_y = 0;
	zoom_by(view, steps);
}


void crimson_zoom_view_turn(CrimsonZoomView *view) {
	view->angle_goal -= QUARTER_TURN;
	start_glide(view);
}
