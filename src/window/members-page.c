#include "lang/en.h"
#include "widgets/dialog-search.h"
#include "window/member-view.h"
#include "window/members-page.h"

typedef struct {
	MemberList *list;
	MemberOpened opened;
	gpointer data;
	GtkWidget *view;
} MembersPage;


static void open_member(GtkWidget *list, CrimsonRoom *member, gpointer data) {
	MembersPage *page = data;
	page->opened(member, page->data);
}


/* Enter opens the first person found, once the list answers what is typed */
static void open_first(GtkSearchEntry *search, MembersPage *page) {
	g_autoptr(CrimsonRoom) first = g_list_model_get_item(G_LIST_MODEL(page->list->people), 0);

	if (first && !page->list->is_finding)
		page->opened(first, page->data);
}


/* What a new search finds starts at its first person */
static void follow_search(GtkSearchEntry *search, MembersPage *page) {
	find_members(page->list, gtk_editable_get_text(GTK_EDITABLE(search)));
	scroll_members_to_top(page->view);
}


AdwNavigationPage *create_members_page(MemberList *list, MemberOpened opened, gpointer data) {
	static const PeopleKind KIND = {.open = open_member, .has_groups = TRUE};
	MembersPage *members = g_new0(MembersPage, 1);
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *search = create_dialog_search(TEXT_FIND_MEMBER);

	*members = (MembersPage){list, opened, data, create_member_view(list, &KIND, members)};
	g_object_set_data_full(G_OBJECT(view), "members", members, g_free);
	g_signal_connect(search, "search-changed", G_CALLBACK(follow_search), members);
	g_signal_connect(search, "activate", G_CALLBACK(open_first), members);
	gtk_search_entry_set_key_capture_widget(GTK_SEARCH_ENTRY(search), view);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), search);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), members->view);

	AdwNavigationPage *page = adw_navigation_page_new_with_tag(view, TEXT_MEMBERS_TITLE, "members");
	g_signal_connect_swapped(page, "showing", G_CALLBACK(gtk_widget_grab_focus), search);
	return page;
}
