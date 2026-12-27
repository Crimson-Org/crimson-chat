#include <adwaita.h>

#include "lang/en.h"
#include "window/change-password.h"

typedef struct {
	Session *session;
	AdwAlertDialog *dialog;
	GtkEditable *old, *new;
} PasswordPrompt;


static void follow_typing(GtkEditable *entry, PasswordPrompt *prompt) {
	gboolean is_filled = gtk_editable_get_text(prompt->old)[0] && gtk_editable_get_text(prompt->new)[0];

	adw_alert_dialog_set_response_enabled(prompt->dialog, "change", is_filled);
}


static void answer(AdwAlertDialog *dialog, const char *response, PasswordPrompt *prompt) {
	if (g_str_equal(response, "change"))
		change_password(prompt->session, gtk_editable_get_text(prompt->old), gtk_editable_get_text(prompt->new));
}


static GtkEditable *add_password(GtkWidget *list, const char *title, PasswordPrompt *prompt) {
	GtkWidget *entry = adw_password_entry_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(entry), title);
	adw_entry_row_set_activates_default(ADW_ENTRY_ROW(entry), TRUE);
	g_signal_connect(entry, "changed", G_CALLBACK(follow_typing), prompt);
	gtk_list_box_append(GTK_LIST_BOX(list), entry);
	return GTK_EDITABLE(entry);
}


void ask_new_password(GtkWidget *parent, Session *session) {
	PasswordPrompt *prompt = g_new(PasswordPrompt, 1);
	GtkWidget *list = gtk_list_box_new();

	prompt->session = session;
	prompt->dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(TEXT_CHANGE_PASSWORD, TEXT_CHANGE_PASSWORD_DESCRIPTION));
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	prompt->old = add_password(list, TEXT_OLD_PASSWORD, prompt);
	prompt->new = add_password(list, TEXT_NEW_PASSWORD, prompt);
	adw_alert_dialog_set_extra_child(prompt->dialog, list);
	adw_alert_dialog_add_responses(prompt->dialog, "cancel", TEXT_CANCEL, "change", TEXT_CHANGE, NULL);
	adw_alert_dialog_set_response_appearance(prompt->dialog, "change", ADW_RESPONSE_SUGGESTED);
	adw_alert_dialog_set_response_enabled(prompt->dialog, "change", FALSE);
	adw_alert_dialog_set_default_response(prompt->dialog, "change");
	adw_alert_dialog_set_close_response(prompt->dialog, "cancel");
	g_object_set_data_full(G_OBJECT(prompt->dialog), "prompt", prompt, g_free);
	g_signal_connect(prompt->dialog, "response", G_CALLBACK(answer), prompt);
	adw_dialog_present(ADW_DIALOG(prompt->dialog), parent);
}
