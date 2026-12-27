#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "rooms/room-row.h"
#include "widgets/dialog-search.h"
#include "window/space-chats.h"

typedef struct {
	Session *session;
	char *space_id;
	GtkWidget *search;
	/* The checks follow the server rather than the user */
	gboolean is_showing;
} SpaceChats;


static const char *read_search(SpaceChats *chats) {
	return gtk_editable_get_text(GTK_EDITABLE(chats->search));
}


static void toggle_chat(GtkCheckButton *check, SpaceChats *chats) {
	CrimsonRoom *room = g_object_get_data(G_OBJECT(check), "room");

	if (!chats->is_showing)
		set_in_space(chats->session, chats->space_id, room->id, gtk_check_button_get_active(check), read_search(chats));
}


static GtkWidget *create_row(gpointer item, gpointer data) {
	CrimsonRoom *room = item;
	GtkWidget *row = create_picture_row(room->name, room->avatar);
	GtkWidget *check = gtk_check_button_new();

	gtk_check_button_set_active(GTK_CHECK_BUTTON(check), room->is_in_space);
	gtk_widget_set_valign(check, GTK_ALIGN_CENTER);
	g_object_set_data_full(G_OBJECT(check), "room", g_object_ref(room), g_object_unref);
	g_signal_connect(check, "toggled", G_CALLBACK(toggle_chat), data);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), check);
	adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), check);
	return row;
}


/* A chat that could not be moved comes back as it was, which keeps its row, so each answer sets the checks again */
static void show_checks(GListModel *rooms, guint position, guint removed, guint added, GtkListBox *list) {
	SpaceChats *chats = g_object_get_data(G_OBJECT(list), "space-chats");
	GtkListBoxRow *row;

	chats->is_showing = TRUE;
	for (int index = 0; (row = gtk_list_box_get_row_at_index(list, index)); index++) {
		GtkWidget *check = adw_action_row_get_activatable_widget(ADW_ACTION_ROW(row));
		CrimsonRoom *room = g_object_get_data(G_OBJECT(check), "room");
		gtk_check_button_set_active(GTK_CHECK_BUTTON(check), room->is_in_space);
	}
	chats->is_showing = FALSE;
}


static void list_chats(gpointer widget, SpaceChats *chats) {
	find_space_chats(chats->session, chats->space_id, read_search(chats));
}


static void free_chats(gpointer data) {
	SpaceChats *chats = data;

	g_free(chats->space_id);
	g_free(chats);
}


AdwNavigationPage *create_space_chats_page(Session *session, const char *space_id) {
	SpaceChats *chats = g_new(SpaceChats, 1);
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *scroller = gtk_scrolled_window_new();
	GtkWidget *list = gtk_list_box_new();
	AdwNavigationPage *page = adw_navigation_page_new_with_tag(view, TEXT_ROOMS, "chats");

	*chats = (SpaceChats){session, g_strdup(space_id), create_dialog_search(TEXT_FIND_CHAT), FALSE};
	g_object_set_data_full(G_OBJECT(page), "space-chats", chats, free_chats);
	g_signal_connect(chats->search, "search-changed", G_CALLBACK(list_chats), chats);
	g_signal_connect(page, "showing", G_CALLBACK(list_chats), chats);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	gtk_widget_set_valign(list, GTK_ALIGN_START);
	gtk_widget_set_margin_top(list, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(list, SPACING_LARGE);
	gtk_widget_set_margin_start(list, SPACING_NORMAL);
	gtk_widget_set_margin_end(list, SPACING_NORMAL);
	gtk_list_box_bind_model(GTK_LIST_BOX(list), G_LIST_MODEL(session->space_chats), create_row, chats, NULL);
	g_object_set_data(G_OBJECT(list), "space-chats", chats);
	g_signal_connect_object(session->space_chats, "items-changed", G_CALLBACK(show_checks), list, G_CONNECT_DEFAULT);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), list);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), chats->search);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), scroller);
	return page;
}
