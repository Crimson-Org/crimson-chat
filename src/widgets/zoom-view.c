#include <math.h>

#include <adwaita.h>

#include "widgets/hand-moves.h"
#include "widgets/zoom-view.h"

#define ZOOM_PER_STEP 1.25
#define QUARTER_TURN 90
#define HIGHEST_LEVEL 100.0

struct _CrimsonZoomView {
	GtkWidget parent_instance;
	/* The frame is NULL when the view has none */
	GtkWidget *child, *frame;
	int width, height;
	/* How much larger the child is than when it fits, or than when it just covers the frame, and how far it is turned, in
	 * degrees, which both glide to their goals */
	double zoom, zoom_goal, angle, angle_goal;
	/* Where the middle of the child is, and the point that stays in place while it zooms, both from the middle of the
	 * view */
	double x, y, anchor_x, anchor_y;
	gint64 glide_time;
	guint glide;
};

G_DEFINE_FINAL_TYPE(CrimsonZoomView, crimson_zoom_view, GTK_TYPE_WIDGET)

enum {PROPERTY_ZOOM_LEVEL = 1, PROPERTY_COUNT};

static GParamSpec *properties[PROPERTY_COUNT];


static int measure_frame(CrimsonZoomView *view) {
	int side = 0;

	if (view->frame)
		gtk_widget_measure(view->frame, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &side, NULL, NULL);
	return side;
}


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
	if (view->frame)
		return measure_frame(view) / MIN(width, height) * view->zoom;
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


/* What the child shows may have another size now, which also changes how far out it zooms */
static void place_again(CrimsonZoomView *view) {
	place_child(view, view->x, view->y);
	g_object_notify_by_pspec(G_OBJECT(view), properties[PROPERTY_ZOOM_LEVEL]);
}


