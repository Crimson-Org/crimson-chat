#include "lang/en.h"
#include "rooms/room.h"
#include "widgets/questions.h"
#include "window/devices.h"


static gboolean is_this_verified(Session *session) {
	g_autoptr(CrimsonDevice) this = g_list_model_get_item(G_LIST_MODEL(session->devices), 0);

	return this && this->is_this && this->is_verified;
}


static void click_verify(GtkButton *button, Session *session) {
	start_verification(session, g_object_get_data(G_OBJECT(button), "device"));
}


/* What an accepted question signs out, kept apart from the row, which may go first */
typedef struct {
	Session *session;
	char *device;
} SignOut;


static void free_sign_out(gpointer data) {
	SignOut *sign_out = data;

	g_free(sign_out->device);
	g_free(sign_out);
}


static void sign_out_with(const char *password, gpointer data) {
	SignOut *sign_out = data;

	sign_out_device(sign_out->session, sign_out->device, password);
}


static void click_sign_out(GtkButton *button, Session *session) {
	const char *device = g_object_get_data(G_OBJECT(button), "device");
	g_autofree char *title = g_strdup_printf(TEXT_SIGN_OUT_DEVICE_TITLE,
		(const char *)g_object_get_data(G_OBJECT(button), "name"));

	if (session->confirms_on_page) {
		sign_out_device(session, device, "");
		gtk_widget_activate_action(GTK_WIDGET(button), "win.show-toast", "s", TEXT_SIGN_OUT_IN_BROWSER);
		return;
	}
	SignOut *sign_out = g_new(SignOut, 1);
	*sign_out = (SignOut){session, g_strdup(device)};
	const Question question = {.title = title, .accept = TEXT_SIGN_OUT, .hint = TEXT_PASSWORD, .is_secret = TRUE};
	ask_question(GTK_WIDGET(button), &question, sign_out_with, sign_out, free_sign_out);
}


static GtkWidget *add_device_button(GtkWidget *row, const char *label, CrimsonDevice *device, GCallback clicked,
	Session *session) {
	GtkWidget *button = gtk_button_new_with_label(label);

	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	g_object_set_data_full(G_OBJECT(button), "device", g_strdup(device->id), g_free);
	g_object_set_data_full(G_OBJECT(button), "name", g_strdup(device->name), g_free);
	g_signal_connect(button, "clicked", clicked, session);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
	return button;
}


static GtkWidget *create_device_row(gpointer item, gpointer data) {
	CrimsonDevice *device = item;
	Session *session = data;
	GtkWidget *row = adw_action_row_new();
	g_autofree char *seen = device->is_this ? g_strdup(TEXT_THIS_DEVICE)
		: device->seen > 0 ? describe_seen(device->seen) : g_strdup(TEXT_NEVER_SEEN);
	g_autofree char *detail = device->is_verified ? g_strdup(seen) : g_strdup_printf("%s - %s", seen, TEXT_NOT_CONFIRMED);

	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), device->name);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), detail);
	/* This device asks the others to confirm it, and once it is confirmed it can confirm them */
	if (!device->is_verified && device->can_verify && (device->is_this || is_this_verified(session)))
		gtk_widget_add_css_class(add_device_button(row, TEXT_CONFIRM_DEVICE, device, G_CALLBACK(click_verify), session),
			"suggested-action");
	if (!device->is_this)
		add_device_button(row, TEXT_SIGN_OUT, device, G_CALLBACK(click_sign_out), session);
	return row;
}


static void leave_devices(GtkWidget *group, Session *session) {
	forget_devices(session, GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(group), "follower")));
}


GtkWidget *create_devices_group(Session *session) {
	GtkWidget *group = adw_preferences_group_new();
	GtkWidget *list = gtk_list_box_new();

	adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), TEXT_DEVICES);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	gtk_list_box_bind_model(GTK_LIST_BOX(list), G_LIST_MODEL(session->devices), create_device_row, session, NULL);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), list);
	g_signal_connect(group, "destroy", G_CALLBACK(leave_devices), session);
	g_object_set_data(G_OBJECT(group), "follower", GUINT_TO_POINTER(follow_devices(session)));
	return group;
}
