#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "rooms/people-list.h"
#include "widgets/list-top.h"

typedef struct {
	Session *session;
	const PeopleKind *kind;
	gpointer data;
	ListTop *top;
} PeopleList;

typedef struct {
	const PeopleKind *kind;
	AdwAvatar *avatar;
	GtkWidget *dot;
	GtkLabel *name, *detail;
	/* The status of the person in the row, or NULL for a row that shows nobody */
	CrimsonStatus *status;
} PersonRow;


static GtkLabel *add_text(GtkWidget *texts) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_box_append(GTK_BOX(texts), label);
	return GTK_LABEL(label);
}


static void set_up_row(GtkSignalListItemFactory *factory, GtkListItem *item, PeopleList *list) {
	const int AVATAR_SIZE = 40;
	PersonRow *row = g_new0(PersonRow, 1);
	/* A rich list spaces what its rows hold */
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, list->kind->is_sidebar ? SPACING_SNUG : 0);
	GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL);

	GtkWidget *picture = gtk_overlay_new();

	row->kind = list->kind;
	row->avatar = ADW_AVATAR(adw_avatar_new(AVATAR_SIZE, NULL, TRUE));
	row->dot = adw_bin_new();
	gtk_widget_add_css_class(row->dot, "status-dot");
	gtk_widget_set_halign(row->dot, GTK_ALIGN_END);
	gtk_widget_set_valign(row->dot, GTK_ALIGN_END);
	gtk_overlay_set_child(GTK_OVERLAY(picture), GTK_WIDGET(row->avatar));
	gtk_overlay_add_overlay(GTK_OVERLAY(picture), row->dot);
	row->name = add_text(texts);
	row->detail = add_text(texts);
	gtk_widget_set_hexpand(GTK_WIDGET(row->name), TRUE);
	gtk_widget_add_css_class(GTK_WIDGET(row->detail), list->kind->describe ? list->kind->detail_class : "active-status");
	gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(box), picture);
	gtk_box_append(GTK_BOX(box), texts);
	if (!list->kind->is_sidebar)
		gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name("go-next-symbolic"));
	g_object_set_data_full(G_OBJECT(item), "row", row, g_free);
	gtk_list_item_set_child(item, box);
}


static void show_detail(PersonRow *row, const char *detail) {
	gtk_label_set_text(row->detail, detail);
	gtk_widget_set_visible(GTK_WIDGET(row->detail), detail[0] != '\0');
}


static void show_status(CrimsonStatus *status, PersonRow *row) {
	gtk_widget_set_visible(row->dot, status->is_active || status->is_online);
	if (!row->kind->describe)
		show_detail(row, status->is_active ? TEXT_ACTIVE : "");
}


static void bind_row(GtkSignalListItemFactory *factory, GtkListItem *item, PeopleList *list) {
	PersonRow *row = g_object_get_data(G_OBJECT(item), "row");
	CrimsonRoom *person = gtk_list_item_get_item(item);

	show_avatar(row->avatar, person->name, person->avatar);
	gtk_label_set_text(row->name, person->name);
	gtk_list_item_set_accessible_label(item, person->name);
	if (list->kind->describe) {
		g_autofree char *detail = list->kind->describe(person);
		show_detail(row, detail);
	}
	row->status = g_object_ref(get_status(list->session, person->id));
	g_signal_connect(row->status, "changed", G_CALLBACK(show_status), row);
	show_status(row->status, row);
}


static void unbind_row(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data) {
	PersonRow *row = g_object_get_data(G_OBJECT(item), "row");

	g_signal_handlers_disconnect_by_data(row->status, row);
	g_clear_object(&row->status);
}


static void open_picked(GtkListView *view, guint position, PeopleList *list) {
	g_autoptr(CrimsonRoom) person = g_list_model_get_item(G_LIST_MODEL(gtk_list_view_get_model(view)), position);

	if (person)
		list->kind->open(GTK_WIDGET(view), person, list->data);
}


