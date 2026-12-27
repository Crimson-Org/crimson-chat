#include "widgets/text-scroll.h"


void scroll_text_with_keyboard(GtkWidget *scroller) {
	GtkWidget *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroller));
	GtkEventController *keys = gtk_shortcut_controller_new();
	static const struct {
		guint key;
		GtkScrollType step;
	} STEPS[] = {
		{GDK_KEY_Up, GTK_SCROLL_STEP_UP}, {GDK_KEY_Down, GTK_SCROLL_STEP_DOWN},
		{GDK_KEY_Page_Up, GTK_SCROLL_PAGE_UP}, {GDK_KEY_Page_Down, GTK_SCROLL_PAGE_DOWN},
		{GDK_KEY_Home, GTK_SCROLL_START}, {GDK_KEY_End, GTK_SCROLL_END},
	};

	for (guint index = 0; index < G_N_ELEMENTS(STEPS); index++)
		gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new_with_arguments(
			gtk_keyval_trigger_new(STEPS[index].key, 0), gtk_signal_action_new("scroll-child"), "(ib)",
			STEPS[index].step, FALSE));
	/* The list would take the keys first once a click put the keyboard in a text */
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	gtk_widget_add_controller(scroller, keys);
	gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(viewport), FALSE);
	gtk_widget_set_focusable(scroller, TRUE);
	g_signal_connect(scroller, "map", G_CALLBACK(gtk_widget_grab_focus), NULL);
}
