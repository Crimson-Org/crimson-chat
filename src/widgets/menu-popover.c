#include "common/widgets/menu-opening.h"
#include "widgets/menu-popover.h"

typedef struct {
	MenuAsked asked;
	gpointer data;
} MenuFollower;


static void join_place(GtkWidget *place, GtkWidget *popover) {
	gtk_widget_set_parent(popover, place);
}


static void leave_place(GtkWidget *place, GtkWidget *popover) {
	gtk_widget_unparent(popover);
}


void attach_popover(GtkWidget *popover, GtkWidget *place) {
	if (gtk_widget_get_realized(place))
		join_place(place, popover);
	g_signal_connect_object(place, "realize", G_CALLBACK(join_place), popover, 0);
	g_signal_connect_object(place, "unrealize", G_CALLBACK(leave_place), popover, 0);
}


static gboolean unparent_popover(gpointer popover) {
	gtk_widget_unparent(popover);
	g_object_unref(popover);
	return G_SOURCE_REMOVE;
}


/* A menu closes before its chosen item acts, which needs the menu still in place to find the window's actions */
static void leave_closed_popover(GtkPopover *popover, gpointer data) {
	GtkWidget *focus = g_object_get_data(G_OBJECT(popover), "focus");
	GtkWidget *row = g_object_get_data(G_OBJECT(popover), "row");

	if (row)
		gtk_widget_remove_css_class(row, "has-open-popup");
	/* GTK gives the keyboard to the parent of a popover with autohide after this signal */
	gtk_popover_set_autohide(popover, FALSE);
	if (focus && gtk_widget_get_root(focus))
		gtk_widget_grab_focus(focus);
	g_idle_add(unparent_popover, g_object_ref(popover));
}


static gboolean is_list(GtkWidget *widget) {
	return GTK_IS_LIST_BASE(widget) || GTK_IS_LIST_BOX(widget) || GTK_IS_FLOW_BOX(widget);
}


/* The pointer goes from the row to the menu and back as that opens, so the row stays marked by the toolkit's own class
 * rather than by the pointer */
static void mark_row(GtkWidget *popover, GtkWidget *place, double x, double y) {
	GtkWidget *row = gtk_widget_pick(place, x, y, GTK_PICK_DEFAULT);

	while (row && !is_list(gtk_widget_get_parent(row)))
		row = gtk_widget_get_parent(row);
	if (!row)
		return;
	gtk_widget_add_css_class(row, "has-open-popup");
	g_object_set_data_full(G_OBJECT(popover), "row", g_object_ref(row), g_object_unref);
}


/* A list replaces a row whenever its item changes, which would close the popover, so that opens on the list */
void open_popover_at(GtkWidget *popover, GtkWidget *widget, double x, double y) {
	GtkWidget *focus = gtk_root_get_focus(gtk_widget_get_root(widget));
	GtkWidget *list = gtk_widget_get_ancestor(widget, GTK_TYPE_LIST_BASE), *place = list ? list : widget;
	graphene_point_t point;

	if (!gtk_widget_compute_point(widget, place, &GRAPHENE_POINT_INIT((float)x, (float)y), &point))
		return;
	/* The keyboard returns to where it was once the popover closes, such as the message being written */
	if (focus)
		g_object_set_data_full(G_OBJECT(popover), "focus", g_object_ref(focus), g_object_unref);
	mark_row(popover, place, point.x, point.y);
	gtk_popover_set_pointing_to(GTK_POPOVER(popover), &(GdkRectangle){(int)point.x, (int)point.y, 1, 1});
	attach_popover(popover, place);
	g_signal_connect(popover, "closed", G_CALLBACK(leave_closed_popover), NULL);
	pop_up_menu(popover);
}


GtkPositionType find_roomy_side(GtkWidget *widget, double y) {
	GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(widget));
	graphene_point_t point;

	if (!gtk_widget_compute_point(widget, window, &GRAPHENE_POINT_INIT(0, (float)y), &point))
		return GTK_POS_TOP;
	return point.y < (float)gtk_widget_get_height(window) / 2 ? GTK_POS_BOTTOM : GTK_POS_TOP;
}


GtkWidget *create_menu_popover(GMenu *menu) {
	GtkWidget *popover = gtk_popover_menu_new_from_model_full(G_MENU_MODEL(menu), GTK_POPOVER_MENU_NESTED);

	gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
	gtk_widget_set_halign(popover, GTK_ALIGN_START);
	return popover;
}


static void press_for_menu(GtkGestureClick *gesture, int presses, double x, double y, MenuFollower *follower) {
	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
	follower->asked(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)), x, y, follower->data);
}


static void hold_for_menu(GtkGestureLongPress *gesture, double x, double y, MenuFollower *follower) {
	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
	follower->asked(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)), x, y, follower->data);
}


gboolean is_menu_key(guint key, GdkModifierType state) {
	return key == GDK_KEY_Menu || (key == GDK_KEY_F10 && (state & GDK_SHIFT_MASK));
}


static gboolean press_menu_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state,
	MenuFollower *follower) {
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(keys));
	GtkWidget *focus = is_menu_key(key, state) ? gtk_root_get_focus(gtk_widget_get_root(widget)) : NULL;
	graphene_rect_t bounds;

	if (!focus || !gtk_widget_compute_bounds(focus, widget, &bounds))
		return GDK_EVENT_PROPAGATE;
	follower->asked(widget, bounds.origin.x + bounds.size.width / 2, bounds.origin.y + bounds.size.height / 2,
		follower->data);
	return GDK_EVENT_STOP;
}


void follow_menu_presses(GtkWidget *widget, MenuAsked asked, gpointer data) {
	MenuFollower *follower = g_new(MenuFollower, 1);
	GtkGesture *right_click = gtk_gesture_click_new();
	GtkGesture *long_press = gtk_gesture_long_press_new();
	GtkEventController *keys = gtk_event_controller_key_new();

	*follower = (MenuFollower){asked, data};
	g_object_set_data_full(G_OBJECT(widget), "menu-follower", follower, g_free);
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right_click), GDK_BUTTON_SECONDARY);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(right_click), GTK_PHASE_CAPTURE);
	g_signal_connect(right_click, "pressed", G_CALLBACK(press_for_menu), follower);
	gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(right_click));
	gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(long_press), TRUE);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(long_press), GTK_PHASE_CAPTURE);
	g_signal_connect(long_press, "pressed", G_CALLBACK(hold_for_menu), follower);
	gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(long_press));
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_menu_key), follower);
	gtk_widget_add_controller(widget, keys);
}


void ask_for_menu_at(GtkWidget *widget, double x, double y) {
	MenuFollower *follower = NULL;
	GtkWidget *place = widget;
	graphene_point_t point;

	while (place && !(follower = g_object_get_data(G_OBJECT(place), "menu-follower")))
		place = gtk_widget_get_parent(place);
	if (follower && gtk_widget_compute_point(widget, place, &GRAPHENE_POINT_INIT(x, y), &point))
		follower->asked(place, point.x, point.y, follower->data);
}
