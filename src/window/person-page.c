#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "rooms/room-card.h"
#include "rooms/room-row.h"
#include "widgets/dialog-toasts.h"
#include "widgets/listed-group.h"
#include "widgets/questions.h"
#include "window/forward.h"
#include "window/person-page.h"

typedef struct {
	Session *session;
	char *room_id;
	CrimsonRoom *person;
	RoomCard card;
	/* The role that the user may change, and the one that they only read */
	GtkWidget *role, *fixed_role;
	GtkWidget *page, *admit, *decline, *remove, *ban, *unban, *block, *unblock, *report;
	GtkWidget *chat_group, *safety_group, *waiting, *confirm, *confirmed, *rooms_group, *rooms_waiting, *rooms, *no_rooms;
	gulong person_handler, rooms_handler;
	guint follower;
	/* The role follows the engine rather than the user, so it asks for nothing */
	gboolean is_showing;
	gboolean is_own;
} PersonPage;

/* What an accepted question does, kept apart from the page, which may close first */
typedef struct {
	Session *session;
	char *room_id, *person_id, *name;
	const char *change;
} PersonAct;


static void free_act(gpointer data) {
	PersonAct *act = data;

	g_free(act->room_id);
	g_free(act->person_id);
	g_free(act->name);
	g_free(act);
}


static void do_act(const char *text, gpointer data) {
	PersonAct *act = data;

	change_person(act->session, act->room_id, act->person_id, act->change, text);
}


static void make_admin(const char *text, gpointer data) {
	PersonAct *act = data;

	set_role(act->session, act->room_id, act->person_id, ROLE_ADMIN);
}


static void do_report(const char *text, gpointer data) {
	PersonAct *act = data;

	report_person(act->session, act->person_id, text);
}


static void compare_emoji(const char *text, gpointer data) {
	PersonAct *act = data;

	confirm_person(act->session, act->person_id, act->name);
}


static PersonAct *create_act(PersonPage *page, const char *change) {
	PersonAct *act = g_new(PersonAct, 1);

	*act = (PersonAct){page->session, g_strdup(page->room_id), g_strdup(page->person->id), g_strdup(page->person->name),
		change};
	return act;
}


static void ask_about(PersonPage *page, const Question *question, QuestionAccepted accepted, const char *change) {
	ask_question(page->page, question, accepted, create_act(page, change), free_act);
}


static void click_remove(AdwButtonRow *row, PersonPage *page) {
	g_autofree char *title = g_strdup_printf(TEXT_REMOVE_PERSON_TITLE, page->person->name);
	const Question question = {.title = title, .description = TEXT_REMOVE_PERSON_DESCRIPTION,
		.accept = TEXT_REMOVE, .hint = TEXT_REASON_HINT};
	ask_about(page, &question, do_act, "remove");
}


static void click_admit(AdwButtonRow *row, PersonPage *page) {
	change_person(page->session, page->room_id, page->person->id, "admit", NULL);
}


static void click_decline(AdwButtonRow *row, PersonPage *page) {
	change_person(page->session, page->room_id, page->person->id, "remove", NULL);
}


static void click_ban(AdwButtonRow *row, PersonPage *page) {
	g_autofree char *title = g_strdup_printf(TEXT_BAN_TITLE, page->person->name);
	const Question question = {.title = title, .description = TEXT_BAN_DESCRIPTION,
		.accept = TEXT_BAN, .hint = TEXT_REASON_HINT};
	ask_about(page, &question, do_act, "ban");
}


static void click_unban(AdwButtonRow *row, PersonPage *page) {
	change_person(page->session, page->room_id, page->person->id, "unban", NULL);
}


static void click_block(AdwButtonRow *row, PersonPage *page) {
	g_autofree char *title = g_strdup_printf(TEXT_BLOCK_TITLE, page->person->name);
	const Question question = {.title = title, .description = TEXT_BLOCK_DESCRIPTION,
		.accept = TEXT_BLOCK};
	ask_about(page, &question, do_act, "block");
}


static void click_unblock(AdwButtonRow *row, PersonPage *page) {
	change_person(page->session, page->room_id, page->person->id, "unblock", NULL);
}


static void click_report(AdwButtonRow *row, PersonPage *page) {
	ask_to_report(page->page, page->person->name, do_report, create_act(page, NULL), free_act);
}


