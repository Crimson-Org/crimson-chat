#include "common/widgets/loading.h"
#include "lang/en.h"
#include "window/member-view.h"

typedef struct {
	MemberList *list;
	GtkWidget *pages, *people;
	GtkAdjustment *scroll;
	/* The members last watched, which start at the first and end before the last */
	guint first, last;
} MemberView;


/* The server is asked about each person, so only those in view are watched. The headings make the rows unlike in height, so
 * this takes some more above, and whole steps keep a list that scrolls from asking for each new row */
static void watch_in_view(GtkAdjustment *scroll, MemberView *view) {
	const guint STEP = 10;
	guint count = g_list_model_get_n_items(G_LIST_MODEL(view->list->people));
	double height = gtk_adjustment_get_upper(scroll), top = gtk_adjustment_get_value(scroll);
	double page = gtk_adjustment_get_page_size(scroll);

	if (count == 0 || height <= 0)
		return;
	guint first = (guint)(MAX(top - page / 2, 0) / height * count) / STEP * STEP;
	guint last = MIN(((guint)((top + page) / height * count) / STEP + 1) * STEP, count);
	if (first == view->first && last == view->last)
		return;
	view->first = first;
	view->last = last;
	watch_members(view->list, first, last - first);
}


static void load_near_end(GtkAdjustment *scroll, MemberView *view) {
	const double SCREENS_AHEAD = 1.0;
	double page = gtk_adjustment_get_page_size(scroll);
	double below = gtk_adjustment_get_upper(scroll) - gtk_adjustment_get_value(scroll) - page;

	if (below <= page * SCREENS_AHEAD)
		load_more_members(view->list);
}


static void show_state(MemberView *view) {
	gboolean has_people = g_list_model_get_n_items(G_LIST_MODEL(view->list->people)) > 0;

	gtk_stack_set_visible_child_name(GTK_STACK(view->pages), has_people ? "list"
		: view->list->is_finding ? "loading" : "none");
}


static void follow_people(GListModel *people, guint position, guint removed, guint added, GtkWidget *pages) {
	MemberView *view = g_object_get_data(G_OBJECT(pages), "member-view");

	show_state(view);
	/* The same places may hold others now */
	view->first = view->last = 0;
	watch_in_view(view->scroll, view);
}


static void free_view(gpointer data) {
	MemberView *view = data;

	g_signal_handlers_disconnect_by_data(view->scroll, view);
	g_object_unref(view->scroll);
	g_free(view);
}


void scroll_members_to_top(GtkWidget *pages) {
	scroll_people_to_top(((MemberView *)g_object_get_data(G_OBJECT(pages), "member-view"))->people);
}


GtkWidget *create_member_view(MemberList *list, const PeopleKind *kind, gpointer data) {
	MemberView *view = g_new0(MemberView, 1);
	GtkWidget *people = create_people_list(list->session, G_LIST_MODEL(list->people), kind, data);
	GtkWidget *spinner = create_loading_spinner();
	GtkWidget *none = adw_status_page_new();

	*view = (MemberView){.list = list, .pages = gtk_stack_new(), .people = people,
		.scroll = g_object_ref(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(people)))};
	g_object_set_data_full(G_OBJECT(view->pages), "member-view", view, free_view);
	g_signal_connect(view->scroll, "value-changed", G_CALLBACK(load_near_end), view);
	g_signal_connect(view->scroll, "value-changed", G_CALLBACK(watch_in_view), view);
	g_signal_connect(view->scroll, "changed", G_CALLBACK(watch_in_view), view);
	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
	adw_status_page_set_title(ADW_STATUS_PAGE(none), TEXT_NO_MEMBERS);
	gtk_widget_add_css_class(none, "compact");
	gtk_stack_add_named(GTK_STACK(view->pages), people, "list");
	gtk_stack_add_named(GTK_STACK(view->pages), spinner, "loading");
	gtk_stack_add_named(GTK_STACK(view->pages), none, "none");
	g_signal_connect_object(list->people, "items-changed", G_CALLBACK(follow_people), view->pages, G_CONNECT_DEFAULT);
	show_state(view);
	return view->pages;
}
