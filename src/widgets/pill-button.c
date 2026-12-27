#include <adwaita.h>

#include "common/widgets/loading.h"
#include "widgets/pill-button.h"

#define LABEL_KEY "busy-label"
#define SPINNER_KEY "busy-spinner"


static void show_wait(gpointer button) {
	gtk_widget_set_opacity(g_object_get_data(G_OBJECT(button), LABEL_KEY), 0);
	gtk_widget_add_css_class(button, "busy");
}


GtkWidget *create_pill_button(const char *text, const char *style) {
	GtkWidget *button = gtk_button_new_with_label(text);

	if (style)
		gtk_widget_add_css_class(button, style);
	gtk_widget_add_css_class(button, "pill");
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	return button;
}


GtkWidget *create_busy_button(const char *text, const char *style) {
	const int SPINNER_SIZE = 20;
	GtkWidget *button = create_pill_button(text, style), *overlay = gtk_overlay_new();
	GtkWidget *label = gtk_label_new(text), *spinner = adw_spinner_new();

	gtk_widget_set_size_request(spinner, SPINNER_SIZE, SPINNER_SIZE);
	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_visible(spinner, FALSE);
	reveal_after_delay(spinner, G_CALLBACK(show_wait), button);
	gtk_overlay_set_child(GTK_OVERLAY(overlay), label);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), spinner);
	gtk_button_set_child(GTK_BUTTON(button), overlay);
	gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
	g_object_set_data(G_OBJECT(button), LABEL_KEY, label);
	g_object_set_data(G_OBJECT(button), SPINNER_KEY, spinner);
	return button;
}


void set_button_busy(GtkWidget *button, gboolean is_busy) {
	gtk_widget_set_visible(g_object_get_data(G_OBJECT(button), SPINNER_KEY), is_busy);
	if (is_busy)
		return;
	gtk_widget_set_opacity(g_object_get_data(G_OBJECT(button), LABEL_KEY), 1);
	gtk_widget_remove_css_class(button, "busy");
}