static void click_confirm(AdwButtonRow *row, PersonPage *page) {
	g_autofree char *title = g_strdup_printf(TEXT_COMPARE_EMOJI_TITLE, page->person->name);
	const Question question = {.title = title, .description = TEXT_COMPARE_EMOJI_DESCRIPTION,
		.accept = TEXT_COMPARE_EMOJI_ASK, .is_harmless = TRUE};
	ask_about(page, &question, compare_emoji, NULL);
}


/* The page goes with its dialog, so what comes next asks the window */
static GtkWidget *close_dialog(PersonPage *page) {
	GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(page->page));

	adw_dialog_force_close(ADW_DIALOG(gtk_widget_get_ancestor(page->page, ADW_TYPE_DIALOG)));
	return window;
}


static void click_message(AdwButtonRow *row, PersonPage *page) {
	g_autoptr(CrimsonRoom) person = g_object_ref(page->person);

	gtk_widget_activate_action(close_dialog(page), "win.message-person", "(sss)", person->id, person->name,
		person->avatar);
}


static void click_shared_room(AdwActionRow *row, PersonPage *page) {
	g_autoptr(CrimsonRoom) room = g_object_ref(g_object_get_data(G_OBJECT(row), "room"));

	gtk_widget_activate_action(close_dialog(page), room->is_space ? "win.open-space" : "app.open-chat", "s", room->id);
}


static GtkWidget *create_shared_room_row(gpointer room, gpointer page) {
	GtkWidget *row = create_room_row(room, NULL);

	g_object_set_data_full(G_OBJECT(row), "room", g_object_ref(room), g_object_unref);
	g_signal_connect(row, "activated", G_CALLBACK(click_shared_room), page);
	return row;
}


/* What comes once the page is open fades in, and what is known already is there from the start */
static void show_or_fade_in(PersonPage *page, GtkWidget *part, gboolean is_shown) {
	gboolean comes_late = is_shown && !gtk_widget_get_visible(part) && gtk_widget_get_mapped(page->page);

	gtk_widget_set_visible(part, is_shown);
	if (comes_late)
		fade_in_widget(part);
}


/* The rooms come after the person at the earliest, since they stand below what is about them */
static void show_shared_rooms(PersonPage *page) {
	Session *session = page->session;
	gboolean is_known = g_list_model_get_n_items(G_LIST_MODEL(session->person)) > 0;
	gboolean has_answer = g_hash_table_contains(session->known_shared_rooms, page->person->id);

	show_or_fade_in(page, page->rooms_group, is_known && !page->is_own && !session->cannot_share_rooms);
	gtk_widget_set_visible(page->rooms_waiting, !has_answer);
	/* The list rounds the corners of its last child that shows, so the line for an empty list must hide */
	gtk_widget_set_visible(page->no_rooms, g_list_model_get_n_items(G_LIST_MODEL(session->shared_rooms)) == 0);
	show_or_fade_in(page, page->rooms, has_answer);
}


static void follow_shared_rooms(GListModel *rooms, guint position, guint removed, guint added, PersonPage *page) {
	show_shared_rooms(page);
}


static void click_share(AdwButtonRow *row, PersonPage *page) {
	ask_where_to_share(page->page, page->session, page->person);
}