/* A child too small to cover the frame zooms around the middle, so one that was never moved stays there */
static void set_zoom(CrimsonZoomView *view, double zoom) {
	double growth = zoom / view->zoom;
	gboolean is_small = view->frame && zoom < 1;
	double x = is_small ? 0 : view->anchor_x, y = is_small ? 0 : view->anchor_y;

	view->zoom = zoom;
	place_child(view, x + (view->x - x) * growth, y + (view->y - y) * growth);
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


static void find_limits(CrimsonZoomView *view, double *smallest, double *largest) {
	const double SMALLEST = 0.25, LARGEST = 32, LARGEST_FRAMED = 8;
	double width, height;

	measure_turned(view, &width, &height);
	*smallest = view->frame ? MIN(width, height) / hypot(width, height) : SMALLEST;
	*largest = view->frame ? LARGEST_FRAMED : LARGEST;
}


static void set_goal(CrimsonZoomView *view, double zoom) {
	double smallest, largest;

	find_limits(view, &smallest, &largest);
	view->zoom_goal = CLAMP(zoom, smallest, largest);
	g_object_notify_by_pspec(G_OBJECT(view), properties[PROPERTY_ZOOM_LEVEL]);
}


/* The point is from the top left of the view, as events tell it */
static void set_anchor(CrimsonZoomView *view, double x, double y) {
	view->anchor_x = x - gtk_widget_get_width(GTK_WIDGET(view)) / 2.0;
	view->anchor_y = y - gtk_widget_get_height(GTK_WIDGET(view)) / 2.0;
}


static void zoom_by(CrimsonZoomView *view, double steps) {
	set_goal(view, view->zoom_goal * pow(ZOOM_PER_STEP, steps));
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
	set_goal(view, view->zoom_goal * growth);
	set_zoom(view, view->zoom_goal);
}


static void zoom_child(GtkWidget *widget, double steps) {
	crimson_zoom_view_zoom(CRIMSON_ZOOM_VIEW(widget), steps);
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
	if (!view->frame)
		return;
	int side = measure_frame(view);
	gtk_widget_allocate(view->frame, side, side, -1, gsk_transform_translate(NULL,
		&GRAPHENE_POINT_INIT((float)(width - side) / 2, (float)(height - side) / 2)));
}


/* The view takes what room there is, however large its child, and never less than its frame */
static void measure_view(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
	int *minimum_baseline, int *natural_baseline) {
	*minimum = *natural = measure_frame(CRIMSON_ZOOM_VIEW(widget));
}


/* Each level is the same share closer than the one before */
static void get_property(GObject *object, guint property, GValue *value, GParamSpec *spec) {
	CrimsonZoomView *view = CRIMSON_ZOOM_VIEW(object);
	double smallest, largest;

	find_limits(view, &smallest, &largest);
	g_value_set_double(value, log(view->zoom_goal / smallest) / log(largest / smallest) * HIGHEST_LEVEL);
}


static void set_property(GObject *object, guint property, const GValue *value, GParamSpec *spec) {
	CrimsonZoomView *view = CRIMSON_ZOOM_VIEW(object);
	double smallest, largest;

	find_limits(view, &smallest, &largest);
	view->anchor_x = view->anchor_y = 0;
	set_goal(view, smallest * pow(largest / smallest, g_value_get_double(value) / HIGHEST_LEVEL));
	start_glide(view);
}


static void dispose_view(GObject *object) {
	g_clear_pointer(&CRIMSON_ZOOM_VIEW(object)->child, gtk_widget_unparent);
	g_clear_pointer(&CRIMSON_ZOOM_VIEW(object)->frame, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_zoom_view_parent_class)->dispose(object);
}


static void crimson_zoom_view_class_init(CrimsonZoomViewClass *class) {
	G_OBJECT_CLASS(class)->dispose = dispose_view;
	G_OBJECT_CLASS(class)->get_property = get_property;
	G_OBJECT_CLASS(class)->set_property = set_property;
	properties[PROPERTY_ZOOM_LEVEL] = g_param_spec_double("zoom-level", NULL, NULL, 0, HIGHEST_LEVEL, 0,
		G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
	g_object_class_install_properties(G_OBJECT_CLASS(class), PROPERTY_COUNT, properties);
	GTK_WIDGET_CLASS(class)->measure = measure_view;
	GTK_WIDGET_CLASS(class)->size_allocate = allocate_child;
}


static const HandMoves *get_moves(void) {
	static const HandMoves MOVES = {drag_child, scroll_child, pinch_child, zoom_child};

	return &MOVES;
}


static void crimson_zoom_view_init(CrimsonZoomView *view) {
	view->zoom = view->zoom_goal = 1;
	gtk_widget_set_overflow(GTK_WIDGET(view), GTK_OVERFLOW_HIDDEN);
	gtk_widget_set_focusable(GTK_WIDGET(view), TRUE);
	follow_hand_moves(GTK_WIDGET(view), get_moves());
}


GtkWidget *crimson_zoom_view_new(GtkWidget *child, int width, int height) {
	CrimsonZoomView *view = g_object_new(CRIMSON_TYPE_ZOOM_VIEW, NULL);

	view->child = child;
	view->width = width;
	view->height = height;
	gtk_widget_set_parent(child, GTK_WIDGET(view));
	if (GTK_IS_PICTURE(child))
		g_signal_connect_object(child, "notify::paintable", G_CALLBACK(place_again), view, G_CONNECT_SWAPPED);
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


void crimson_zoom_view_set_frame(CrimsonZoomView *view, GtkWidget *frame) {
	view->frame = frame;
	gtk_widget_set_can_target(frame, FALSE);
	gtk_widget_set_parent(frame, GTK_WIDGET(view));
	gtk_widget_set_cursor_from_name(GTK_WIDGET(view), "grab");
	follow_move_keys(GTK_WIDGET(view), get_moves());
}


void crimson_zoom_view_read_framed(CrimsonZoomView *view, graphene_rect_t *part) {
	double scale = read_scale(view), side = measure_frame(view) / scale;
	int width, height;

	measure_child(view, &width, &height);
	*part = GRAPHENE_RECT_INIT((float)((width - side) / 2 - view->x / scale), (float)((height - side) / 2 - view->y / scale),
		(float)side, (float)side);
}
