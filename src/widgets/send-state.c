#include "common/widgets/loading.h"
#include "lang/en.h"
#include "widgets/send-state.h"


GtkWidget *create_send_state(void) {
	const int SIZE = 16;
	GtkWidget *state = gtk_overlay_new();
	GtkWidget *ticks = gtk_image_new();
	GtkWidget *spinner = create_loading_spinner();

	gtk_image_set_pixel_size(GTK_IMAGE(ticks), SIZE);
	gtk_widget_set_size_request(spinner, SIZE, SIZE);
	/* The spinner takes the place of the ticks, so nothing moves once the message is sent */
	gtk_overlay_set_child(GTK_OVERLAY(state), ticks);
	gtk_overlay_add_overlay(GTK_OVERLAY(state), spinner);
	g_object_set_data(G_OBJECT(state), "spinner", spinner);
	return state;
}


void show_send_state(GtkWidget *state, gboolean is_sending, gboolean failed, gboolean is_read) {
	GtkWidget *ticks = gtk_overlay_get_child(GTK_OVERLAY(state));
	const char *name = is_sending ? TEXT_SENDING : failed ? TEXT_NOT_SENT : is_read ? TEXT_SEEN : TEXT_SENT;

	gtk_widget_set_opacity(ticks, is_sending ? 0 : 1);
	gtk_widget_set_visible(g_object_get_data(G_OBJECT(state), "spinner"), is_sending);
	gtk_image_set_from_icon_name(GTK_IMAGE(ticks), failed ? "crimson-failed-symbolic"
		: is_read ? "crimson-read-symbolic" : "crimson-sent-symbolic");
	gtk_accessible_update_property(GTK_ACCESSIBLE(ticks), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
}