static void show_person(PersonPage *page) {
	PersonRights *rights = &page->session->person_rights;
	g_autoptr(CrimsonRoom) known = g_list_model_get_item(G_LIST_MODEL(page->session->person), 0);
	gboolean is_known = known && g_str_equal(known->id, page->person->id);
	gboolean has_fixed_role = is_known && !rights->can_change_role && rights->role != ROLE_MEMBER;

	if (is_known)
		g_set_object(&page->person, known);
	g_autofree char *id = g_markup_escape_text(page->person->id, -1);
	show_room_card(&page->card, page->person, id);
	page->is_showing = TRUE;
	adw_combo_row_set_selected(ADW_COMBO_ROW(page->role), is_known ? (guint)rights->role : ROLE_MEMBER);
	page->is_showing = FALSE;
	gtk_widget_set_visible(page->role, is_known && rights->can_change_role);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(page->fixed_role),
		gtk_string_object_get_string(adw_combo_row_get_selected_item(ADW_COMBO_ROW(page->role))));
	gtk_widget_set_visible(page->fixed_role, has_fixed_role);
	gtk_widget_set_visible(page->waiting, !is_known);
	gtk_widget_set_visible(page->remove, is_known && rights->can_remove && !rights->is_asking);
	gtk_widget_set_visible(page->admit, is_known && rights->can_admit);
	gtk_widget_set_visible(page->decline, is_known && rights->can_remove && rights->is_asking);
	gtk_widget_set_visible(page->ban, is_known && rights->can_ban && !rights->is_banned);
	gtk_widget_set_visible(page->unban, is_known && rights->can_ban && rights->is_banned);
	show_or_fade_in(page, page->chat_group, is_known && (rights->can_change_role || has_fixed_role || rights->can_admit
		|| rights->can_remove || rights->can_ban));
	/* Whether they can be confirmed is known later than the rest, so the row keeps its place until then */
	gtk_widget_set_visible(page->confirm, !rights->is_confirmed);
	gtk_widget_set_sensitive(page->confirm, rights->can_confirm);
	gtk_widget_set_visible(page->confirmed, rights->is_confirmed);
	gtk_widget_set_visible(page->block, !rights->is_blocked);
	gtk_widget_set_visible(page->unblock, rights->is_blocked);
	show_or_fade_in(page, page->safety_group, is_known && !page->is_own);
	show_shared_rooms(page);
}


/* Nobody but the creator of a new kind of room can take the admin role back, so it shows only once the user is sure */
static void follow_role(AdwComboRow *row, GParamSpec *spec, PersonPage *page) {
	Role role = adw_combo_row_get_selected(row);

	if (page->is_showing)
		return;
	if (role != ROLE_ADMIN) {
		set_role(page->session, page->room_id, page->person->id, role);
		return;
	}
	g_autofree char *title = g_strdup_printf(TEXT_MAKE_ADMIN_TITLE, page->person->name);
	const Question question = {.title = title, .description = TEXT_MAKE_ADMIN_DESCRIPTION, .accept = TEXT_MAKE_ADMIN};
	show_person(page);
	ask_about(page, &question, make_admin, NULL);
}


static void follow_person_change(GListModel *person, guint position, guint removed, guint added, PersonPage *page) {
	g_autoptr(CrimsonRoom) described = g_list_model_get_item(person, 0);

	if (!described || g_str_equal(described->id, page->person->id))
		show_person(page);
}


static GtkWidget *add_button(GtkWidget *group, const char *title, GCallback activated, PersonPage *page) {
	GtkWidget *row = adw_button_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	g_signal_connect(row, "activated", activated, page);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static GtkWidget *add_role_row(GtkWidget *group, PersonPage *page) {
	GtkWidget *row = adw_combo_row_new();
	g_autoptr(GtkStringList) roles = gtk_string_list_new((const char *const[]){TEXT_ROLE_MEMBER, TEXT_ROLE_MODERATOR,
		TEXT_ROLE_ADMIN, NULL});

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_ROLE);
	adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(roles));
	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_role), page);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static GtkWidget *add_fixed_role_row(GtkWidget *group) {
	GtkWidget *row = adw_action_row_new();

	/* It only tells the role, so the keyboard never stops on it */
	gtk_widget_set_focusable(row, FALSE);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_ROLE);
	gtk_widget_add_css_class(row, "property");
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static GtkWidget *add_confirmed_row(GtkWidget *group) {
	GtkWidget *row = adw_action_row_new();

	/* It only tells, so the keyboard never stops on it */
	gtk_widget_set_focusable(row, FALSE);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_CONFIRMED);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), TEXT_VERIFY_PERSON_DONE);
	adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("security-high-symbolic"));
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static GtkWidget *create_nothing_in_common(void) {
	GtkWidget *label = gtk_label_new(TEXT_NOTHING_IN_COMMON);

	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
	gtk_widget_set_margin_top(label, SPACING_ROOMY);
	gtk_widget_set_margin_bottom(label, SPACING_ROOMY);
	gtk_widget_set_margin_start(label, SPACING_NORMAL);
	gtk_widget_set_margin_end(label, SPACING_NORMAL);
	gtk_widget_add_css_class(label, "dim-label");
	return label;
}


static void free_page(gpointer data) {
	PersonPage *page = data;

	g_signal_handler_disconnect(page->session->person, page->person_handler);
	g_signal_handler_disconnect(page->session->shared_rooms, page->rooms_handler);
	forget_person(page->session, page->follower);
	g_object_unref(page->person);
	g_free(page->room_id);
	g_free(page);
}


