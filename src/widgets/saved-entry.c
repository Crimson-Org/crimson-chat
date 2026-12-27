#include "widgets/saved-entry.h"


static void end_writing(AdwEntryRow *row, gpointer data) {
	GtkWidget *dialog = gtk_widget_get_ancestor(GTK_WIDGET(row), ADW_TYPE_DIALOG);

	if (dialog)
		adw_dialog_set_focus(ADW_DIALOG(dialog), NULL);
}


GtkWidget *create_saved_entry(void) {
	GtkWidget *row = adw_entry_row_new();

	adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(row), TRUE);
	g_signal_connect_after(row, "apply", G_CALLBACK(end_writing), NULL);
	return row;
}
