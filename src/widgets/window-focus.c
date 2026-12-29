#include "widgets/window-focus.h"

typedef struct {
	GtkWindow *window;
	/* NULL for a window without a place where the keyboard rests */
	void (*rest)(gpointer data);
	gpointer data;
	/* Whether a key is down that moves the keyboard, and whether such a key moved it since the last click */
	gboolean is_moving, is_moved;
	/* What had the keyboard last */
	GtkWidget *holder;
} WindowFocus;


static WindowFocus *get_window_focus(GtkWindow *window) {
	return g_object_get_data(G_OBJECT(window), "window-focus");
}


static gboolean is_moving_key(guint key, GdkModifierType state) {
	if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK))
		return FALSE;
	switch (key) {
	case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: case GDK_KEY_KP_Tab:
	case GDK_KEY_Up: case GDK_KEY_KP_Up: case GDK_KEY_Down: case GDK_KEY_KP_Down:
	case GDK_KEY_Left: case GDK_KEY_KP_Left: case GDK_KEY_Right: case GDK_KEY_KP_Right:
	case GDK_KEY_Home: case GDK_KEY_KP_Home: case GDK_KEY_End: case GDK_KEY_KP_End:
	case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down:
		return TRUE;
	default:
		return FALSE;
	}
}


/* An open menu has the keyboard in it, or on its button */
static gboolean is_in_menu(GtkWidget *widget) {
	GtkWidget *button = gtk_widget_get_ancestor(widget, GTK_TYPE_MENU_BUTTON);

	return gtk_widget_get_ancestor(widget, GTK_TYPE_POPOVER)
		|| (button && gtk_menu_button_get_active(GTK_MENU_BUTTON(button)));
}


static gboolean is_text(GtkWidget *widget) {
	return GTK_IS_EDITABLE(widget) || GTK_IS_TEXT_VIEW(widget) || GTK_IS_LABEL(widget);
}


/* GTK shows the ring for any key that moves the keyboard, such as Escape, and even for two letters that are typed quickly.
 * A menu keeps its keys to itself, and there the ring is right */
static void follow_ring(GtkWindow *window, GParamSpec *spec, WindowFocus *focus) {
	GtkWidget *holder = gtk_window_get_focus(window);

	if (gtk_window_get_focus_visible(window) && !focus->is_moved && !(holder && is_in_menu(holder)))
		gtk_window_set_focus_visible(window, FALSE);
}


static gboolean follow_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	WindowFocus *focus) {
	focus->is_moving = is_moving_key(key, state);
	return GDK_EVENT_PROPAGATE;
}


/* A dialog keeps the press of these keys to itself. In a text they only move the cursor */
static void follow_release(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	WindowFocus *focus) {
	focus->is_moving = FALSE;
	focus->is_moved = focus->is_moved || (is_moving_key(key, state) && !is_text(gtk_window_get_focus(focus->window)));
}


static void follow_click(GtkGestureClick *click, int count, double x, double y, WindowFocus *focus) {
	focus->is_moving = focus->is_moved = FALSE;
	gtk_window_set_focus_visible(focus->window, FALSE);
}


/* When the screen of the last holder is gone, the new one starts at its place of rest. So does the row that stands in for a
 * message that changed after a click in its text. A dialog that closes gives the keyboard back to what had it before,
 * also when the next dialog is open already, which then takes it */
static gboolean settle_focus(gpointer data) {
	GtkWindow *window = data;
	WindowFocus *focus = get_window_focus(window);
	AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
	GtkWidget *holder = gtk_window_get_focus(window);
	/* A dialog that closes still shows while it fades */
	gboolean is_gone = !focus->holder || !gtk_widget_get_mapped(focus->holder)
		|| gtk_widget_get_ancestor(focus->holder, ADW_TYPE_DIALOG) != (GtkWidget *)dialog;
	gboolean is_stand_in = is_gone && !focus->is_moved && !is_text(holder);

	g_set_weak_pointer(&focus->holder, holder);
	if (dialog && !(holder && gtk_widget_is_ancestor(holder, GTK_WIDGET(dialog))))
		gtk_widget_grab_focus(GTK_WIDGET(dialog));
	if (!dialog && (is_gone || !focus->is_moved) && (!holder || (!is_in_menu(holder) && (GTK_IS_BUTTON(holder) || is_stand_in))))
		focus->rest(focus->data);
	return G_SOURCE_REMOVE;
}


/* What loses the keyboard is still on its way out here */
static void follow_focus(GtkWindow *window, GParamSpec *spec, WindowFocus *focus) {
	focus->is_moved = focus->is_moved || focus->is_moving;
	if (focus->rest)
		g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, settle_focus, g_object_ref(window), g_object_unref);
}


/* It sees everything first, also in the menus and dialogs of the window */
static void add_watcher(GtkWindow *window, GtkEventController *watcher) {
	gtk_event_controller_set_propagation_phase(watcher, GTK_PHASE_CAPTURE);
	gtk_event_controller_set_propagation_limit(watcher, GTK_LIMIT_NONE);
	gtk_widget_add_controller(GTK_WIDGET(window), watcher);
}


static void free_focus(gpointer data) {
	WindowFocus *focus = data;

	g_clear_weak_pointer(&focus->holder);
	g_free(focus);
}


static WindowFocus *watch_focus(GtkWindow *window) {
	WindowFocus *focus = g_new0(WindowFocus, 1);
	GtkEventController *keys = gtk_event_controller_key_new();
	GtkGesture *press = gtk_gesture_click_new();

	focus->window = window;
	g_object_set_data_full(G_OBJECT(window), "window-focus", focus, free_focus);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(follow_key), focus);
	g_signal_connect(keys, "key-released", G_CALLBACK(follow_release), focus);
	add_watcher(window, keys);
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(press), 0);
	g_signal_connect(press, "pressed", G_CALLBACK(follow_click), focus);
	add_watcher(window, GTK_EVENT_CONTROLLER(press));
	g_signal_connect(window, "notify::focus-visible", G_CALLBACK(follow_ring), focus);
	g_signal_connect(window, "notify::focus-widget", G_CALLBACK(follow_focus), focus);
	return focus;
}


void tidy_focus_ring(GtkWindow *window) {
	watch_focus(window);
}


void keep_focus_at_rest(AdwApplicationWindow *window, void (*rest)(gpointer data), gpointer data) {
	WindowFocus *focus = watch_focus(GTK_WINDOW(window));

	focus->rest = rest;
	focus->data = data;
}
