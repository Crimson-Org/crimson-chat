#include "widgets/hand-moves.h"

typedef struct {
	const HandMoves *moves;
	double pointer_x, pointer_y;
	/* How far the drag or the pinch had come when the widget last heard of it */
	double dragged_x, dragged_y, pinched;
	/* How the pointer looks while nothing is dragged, or NULL for the usual way */
	GdkCursor *resting;
} Hand;


static GtkWidget *find_widget(gpointer controller) {
	return gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
}


static gboolean follow_scroll(GtkEventControllerScroll *controller, double x, double y, Hand *hand) {
	/* A touchpad tells pixels, and this many are one step of a wheel */
	const double PIXELS_PER_STEP = 40;
	gboolean is_wheel = gtk_event_controller_scroll_get_unit(controller) == GDK_SCROLL_UNIT_WHEEL;

	hand->moves->scroll(find_widget(controller), is_wheel ? -y : -y / PIXELS_PER_STEP, hand->pointer_x, hand->pointer_y);
	return GDK_EVENT_STOP;
}


static void follow_pointer(GtkEventControllerMotion *controller, double x, double y, Hand *hand) {
	hand->pointer_x = x;
	hand->pointer_y = y;
}


static void start_drag(GtkGestureDrag *gesture, double x, double y, Hand *hand) {
	hand->dragged_x = hand->dragged_y = 0;
	g_set_object(&hand->resting, gtk_widget_get_cursor(find_widget(gesture)));
}


/* A press that moves this far is no click any more */
static void follow_drag(GtkGestureDrag *gesture, double x, double y, Hand *hand) {
	GtkWidget *widget = find_widget(gesture);
	gboolean is_dragging = gtk_gesture_get_sequence_state(GTK_GESTURE(gesture),
		gtk_gesture_get_last_updated_sequence(GTK_GESTURE(gesture))) == GTK_EVENT_SEQUENCE_CLAIMED;

	if (!is_dragging && !gtk_drag_check_threshold(widget, 0, 0, (int)x, (int)y))
		return;
	if (!is_dragging) {
		gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
		gtk_widget_set_cursor_from_name(widget, "grabbing");
	}
	hand->moves->drag(widget, x - hand->dragged_x, y - hand->dragged_y);
	hand->dragged_x = x;
	hand->dragged_y = y;
}


static void end_drag(GtkGestureDrag *gesture, double x, double y, Hand *hand) {
	gtk_widget_set_cursor(find_widget(gesture), hand->resting);
}


static void start_pinch(GtkGesture *gesture, GdkEventSequence *sequence, Hand *hand) {
	hand->pinched = 1;
	gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_CLAIMED);
}


static void follow_pinch(GtkGestureZoom *gesture, double scale, Hand *hand) {
	double x, y;

	if (!gtk_gesture_get_bounding_box_center(GTK_GESTURE(gesture), &x, &y))
		return;
	hand->moves->pinch(find_widget(gesture), scale / hand->pinched, x, y);
	hand->pinched = scale;
}


static void free_hand(gpointer data) {
	Hand *hand = data;

	g_clear_object(&hand->resting);
	g_free(hand);
}


static gboolean press_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	const HandMoves *moves) {
	const double STEP = 80;
	GtkWidget *widget = find_widget(controller);
	double right = (key == GDK_KEY_Left) - (key == GDK_KEY_Right), down = (key == GDK_KEY_Up) - (key == GDK_KEY_Down);
	gboolean is_closer = key == GDK_KEY_plus || key == GDK_KEY_equal || key == GDK_KEY_KP_Add || key == GDK_KEY_Page_Up;
	gboolean is_farther = key == GDK_KEY_minus || key == GDK_KEY_KP_Subtract || key == GDK_KEY_Page_Down;

	if (is_closer || is_farther)
		moves->zoom(widget, is_closer ? 1 : -1);
	else if (right || down)
		moves->drag(widget, right * STEP, down * STEP);
	else
		return GDK_EVENT_PROPAGATE;
	return GDK_EVENT_STOP;
}


void follow_move_keys(GtkWidget *widget, const HandMoves *moves) {
	GtkEventController *keys = gtk_event_controller_key_new();

	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_key), (gpointer)moves);
	gtk_widget_add_controller(widget, keys);
}


void follow_hand_moves(GtkWidget *widget, const HandMoves *moves) {
	GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
	GtkEventController *pointer = gtk_event_controller_motion_new();
	GtkGesture *drag = gtk_gesture_drag_new(), *pinch = gtk_gesture_zoom_new();
	Hand *hand = g_new0(Hand, 1);

	hand->moves = moves;
	g_object_set_data_full(G_OBJECT(widget), "hand", hand, free_hand);
	g_signal_connect(scroll, "scroll", G_CALLBACK(follow_scroll), hand);
	g_signal_connect(pointer, "enter", G_CALLBACK(follow_pointer), hand);
	g_signal_connect(pointer, "motion", G_CALLBACK(follow_pointer), hand);
	g_signal_connect(drag, "drag-begin", G_CALLBACK(start_drag), hand);
	g_signal_connect(drag, "drag-update", G_CALLBACK(follow_drag), hand);
	g_signal_connect(drag, "drag-end", G_CALLBACK(end_drag), hand);
	g_signal_connect(pinch, "begin", G_CALLBACK(start_pinch), hand);
	g_signal_connect(pinch, "scale-changed", G_CALLBACK(follow_pinch), hand);
	gtk_widget_add_controller(widget, scroll);
	gtk_widget_add_controller(widget, pointer);
	gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(drag));
	gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(pinch));
}
