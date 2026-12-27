#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "widgets/day-picker.h"
#include "widgets/dialog-search.h"
#include "widgets/dialog-toasts.h"
#include "window/message-search.h"

typedef struct {
	Session *session;
	AdwDialog *dialog;
	GtkWidget *search, *pages, *none, *more;
	char *room_id;
	MessagePicked found;
	gpointer data;
} MessageSearch;

/* The open search, or NULL */
static AdwDialog *open_search;


/* The search goes with its dialog, so what it knows is kept */
static void pick_found(CrimsonMessage *message, gpointer data) {
	MessageSearch *search = data;
	g_autoptr(CrimsonMessage) picked = g_object_ref(message);
	MessagePicked found = search->found;
	gpointer finder = search->data;

	adw_dialog_close(search->dialog);
	found(picked, finder);
}


static void show_page(MessageSearch *search, const char *name) {
	gtk_stack_set_visible_child_name(GTK_STACK(search->pages), name);
}


static void follow_found(GListModel *found, guint position, guint removed, guint added, AdwDialog *dialog) {
	MessageSearch *search = g_object_get_data(G_OBJECT(dialog), "search");
	const char *text = gtk_editable_get_text(GTK_EDITABLE(search->search));

	gboolean has_found = g_list_model_get_n_items(found) > 0;

	show_page(search, has_found ? "found" : !text[0] ? "start" : search->session->is_finding ? "searching"
		: search->session->has_finding_failed ? "failed" : "none");
	adw_status_page_set_description(ADW_STATUS_PAGE(search->none),
		search->session->has_searched_all ? NULL : TEXT_NO_MESSAGES_FOUND_DETAIL);
	/* The server goes further back than what shows already */
	gtk_widget_set_visible(search->more, has_found && search->session->is_finding);
}


static void follow_search(GtkSearchEntry *entry, MessageSearch *search) {
	const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));

	/* What was found before stays while the next answer is on its way */
	if (text[0] && g_list_model_get_n_items(G_LIST_MODEL(search->session->found)) == 0)
		show_page(search, "searching");
	find_messages(search->session, search->room_id, text);
}


static void free_search(gpointer data) {
	MessageSearch *search = data;

	g_free(search->room_id);
	g_free(search);
}


static GtkWidget *create_note_page(const char *icon, const char *title, const char *detail) {
	GtkWidget *page = adw_status_page_new();

	adw_status_page_set_icon_name(ADW_STATUS_PAGE(page), icon);
	adw_status_page_set_title(ADW_STATUS_PAGE(page), title);
	adw_status_page_set_description(ADW_STATUS_PAGE(page), detail);
	gtk_widget_add_css_class(page, "compact");
	return page;
}


static GtkWidget *create_day_button(void) {
	GtkWidget *button = gtk_menu_button_new(), *content = adw_button_content_new();

	adw_button_content_set_icon_name(ADW_BUTTON_CONTENT(content), "crimson-calendar-symbolic");
	adw_button_content_set_label(ADW_BUTTON_CONTENT(content), TEXT_GO_TO_DATE);
	gtk_menu_button_set_child(GTK_MENU_BUTTON(button), content);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), create_day_popover(0));
	gtk_widget_add_css_class(button, "pill");
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(button, GTK_ALIGN_START);
	gtk_widget_set_margin_top(button, SPACING_WIDE);
	return button;
}


void search_messages(GtkWidget *parent, Session *session, const char *chat_name, MessagePicked found, gpointer data) {
	const int WIDTH = 440, HEIGHT = 620, MORE_SIZE = 18, MORE_MARGIN = 9;
	MessageSearch *search = g_new0(MessageSearch, 1);
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *header = adw_header_bar_new();
	GtkWidget *spinner = create_loading_spinner();

	*search = (MessageSearch){.session = session, .dialog = adw_dialog_new(), .search = create_dialog_search(TEXT_FIND_WORDS),
		.pages = gtk_stack_new(), .more = create_loading_spinner(), .room_id = g_strdup(session->open_room_id),
		.found = found, .data = data};
	g_list_store_remove_all(session->found);
	g_object_set_data_full(G_OBJECT(search->dialog), "search", search, free_search);
	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
	gtk_stack_add_named(GTK_STACK(search->pages), create_day_button(), "start");
	gtk_stack_add_named(GTK_STACK(search->pages), spinner, "searching");
	gtk_stack_add_named(GTK_STACK(search->pages), create_message_list(G_LIST_MODEL(session->found),
		create_summary_row, pick_found, search), "found");
	search->none = create_note_page("edit-find-symbolic", TEXT_NO_MESSAGES_FOUND, NULL);
	gtk_stack_add_named(GTK_STACK(search->pages), search->none, "none");
	gtk_stack_add_named(GTK_STACK(search->pages), create_note_page("dialog-warning-symbolic", TEXT_SEARCH_FAILED,
		TEXT_SEARCH_FAILED_DETAIL), "failed");
	g_signal_connect(search->search, "search-changed", G_CALLBACK(follow_search), search);
	g_signal_connect_object(session->found, "items-changed", G_CALLBACK(follow_found), search->dialog, G_CONNECT_DEFAULT);
	adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), adw_window_title_new(TEXT_SEARCH_MESSAGES, chat_name));
	gtk_widget_set_visible(search->more, FALSE);
	gtk_widget_set_size_request(search->more, MORE_SIZE, MORE_SIZE);
	gtk_widget_set_margin_start(search->more, MORE_MARGIN);
	adw_header_bar_pack_start(ADW_HEADER_BAR(header), search->more);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), search->search);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), search->pages);
	adw_dialog_set_title(search->dialog, TEXT_SEARCH_MESSAGES);
	adw_dialog_set_content_width(search->dialog, WIDTH);
	adw_dialog_set_content_height(search->dialog, HEIGHT);
	set_dialog_content(search->dialog, view);
	adw_dialog_set_focus(search->dialog, search->search);
	g_set_weak_pointer(&open_search, search->dialog);
	adw_dialog_present(search->dialog, parent);
}


void close_message_search(void) {
	if (open_search)
		adw_dialog_force_close(open_search);
}