static int compare_groups(gconstpointer first, gconstpointer second, gpointer data) {
	return (int)((const CrimsonRoom *)first)->group - (int)((const CrimsonRoom *)second)->group;
}


/* The people arrive group by group, so the sorter only marks where each begins */
static GListModel *mark_groups(GListModel *people) {
	GtkSortListModel *groups = gtk_sort_list_model_new(people, NULL);
	g_autoptr(GtkCustomSorter) sorter = gtk_custom_sorter_new(compare_groups, NULL, NULL);

	gtk_sort_list_model_set_section_sorter(groups, GTK_SORTER(sorter));
	return G_LIST_MODEL(groups);
}


static void set_up_heading(GtkSignalListItemFactory *factory, GtkListHeader *header, gpointer data) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_widget_add_css_class(label, "people-heading");
	gtk_list_header_set_child(header, label);
}


static void bind_heading(GtkSignalListItemFactory *factory, GtkListHeader *header, gpointer data) {
	CrimsonRoom *first = gtk_list_header_get_item(header);

	gtk_label_set_text(GTK_LABEL(gtk_list_header_get_child(header)), name_member_group(first->group));
}


static void add_headings(GtkListView *view) {
	g_autoptr(GtkListItemFactory) factory = gtk_signal_list_item_factory_new();

	g_signal_connect(factory, "setup", G_CALLBACK(set_up_heading), NULL);
	g_signal_connect(factory, "bind", G_CALLBACK(bind_heading), NULL);
	gtk_list_view_set_header_factory(view, factory);
}


static void make_card(GtkWidget *scroller) {
	gtk_widget_add_css_class(scroller, "card");
	gtk_widget_set_overflow(scroller, GTK_OVERFLOW_HIDDEN);
	gtk_widget_set_valign(scroller, GTK_ALIGN_START);
	gtk_widget_set_margin_top(scroller, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(scroller, SPACING_NORMAL);
	gtk_widget_set_margin_start(scroller, SPACING_NORMAL);
	gtk_widget_set_margin_end(scroller, SPACING_NORMAL);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), TRUE);
}


GtkWidget *create_people_list(Session *session, GListModel *people, const PeopleKind *kind, gpointer data) {
	GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
	GtkWidget *scroller = gtk_scrolled_window_new();
	PeopleList *list = g_new(PeopleList, 1);

	*list = (PeopleList){session, kind, data, NULL};
	g_signal_connect(factory, "setup", G_CALLBACK(set_up_row), list);
	g_signal_connect(factory, "bind", G_CALLBACK(bind_row), list);
	g_signal_connect(factory, "unbind", G_CALLBACK(unbind_row), NULL);
	GListModel *listed = kind->has_groups ? mark_groups(g_object_ref(people)) : g_object_ref(people);
	GtkWidget *view = gtk_list_view_new(GTK_SELECTION_MODEL(gtk_no_selection_new(listed)), factory);
	g_object_set_data_full(G_OBJECT(scroller), "people-list", list, g_free);
	gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(view), TRUE);
	gtk_list_view_set_show_separators(GTK_LIST_VIEW(view), !kind->is_sidebar);
	gtk_widget_add_css_class(view, kind->is_sidebar ? "navigation-sidebar" : "rich-list");
	gtk_widget_add_css_class(view, "people-list");
	if (kind->has_groups)
		add_headings(GTK_LIST_VIEW(view));
	g_signal_connect(view, "activate", G_CALLBACK(open_picked), list);

	if (!kind->is_sidebar)
		make_card(scroller);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), view);
	list->top = hold_list_top(GTK_SCROLLED_WINDOW(scroller), GTK_LIST_VIEW(view));
	return scroller;
}


void scroll_people_to_top(GtkWidget *scroller) {
	go_to_list_top(((PeopleList *)g_object_get_data(G_OBJECT(scroller), "people-list"))->top);
}
