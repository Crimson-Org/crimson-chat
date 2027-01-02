#include <gtk/gtk.h>

#include "widgets/hand-cursor.h"


/* Close, minimize and maximize, in a window and in a dialog */
static gboolean is_window_button(GtkWidget *widget) {
	GtkWidget *parent = gtk_widget_get_parent(widget);

	return parent && g_str_equal(gtk_widget_get_css_name(parent), "windowcontrols");
}


/* GTK tells a screen reader what each widget is, and marks clickable rows and the days of a calendar by style classes */
static gboolean is_clickable(GtkWidget *widget) {
	/* A button that has nothing to do just now, such as the title over the chats of no space */
	if (gtk_widget_has_css_class(widget, "inert"))
		return FALSE;
	if (is_window_button(widget))
		return FALSE;
	switch (gtk_accessible_get_accessible_role(GTK_ACCESSIBLE(widget))) {
	case GTK_ACCESSIBLE_ROLE_BUTTON:
	case GTK_ACCESSIBLE_ROLE_TOGGLE_BUTTON:
	case GTK_ACCESSIBLE_ROLE_CHECKBOX:
	case GTK_ACCESSIBLE_ROLE_RADIO:
	case GTK_ACCESSIBLE_ROLE_SWITCH:
	case GTK_ACCESSIBLE_ROLE_LINK:
	case GTK_ACCESSIBLE_ROLE_TAB:
	case GTK_ACCESSIBLE_ROLE_MENU_ITEM:
	case GTK_ACCESSIBLE_ROLE_MENU_ITEM_CHECKBOX:
	case GTK_ACCESSIBLE_ROLE_MENU_ITEM_RADIO:
		return TRUE;
	default:
		/* A row to type in is marked too, but a click there only starts the typing */
		return (gtk_widget_has_css_class(widget, "activatable") && !GTK_IS_EDITABLE(widget))
			|| gtk_widget_has_css_class(widget, "day-number");
	}
}


/* An open menu lends its pointer to the whole window, and GTK leaves it at the last one shown when the mouse goes out */
static void reset_menu_pointer(GtkWidget *menu) {
	GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(menu));
	GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(menu));

	if (surface && seat)
		gdk_surface_set_device_cursor(surface, gdk_seat_get_pointer(seat), NULL);
}


/* Style sheets cannot set the mouse pointer in GTK, so a widget holds the hand while the mouse is over it */
static gboolean show_hand(GSignalInvocationHint *hint, guint count, const GValue *values, gpointer data) {
	GtkWidget *widget = g_value_get_object(&values[0]);
	gboolean was_hovered = g_value_get_flags(&values[1]) & GTK_STATE_FLAG_PRELIGHT;
	gboolean is_hovered = gtk_widget_get_state_flags(widget) & GTK_STATE_FLAG_PRELIGHT;

	if (is_hovered != was_hovered && is_clickable(widget))
		gtk_widget_set_cursor_from_name(widget, is_hovered ? "pointer" : NULL);
	if (was_hovered && !is_hovered && GTK_IS_POPOVER(widget))
		reset_menu_pointer(widget);
	return TRUE;
}


void show_hand_over_clickable(void) {
	/* Widget signals only exist once the widget class is set up, which may not have happened before the first window */
	gpointer widget_class = g_type_class_ref(GTK_TYPE_WIDGET);

	g_signal_add_emission_hook(g_signal_lookup("state-flags-changed", GTK_TYPE_WIDGET), 0, show_hand, NULL, NULL);
	g_type_class_unref(widget_class);
}
