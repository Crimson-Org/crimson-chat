#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "rooms/room-row.h"
#include "widgets/dialog-search.h"
#include "widgets/dialog-toasts.h"
#include "widgets/over-chat.h"
#include "window/forward.h"

typedef struct {
	Session *session;
	AdwDialog *dialog;
	/* Either the messages to forward or what to share */
	char **event_ids;
	CrimsonRoom *subject;
	GtkWidget *parent, *pages;
	gboolean is_done;
} ForwardPrompt;


static void finish_prompt(ForwardPrompt *prompt) {
	GtkWidget *holder = prompt->subject ? gtk_widget_get_ancestor(prompt->parent, ADW_TYPE_DIALOG) : NULL;

	adw_dialog_close(prompt->dialog);
	if (holder)
		adw_dialog_close(ADW_DIALOG(holder));
}


static void click_copy_link(GtkButton *button, ForwardPrompt *prompt) {
	ask_for_link(prompt->session, prompt->subject->id, NULL);
	finish_prompt(prompt);
}


/* Another click or Enter while the dialog slides away sends nothing more */
static void send_to(ForwardPrompt *prompt, CrimsonRoom *room) {
	if (prompt->is_done)
		return;
	prompt->is_done = TRUE;
	if (prompt->subject) {
		share(prompt->session, prompt->subject, room->id);
	} else {
		forward_messages(prompt->session, (const char *const *)prompt->event_ids, room->id);
		gtk_widget_activate_action(prompt->parent, "win.end-selection", NULL);
	}
	finish_prompt(prompt);
}


static void pick_chat(GtkListBox *list, GtkListBoxRow *row, ForwardPrompt *prompt) {
	g_autoptr(CrimsonRoom) room = g_list_model_get_item(G_LIST_MODEL(prompt->session->targets),
		gtk_list_box_row_get_index(row));

	if (room)
		send_to(prompt, room);
}


/* Enter picks the first chat found for what is typed */
static void pick_first(GtkSearchEntry *search, ForwardPrompt *prompt) {
	const char *typed = gtk_editable_get_text(GTK_EDITABLE(search));
	g_autoptr(CrimsonRoom) first = g_list_model_get_item(G_LIST_MODEL(prompt->session->targets), 0);

	if (first && typed[0] && g_strcmp0(typed, prompt->session->targets_text) == 0)
		send_to(prompt, first);
}


static GtkWidget *create_chat_row(gpointer item, gpointer data) {
	CrimsonRoom *room = item;
	GtkWidget *row = create_picture_row(room->name, room->avatar);

	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
	return row;
}


static void follow_search(GtkSearchEntry *search, ForwardPrompt *prompt) {
	find_targets(prompt->session, gtk_editable_get_text(GTK_EDITABLE(search)));
}


static void follow_targets(GListModel *targets, guint position, guint removed, guint added, GtkStack *pages) {
	gtk_stack_set_visible_child_name(pages, g_list_model_get_n_items(targets) > 0 ? "list" : "none");
}


static void free_prompt(gpointer data) {
	ForwardPrompt *prompt = data;
	g_strfreev(prompt->event_ids);
	g_clear_object(&prompt->subject);
	g_object_unref(prompt->parent);
	g_free(prompt);
}


static void open_prompt(GtkWidget *parent, Session *session, const char *const *event_ids, CrimsonRoom *subject) {
	const int WIDTH = 420, HEIGHT = 560;
	ForwardPrompt *prompt = g_new(ForwardPrompt, 1);
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *search = create_dialog_search(TEXT_FIND_CHAT);
	GtkWidget *scroller = gtk_scrolled_window_new();
	GtkWidget *list = gtk_list_box_new();

	GtkWidget *header = adw_header_bar_new();

	*prompt = (ForwardPrompt){session, adw_dialog_new(), g_strdupv((char **)event_ids), subject ? g_object_ref(subject) : NULL,
		g_object_ref(parent), gtk_stack_new(), FALSE};
	if (subject) {
		GtkWidget *copy = gtk_button_new_with_label(TEXT_COPY_LINK);
		g_signal_connect(copy, "clicked", G_CALLBACK(click_copy_link), prompt);
		adw_header_bar_pack_start(ADW_HEADER_BAR(header), copy);
	}
	g_object_set_data_full(G_OBJECT(prompt->dialog), "prompt", prompt, free_prompt);
	if (!subject)
		keep_over_chat(prompt->dialog);
	/* The chats are found on this computer at once, so nothing waits for a pause in the typing */
	gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(search), 0);
	g_signal_connect(search, "search-changed", G_CALLBACK(follow_search), prompt);
	g_signal_connect(search, "activate", G_CALLBACK(pick_first), prompt);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	gtk_widget_set_valign(list, GTK_ALIGN_START);
	gtk_widget_set_margin_top(list, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(list, SPACING_NORMAL);
	gtk_widget_set_margin_start(list, SPACING_NORMAL);
	gtk_widget_set_margin_end(list, SPACING_NORMAL);
	gtk_list_box_bind_model(GTK_LIST_BOX(list), G_LIST_MODEL(session->targets), create_chat_row, NULL, NULL);
	g_signal_connect(list, "row-activated", G_CALLBACK(pick_chat), prompt);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), list);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), search);
	GtkWidget *none = adw_status_page_new();
	adw_status_page_set_icon_name(ADW_STATUS_PAGE(none), "edit-find-symbolic");
	adw_status_page_set_title(ADW_STATUS_PAGE(none), TEXT_NO_CHATS_FOUND);
	gtk_widget_add_css_class(none, "compact");
	gtk_stack_add_named(GTK_STACK(prompt->pages), scroller, "list");
	gtk_stack_add_named(GTK_STACK(prompt->pages), none, "none");
	g_list_store_remove_all(session->targets);
	gtk_stack_set_visible_child_name(GTK_STACK(prompt->pages), "list");
	g_signal_connect_object(session->targets, "items-changed", G_CALLBACK(follow_targets), prompt->pages, G_CONNECT_DEFAULT);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), prompt->pages);
	adw_dialog_set_title(prompt->dialog, subject ? TEXT_SHARE_WITH : TEXT_FORWARD_TO);
	adw_dialog_set_content_width(prompt->dialog, WIDTH);
	adw_dialog_set_content_height(prompt->dialog, HEIGHT);
	set_dialog_content(prompt->dialog, view);
	adw_dialog_set_focus(prompt->dialog, search);
	find_targets(session, "");
	adw_dialog_present(prompt->dialog, parent);
}


void ask_where_to_forward(GtkWidget *parent, Session *session, const char *const *event_ids) {
	open_prompt(parent, session, event_ids, NULL);
}


void ask_where_to_share(GtkWidget *parent, Session *session, CrimsonRoom *subject) {
	open_prompt(parent, session, NULL, subject);
}