AdwNavigationPage *create_person_page(Session *session, const char *room_id, CrimsonRoom *person) {
	PersonPage *page = g_new0(PersonPage, 1);
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *content = adw_preferences_page_new();
	GtkWidget *groups[6];

	for (guint index = 0; index < G_N_ELEMENTS(groups); index++) {
		groups[index] = adw_preferences_group_new();
		adw_preferences_page_add(ADW_PREFERENCES_PAGE(content), ADW_PREFERENCES_GROUP(groups[index]));
	}
	page->session = session;
	page->room_id = g_strdup(room_id);
	page->person = g_object_ref(person);
	page->page = view;
	page->is_own = g_strcmp0(person->id, session->user_id) == 0;
	create_room_card(&page->card, TRUE);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(groups[0]), page->card.box);
	/* The answer comes late and may be long, so it is last */
	page->rooms_group = groups[5];
	page->rooms_waiting = create_loading_spinner();
	adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(page->rooms_group), TEXT_IN_COMMON);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(page->rooms_group), page->rooms_waiting);
	page->rooms = list_in_group(page->rooms_group, session->shared_rooms, create_shared_room_row, page);
	page->no_rooms = create_nothing_in_common();
	gtk_list_box_set_placeholder(GTK_LIST_BOX(page->rooms), page->no_rooms);
	page->waiting = groups[4];
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(page->waiting), create_loading_spinner());
	if (!page->is_own)
		add_button(groups[1], TEXT_SEND_MESSAGE, G_CALLBACK(click_message), page);
	add_button(groups[1], TEXT_SHARE, G_CALLBACK(click_share), page);
	page->chat_group = groups[2];
	page->role = add_role_row(groups[2], page);
	page->fixed_role = add_fixed_role_row(groups[2]);
	page->admit = add_button(groups[2], TEXT_ADMIT, G_CALLBACK(click_admit), page);
	page->decline = add_button(groups[2], TEXT_DECLINE, G_CALLBACK(click_decline), page);
	page->remove = add_button(groups[2], TEXT_REMOVE_PERSON, G_CALLBACK(click_remove), page);
	page->ban = add_button(groups[2], TEXT_BAN, G_CALLBACK(click_ban), page);
	page->unban = add_button(groups[2], TEXT_UNBAN, G_CALLBACK(click_unban), page);
	page->safety_group = groups[3];
	page->block = add_button(groups[3], TEXT_BLOCK, G_CALLBACK(click_block), page);
	page->unblock = add_button(groups[3], TEXT_UNBLOCK, G_CALLBACK(click_unblock), page);
	page->report = add_button(groups[3], TEXT_REPORT, G_CALLBACK(click_report), page);
	gtk_widget_add_css_class(page->remove, "destructive-action");
	gtk_widget_add_css_class(page->ban, "destructive-action");
	gtk_widget_add_css_class(page->block, "destructive-action");
	page->confirmed = add_confirmed_row(groups[3]);
	page->confirm = add_button(groups[3], TEXT_COMPARE_EMOJI, G_CALLBACK(click_confirm), page);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), content);
	page->person_handler = g_signal_connect(session->person, "items-changed", G_CALLBACK(follow_person_change), page);
	g_object_set_data_full(G_OBJECT(view), "person-page", page, free_page);
	page->follower = follow_person(session, room_id, person->id);
	page->rooms_handler = g_signal_connect(session->shared_rooms, "items-changed", G_CALLBACK(follow_shared_rooms), page);
	show_person(page);
	return adw_navigation_page_new(view, TEXT_PERSON);
}


AdwDialog *open_person(GtkWidget *parent, Session *session, const char *room_id, CrimsonRoom *person) {
	const int WIDTH = 440, HEIGHT = 720;
	AdwDialog *dialog = adw_dialog_new();
	GtkWidget *pages = adw_navigation_view_new();

	adw_navigation_view_push(ADW_NAVIGATION_VIEW(pages), create_person_page(session, room_id, person));
	adw_dialog_set_content_width(dialog, WIDTH);
	adw_dialog_set_content_height(dialog, HEIGHT);
	set_dialog_content(dialog, pages);
	adw_dialog_present(dialog, parent);
	return dialog;
}
