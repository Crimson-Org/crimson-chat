#include "widgets/corner-button.h"


GtkWidget *create_corner_button(const char *icon, const char *tooltip) {
	GtkWidget *button = gtk_button_new_from_icon_name(icon);

	gtk_widget_add_css_class(button, "opaque");
	gtk_widget_add_css_class(button, "circular");
	gtk_widget_add_css_class(button, "corner-button");
	gtk_widget_set_tooltip_text(button, tooltip);
	gtk_widget_set_focus_on_click(button, FALSE);
	return button;
}


GtkWidget *create_corner_revealer(GtkWidget *child) {
	GtkWidget *revealer = gtk_revealer_new();

	gtk_widget_add_css_class(revealer, "corner");
	gtk_revealer_set_transition_type(GTK_REVEALER(revealer), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
	g_object_bind_property(revealer, "reveal-child", revealer, "can-target", G_BINDING_SYNC_CREATE);
	gtk_revealer_set_child(GTK_REVEALER(revealer), child);
	gtk_widget_set_halign(revealer, GTK_ALIGN_END);
	gtk_widget_set_valign(revealer, GTK_ALIGN_END);
	return revealer;
}


GtkWidget *create_counting_button(const char *icon, const char *tooltip, GCallback clicked, gpointer data) {
	GtkWidget *button = create_corner_button(icon, tooltip);
	GtkWidget *count = gtk_label_new(NULL), *overlay = gtk_overlay_new();

	gtk_widget_add_css_class(button, "counting-button");
	g_signal_connect_swapped(button, "clicked", clicked, data);
	gtk_widget_add_css_class(count, "corner-count");
	gtk_widget_set_halign(count, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(count, GTK_ALIGN_START);
	gtk_widget_set_can_target(count, FALSE);
	gtk_overlay_set_child(GTK_OVERLAY(overlay), button);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), count);
	GtkWidget *revealer = create_corner_revealer(overlay);
	g_object_set_data(G_OBJECT(revealer), "count", count);
	return revealer;
}


void show_counting_button(GtkWidget *revealer, gboolean is_shown, guint count) {
	GtkWidget *label = g_object_get_data(G_OBJECT(revealer), "count");
	g_autofree char *text = g_strdup_printf("%u", count);

	gtk_revealer_set_reveal_child(GTK_REVEALER(revealer), is_shown);
	/* A button that fades out keeps its number */
	if (!is_shown)
		return;
	gtk_label_set_text(GTK_LABEL(label), text);
	gtk_widget_set_visible(label, count > 0);
}
