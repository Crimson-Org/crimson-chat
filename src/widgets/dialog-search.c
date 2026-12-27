#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "widgets/dialog-search.h"


static void leave_dialog(GtkSearchEntry *search, gpointer data) {
	GtkWidget *pages = gtk_widget_get_ancestor(GTK_WIDGET(search), ADW_TYPE_NAVIGATION_VIEW);

	if (!pages || !adw_navigation_view_pop(ADW_NAVIGATION_VIEW(pages)))
		adw_dialog_close(ADW_DIALOG(gtk_widget_get_ancestor(GTK_WIDGET(search), ADW_TYPE_DIALOG)));
}


GtkWidget *create_dialog_search(const char *placeholder) {
	GtkWidget *search = gtk_search_entry_new();

	gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), placeholder);
	gtk_widget_set_margin_start(search, SPACING_NORMAL);
	gtk_widget_set_margin_end(search, SPACING_NORMAL);
	g_signal_connect(search, "stop-search", G_CALLBACK(leave_dialog), NULL);
	return search;
}
