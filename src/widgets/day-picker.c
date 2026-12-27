#include "widgets/day-picker.h"

typedef struct {
	/* The Space key went down on the days, and not on an arrow or on what opened the calendar */
	gboolean is_pressed;
} DayPicker;


static void go_to_picked_day(GtkWidget *calendar) {
	const gint64 SECOND = 1000;
	g_autoptr(GDateTime) day = gtk_calendar_get_date(GTK_CALENDAR(calendar));
	g_autoptr(GDateTime) start = g_date_time_new_local(g_date_time_get_year(day), g_date_time_get_month(day),
		g_date_time_get_day_of_month(day), 0, 0, 0);

	gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(calendar, GTK_TYPE_POPOVER)));
	gtk_widget_activate_action(calendar, "win.go-to-day", "x", g_date_time_to_unix(start) * SECOND);
}


/* The calendar tells of a new day only when its number changes, and so not of the 15th of another month. The day under
 * the mouse is the selected one by the time the button goes up */
static void release_button(GtkGestureClick *gesture, int count, double x, double y, gpointer data) {
	GtkWidget *calendar = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	GtkWidget *day = gtk_widget_pick(calendar, x, y, GTK_PICK_DEFAULT);

	if (day && gtk_widget_has_css_class(day, "day-number"))
		go_to_picked_day(calendar);
}


static gboolean is_picking_key(guint key) {
	return key == GDK_KEY_space || key == GDK_KEY_KP_Space;
}


static gboolean press_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state, DayPicker *picker) {
	picker->is_pressed = is_picking_key(key)
		&& gtk_widget_is_focus(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(keys)));
	return GDK_EVENT_PROPAGATE;
}


static void release_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state, DayPicker *picker) {
	if (!picker->is_pressed || !is_picking_key(key))
		return;
	picker->is_pressed = FALSE;
	go_to_picked_day(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(keys)));
}


GtkWidget *create_day_popover(gint64 time) {
	const gint64 SECOND = 1000;
	GtkWidget *popover = gtk_popover_new(), *calendar = gtk_calendar_new();
	GtkGesture *click = gtk_gesture_click_new();
	GtkEventController *keys = gtk_event_controller_key_new();
	DayPicker *picker = g_new0(DayPicker, 1);

	if (time) {
		g_autoptr(GDateTime) day = g_date_time_new_from_unix_local(time / SECOND);
		gtk_calendar_select_day(GTK_CALENDAR(calendar), day);
	}
	g_object_set_data_full(G_OBJECT(calendar), "picker", picker, g_free);
	g_signal_connect(click, "released", G_CALLBACK(release_button), NULL);
	gtk_widget_add_controller(calendar, GTK_EVENT_CONTROLLER(click));
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_key), picker);
	g_signal_connect(keys, "key-released", G_CALLBACK(release_key), picker);
	gtk_widget_add_controller(calendar, keys);
	gtk_popover_set_child(GTK_POPOVER(popover), calendar);
	return popover;
}
