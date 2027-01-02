#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "rooms/asked-room.h"
#include "rooms/people-list.h"
#include "rooms/room-card.h"
#include "rooms/room-row.h"
#include "widgets/dialog-search.h"
#include "widgets/dialog-toasts.h"
#include "widgets/kept-scroll.h"
#include "widgets/questions.h"
#include "window/chat-access.h"
#include "window/chat-history.h"
#include "window/chat-info.h"
#include "window/identity-editor.h"
#include "window/members-page.h"
#include "window/person-page.h"
#include "window/space-chats.h"

struct ChatInfo {
	Session *session;
	MemberList *member_list;
	void (*left)(const char *room_id, gpointer data);
	MessagePicked picked;
	SpaceRoomChosen chosen;
	gpointer data;
	/* The pictures that the chat shares */
	MediaCache *media;
	/* The dialog while it is open, or NULL, with the chat it shows */
	AdwDialog *dialog;
	CrimsonRoom *room;
	AdwNavigationView *pages;
	GtkWidget *search, *link, *invitee_pages, *notifications, *members, *person, *invite;
	RoomCard card;
	/* Opens the page that changes the name, picture and description */
	GtkWidget *edit;
	IdentityEditor *editor;
	/* Opens the page of who can join and write */
	GtkWidget *access;
	/* Opens the page of the chats in a space */
	GtkWidget *chats;
	/* The rooms to join in a space, or why there are none */
	GtkWidget *more_rooms;
	GtkAdjustment *more_rooms_scroll;
	AccessEditor *access_editor;
	/* The notifications follow the engine rather than the user, so they ask for nothing */
	gboolean is_showing_mode;
};


static void click_invite(GtkButton *button, ChatInfo *info) {
	invite_person(info->session, g_object_get_data(G_OBJECT(button), "person"));
}


static GtkWidget *create_invitee_row(gpointer item, gpointer data) {
	ChatInfo *info = data;
	CrimsonRoom *person = item;
	GtkWidget *row = create_person_row(person);
	InviteState state = get_invite_state(info->session, person->id);
	GtkWidget *button = gtk_button_new_with_label(TEXT_INVITE_PERSON);

	/* A sent invite says so quietly in place of its button */
	if (state == INVITE_SENT) {
		GtkWidget *sent = gtk_label_new(TEXT_INVITE_SENT);
		gtk_widget_add_css_class(sent, "dim-label");
		adw_action_row_add_suffix(ADW_ACTION_ROW(row), sent);
		return row;
	}
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, "accent");
	gtk_widget_set_sensitive(button, state == INVITE_NONE);
	if (state == INVITE_SENDING)
		gtk_button_set_child(GTK_BUTTON(button), create_loading_spinner());
	g_object_set_data_full(G_OBJECT(button), "person", g_strdup(person->id), g_free);
	g_signal_connect(button, "clicked", G_CALLBACK(click_invite), info);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
	return row;
}


static GtkWidget *create_invitee_list(ChatInfo *info) {
	GtkWidget *list = gtk_list_box_new();

	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	gtk_list_box_bind_model(GTK_LIST_BOX(list), G_LIST_MODEL(info->session->invitees), create_invitee_row, info, NULL);
	return list;
}


/* A search with nothing found yet waits for the server's answer before it says nobody was found */
static void show_invitees(ChatInfo *info) {
	gboolean has_people = g_list_model_get_n_items(G_LIST_MODEL(info->session->invitees)) > 0;
	const char *page = has_people ? "list" : info->session->is_finding_invitees ? "loading" : "none";
	gboolean is_searching = info->dialog && *gtk_editable_get_text(GTK_EDITABLE(info->search)) != '\0';

	if (!info->dialog)
		return;
	gtk_stack_set_visible_child_name(GTK_STACK(info->invitee_pages), page);
	adw_status_page_set_description(ADW_STATUS_PAGE(gtk_stack_get_child_by_name(GTK_STACK(info->invitee_pages), "none")),
		is_searching ? TEXT_NO_INVITEES : TEXT_INVITE_START);
}


static void follow_invitees(GListModel *people, guint position, guint removed, guint added, ChatInfo *info) {
	show_invitees(info);
}


static void follow_search(GtkSearchEntry *search, ChatInfo *info) {
	find_invitees(info->session, gtk_editable_get_text(GTK_EDITABLE(search)));
	show_invitees(info);
}


static void open_by_link(const char *text, gpointer data) {
	AskedRoom *asked = data;

	let_in_by_link(asked->session, asked->room_id);
}


/* A link is of no use to people whom the chat does not let in */
static void click_invite_via_link(AdwButtonRow *row, ChatInfo *info) {
	const Question question = {.title = TEXT_LET_IN_BY_LINK_TITLE, .description = TEXT_LET_IN_BY_LINK_DESCRIPTION,
		.accept = TEXT_COPY_LINK, .is_harmless = TRUE};

	if (is_open_to_anyone(&info->session->access))
		ask_for_link(info->session, info->room->id, NULL);
	else
		ask_question(GTK_WIDGET(info->dialog), &question, open_by_link,
			create_asked_room(info->session, info->room->id), free_asked_room);
}


static GtkWidget *create_link_card(ChatInfo *info) {
	GtkWidget *card = adw_preferences_group_new();
	GtkWidget *row = adw_button_row_new();

	adw_button_row_set_start_icon_name(ADW_BUTTON_ROW(row), "crimson-link-symbolic");
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_INVITE_VIA_LINK);
	g_signal_connect(row, "activated", G_CALLBACK(click_invite_via_link), info);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(card), row);
	gtk_widget_set_margin_top(card, SPACING_NORMAL);
	gtk_widget_set_margin_start(card, SPACING_NORMAL);
	gtk_widget_set_margin_end(card, SPACING_NORMAL);
	gtk_widget_set_visible(card, FALSE);
	return card;
}


static AdwNavigationPage *create_invite_page(ChatInfo *info) {
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_NORMAL);
	GtkWidget *scroller = gtk_scrolled_window_new();
	GtkWidget *none = adw_status_page_new();
	GtkWidget *spinner = create_loading_spinner();
	AdwClamp *clamp = ADW_CLAMP(adw_clamp_new());

	info->search = create_dialog_search(TEXT_INVITE_SEARCH_HINT);
	g_signal_connect(info->search, "search-changed", G_CALLBACK(follow_search), info);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), info->search);
	info->link = create_link_card(info);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), info->link);

	adw_status_page_set_description(ADW_STATUS_PAGE(none), TEXT_NO_INVITEES);
	gtk_widget_add_css_class(none, "compact");
	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(content), create_invitee_list(info));
	gtk_widget_set_margin_top(content, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(content, SPACING_LARGE);
	gtk_widget_set_margin_start(content, SPACING_NORMAL);
	gtk_widget_set_margin_end(content, SPACING_NORMAL);
	adw_clamp_set_child(clamp, content);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), GTK_WIDGET(clamp));
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	info->invitee_pages = gtk_stack_new();
	gtk_stack_add_named(GTK_STACK(info->invitee_pages), scroller, "list");
	gtk_stack_add_named(GTK_STACK(info->invitee_pages), none, "none");
	gtk_stack_add_named(GTK_STACK(info->invitee_pages), spinner, "loading");
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), info->invitee_pages);
	/* Typing anywhere on the page, such as after pressing Invite, goes on with the search */
	gtk_search_entry_set_key_capture_widget(GTK_SEARCH_ENTRY(info->search), view);
	return adw_navigation_page_new_with_tag(view, TEXT_INVITE_PEOPLE, "invite");
}


/* The room the question asks about stays on the question, since the info may close before the answer */
static void answer_leave(AdwAlertDialog *dialog, const char *response, ChatInfo *info) {
	CrimsonRoom *room = g_object_get_data(G_OBJECT(dialog), "room");

	if (!g_str_equal(response, "leave"))
		return;
	g_autofree char *room_id = g_strdup(room->id);
	leave_room(info->session, room_id);
	if (info->dialog)
		adw_dialog_force_close(info->dialog);
	info->left(room_id, info->data);
}


void ask_to_leave(ChatInfo *info, GtkWidget *parent, CrimsonRoom *room) {
	const char *title = room->is_space ? TEXT_LEAVE_SPACE_TITLE
		: is_group(room) ? TEXT_LEAVE_ROOM_TITLE : TEXT_LEAVE_CHAT_TITLE;
	const char *loss = room->is_space ? TEXT_LEAVE_LAST_SPACE_DESCRIPTION
		: room->is_saved ? TEXT_LEAVE_SAVED_DESCRIPTION : TEXT_LEAVE_LAST_DESCRIPTION;
	const char *description = is_only_user(room) ? loss : room->is_space ? TEXT_LEAVE_SPACE_DESCRIPTION : NULL;
	AdwDialog *dialog = adw_alert_dialog_new(title, description);

	g_object_set_data_full(G_OBJECT(dialog), "room", g_object_ref(room), g_object_unref);
	adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", TEXT_CANCEL, "leave", TEXT_LEAVE, NULL);
	adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "leave", ADW_RESPONSE_DESTRUCTIVE);
	adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "cancel");
	adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
	g_signal_connect(dialog, "response", G_CALLBACK(answer_leave), info);
	adw_dialog_present(dialog, parent);
}


static void click_leave(AdwButtonRow *row, ChatInfo *info) {
	ask_to_leave(info, GTK_WIDGET(info->dialog), info->room);
}


static void send_report(const char *reason, gpointer data) {
	AskedRoom *asked = data;

	report_room(asked->session, asked->room_id, reason);
}


static void click_report(AdwButtonRow *row, ChatInfo *info) {
	ask_to_report(GTK_WIDGET(info->dialog), info->room->name, send_report,
		create_asked_room(info->session, info->room->id), free_asked_room);
}


static void start_invite_search(ChatInfo *info) {
	gtk_editable_set_text(GTK_EDITABLE(info->search), "");
	find_invitees(info->session, "");
	show_invitees(info);
	gtk_widget_grab_focus(info->search);
}


static void click_invite_people(AdwButtonRow *row, ChatInfo *info) {
	start_invite_search(info);
	adw_navigation_view_push_by_tag(info->pages, "invite");
}


static void follow_notifications(AdwComboRow *row, GParamSpec *spec, ChatInfo *info) {
	if (!info->is_showing_mode)
		set_notification_mode(info->session, info->room->id, (NotificationMode)adw_combo_row_get_selected(row));
}


void update_chat_notifications(ChatInfo *info) {
	if (!info->dialog)
		return;
	info->is_showing_mode = TRUE;
	adw_combo_row_set_selected(ADW_COMBO_ROW(info->notifications), get_notification_mode(info->session, info->room->id));
	info->is_showing_mode = FALSE;
}


static GtkWidget *create_notifications_row(ChatInfo *info) {
	GtkWidget *row = info->notifications = adw_combo_row_new();
	g_autoptr(GtkStringList) modes = gtk_string_list_new(NULL);

	for (int mode = NOTIFY_USUAL; mode <= NOTIFY_OFF; mode++)
		gtk_string_list_append(modes, describe_notification_mode((NotificationMode)mode));
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_NOTIFICATIONS);
	adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(modes));
	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_notifications), info);
	return row;
}


/* The other person in a direct chat, whom the caller owns, or NULL */
static CrimsonRoom *find_other(ChatInfo *info) {
	GListModel *members = G_LIST_MODEL(info->member_list->people);
	guint count = info->room->is_direct ? g_list_model_get_n_items(members) : 0;

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonRoom) member = g_list_model_get_item(members, index);
		if (!g_str_equal(member->id, info->session->user_id))
			return g_steal_pointer(&member);
	}
	return NULL;
}


static void show_kind(ChatInfo *info) {
	show_room_card(&info->card, info->room, NULL);
	gtk_widget_set_visible(info->edit, info->member_list->can_edit && is_group(info->room));
	gtk_widget_set_visible(info->invite, info->member_list->can_invite && is_group(info->room));
	g_autoptr(CrimsonRoom) other = find_other(info);
	gtk_widget_set_visible(info->person, other != NULL);
}


static void show_room_identity(ChatInfo *info) {
	show_identity(info->editor, find_color_id(info->room), info->room->name, info->room->topic, info->room->avatar);
}


/* A chat that moves in its list leaves it for a moment, and then the dialog keeps what it shows. So does a name or a
 * description that the user just saved, until the list has another one */
static void follow_rooms(GListModel *rooms, guint position, guint removed, guint added, ChatInfo *info) {
	if (!info->dialog)
		return;
	g_autoptr(CrimsonRoom) room = find_room(rooms, info->room->id), old = g_object_ref(info->room);

	if (!room || !g_set_object(&info->room, room))
		return;
	show_kind(info);
	if (!g_str_equal(old->name, room->name) || !g_str_equal(old->topic, room->topic) || !g_str_equal(old->avatar, room->avatar))
		show_room_identity(info);
}


static void follow_members(GListModel *members, guint position, guint removed, guint added, ChatInfo *info) {
	if (info->dialog)
		show_kind(info);
}


static void open_member(CrimsonRoom *member, gpointer data) {
	ChatInfo *info = data;

	adw_navigation_view_push(info->pages, create_person_page(info->session, info->room->id, member));
}


static void rename_chat(const char *name, gpointer data) {
	set_shown_name(((ChatInfo *)data)->session, ((ChatInfo *)data)->room->id, name);
}


static void describe_chat(const char *text, gpointer data) {
	set_topic(((ChatInfo *)data)->session, ((ChatInfo *)data)->room->id, text);
}


static void change_chat_picture(const char *path, gpointer data) {
	set_shown_picture(((ChatInfo *)data)->session, ((ChatInfo *)data)->room->id, path);
}


static AdwNavigationPage *create_edit_page(ChatInfo *info, gboolean is_space) {
	static const IdentityEvents EVENTS = {rename_chat, describe_chat, change_chat_picture};
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *page = adw_preferences_page_new();

	info->editor = add_identity_editor(ADW_PREFERENCES_PAGE(page), is_space, &EVENTS, info, NULL);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), page);
	return adw_navigation_page_new_with_tag(view, TEXT_EDIT, "edit");
}


static void click_edit(GtkButton *button, ChatInfo *info) {
	adw_navigation_view_push_by_tag(info->pages, "edit");
}


static void click_chats(AdwActionRow *row, ChatInfo *info) {
	adw_navigation_view_push_by_tag(info->pages, "chats");
}


static void click_access(AdwActionRow *row, ChatInfo *info) {
	adw_navigation_view_push_by_tag(info->pages, "access");
}


void update_chat_access(ChatInfo *info) {
	ChatAccess *access = &info->session->access;

	if (!info->dialog)
		return;
	gtk_widget_set_visible(info->access, is_group(info->room) && (access->can_change_entry
		|| access->can_change_history || access->can_change_address || access->can_change_rights));
	gtk_widget_set_visible(info->link, is_open_to_anyone(access) || access->can_change_entry);
	gtk_widget_set_visible(info->chats, access->can_change_chats);
	show_access(info->access_editor, access);
	/* A name or a picture that the server refused goes back too */
	if (access->is_refused) {
		refuse_picture(info->editor);
		show_room_identity(info);
	}
}


static void click_members(AdwActionRow *row, ChatInfo *info) {
	adw_navigation_view_push_by_tag(info->pages, "members");
}


static void click_person(AdwActionRow *row, ChatInfo *info) {
	g_autoptr(CrimsonRoom) other = find_other(info);

	if (other)
		adw_navigation_view_push(info->pages, create_person_page(info->session, info->room->id, other));
}


/* The chat opens under its messages, since what the user does with one happens in the open chat */
static void show_history(ChatInfo *info, const char *tag) {
	if (g_strcmp0(info->session->open_room_id, info->room->id) != 0)
		gtk_widget_activate_action(GTK_WIDGET(info->dialog), "app.open-chat", "s", info->room->id);
	adw_navigation_view_push_by_tag(info->pages, tag);
}


static void click_files(AdwActionRow *row, ChatInfo *info) {
	show_history(info, "files");
}


static void click_threads(AdwActionRow *row, ChatInfo *info) {
	show_history(info, "threads");
}


static void go_to_picked(CrimsonMessage *message, gpointer data) {
	ChatInfo *info = data;
	g_autoptr(CrimsonMessage) picked = g_object_ref(message);

	adw_dialog_close(info->dialog);
	info->picked(picked, info->data);
}


static void click_more_rooms(AdwActionRow *row, ChatInfo *info) {
	adw_navigation_view_push_by_tag(info->pages, "more-rooms");
}


static void choose_more_room(GtkWidget *list, CrimsonRoom *room, gpointer data) {
	ChatInfo *info = data;
	g_autoptr(CrimsonRoom) chosen = g_object_ref(room);
	g_autoptr(CrimsonRoom) space = g_object_ref(info->room);
	double scroll = gtk_adjustment_get_value(info->more_rooms_scroll);

	adw_dialog_close(info->dialog);
	info->chosen(chosen, space, scroll, info->data);
}


static void show_more_rooms(ChatInfo *info) {
	gboolean has_rooms = g_list_model_get_n_items(G_LIST_MODEL(info->session->info_rooms)) > 0;

	gtk_stack_set_visible_child_name(GTK_STACK(info->more_rooms), has_rooms ? "list"
		: info->session->is_listing_info ? "loading" : "none");
}


static void follow_info_rooms(GListModel *rooms, guint position, guint removed, guint added, ChatInfo *info) {
	if (info->dialog)
		show_more_rooms(info);
}


static AdwNavigationPage *create_more_rooms_page(ChatInfo *info) {
	static const PeopleKind KIND = {.describe = describe_members, .detail_class = "dim-label", .open = choose_more_room};
	GtkWidget *view = adw_toolbar_view_new(), *spinner = create_loading_spinner(), *none = adw_status_page_new();

	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
	adw_status_page_set_title(ADW_STATUS_PAGE(none), TEXT_NO_MORE_ROOMS);
	gtk_widget_add_css_class(none, "compact");
	GtkWidget *list = create_people_list(info->session, G_LIST_MODEL(info->session->info_rooms), &KIND, info);
	info->more_rooms_scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(list));
	info->more_rooms = gtk_stack_new();
	gtk_stack_add_named(GTK_STACK(info->more_rooms), list, "list");
	gtk_stack_add_named(GTK_STACK(info->more_rooms), spinner, "loading");
	gtk_stack_add_named(GTK_STACK(info->more_rooms), none, "none");
	show_more_rooms(info);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), info->more_rooms);
	return adw_navigation_page_new_with_tag(view, TEXT_MORE_IN_SPACE_TITLE, "more-rooms");
}


/* A row that opens a page of the dialog */
static GtkWidget *add_page_row(AdwPreferencesGroup *group, const char *title, GCallback clicked, ChatInfo *info) {
	GtkWidget *row = adw_action_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
	g_signal_connect(row, "activated", clicked, info);
	adw_preferences_group_add(group, row);
	return row;
}


const char *get_info_title(CrimsonRoom *room) {
	return room->is_space ? TEXT_SPACE_INFO : is_group(room) ? TEXT_ROOM_INFO : TEXT_CHAT_INFO;
}


/* Every row keeps its place whatever the size of the chat, so Leave is always as near as the rest */
static AdwNavigationPage *create_info_page(ChatInfo *info) {
	GtkWidget *view = adw_toolbar_view_new();
	AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
	AdwPreferencesGroup *identity = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
	AdwPreferencesGroup *settings = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
	AdwPreferencesGroup *leaving = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
	GtkWidget *invite_row = adw_button_row_new();
	GtkWidget *leave_row = adw_button_row_new(), *report_row = adw_button_row_new();

	create_room_card(&info->card, TRUE);
	adw_preferences_group_add(identity, info->card.box);
	adw_preferences_page_add(page, identity);

	adw_preferences_group_add(settings, create_notifications_row(info));
	/* A space sends nothing of its own, since its chats each have their own notifications */
	gtk_widget_set_visible(info->notifications, !info->room->is_space);

	/* A direct chat is the two of them, so it lists nobody and invites nobody, and neither does Saved Messages */
	info->person = add_page_row(settings, TEXT_PROFILE, G_CALLBACK(click_person), info);
	info->members = add_page_row(settings, TEXT_MEMBERS_TITLE, G_CALLBACK(click_members), info);
	/* A space has no messages of its own */
	GtkWidget *files = add_page_row(settings, TEXT_PICTURES_AND_FILES, G_CALLBACK(click_files), info);
	GtkWidget *threads = add_page_row(settings, TEXT_THREADS, G_CALLBACK(click_threads), info);
	gtk_widget_set_visible(files, !info->room->is_space);
	gtk_widget_set_visible(threads, !info->room->is_space);
	GtkWidget *more_rooms = add_page_row(settings, TEXT_MORE_IN_SPACE_TITLE, G_CALLBACK(click_more_rooms), info);
	gtk_widget_set_visible(more_rooms, info->room->is_space);
	info->chats = add_page_row(settings, TEXT_ROOMS, G_CALLBACK(click_chats), info);
	gtk_widget_set_visible(info->chats, FALSE);
	info->access = add_page_row(settings, TEXT_PERMISSIONS, G_CALLBACK(click_access), info);
	gtk_widget_set_visible(info->access, FALSE);
	adw_button_row_set_start_icon_name(ADW_BUTTON_ROW(invite_row), "list-add-symbolic");
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(invite_row), TEXT_INVITE_PEOPLE);
	g_signal_connect(invite_row, "activated", G_CALLBACK(click_invite_people), info);
	info->invite = invite_row;
	adw_preferences_group_add(settings, invite_row);
	gtk_widget_set_visible(info->members, is_group(info->room));
	adw_preferences_page_add(page, settings);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(leave_row), info->room->is_space ? TEXT_LEAVE_SPACE
		: is_group(info->room) ? TEXT_LEAVE_ROOM : TEXT_LEAVE_CHAT);
	gtk_widget_add_css_class(leave_row, "destructive-action");
	g_signal_connect(leave_row, "activated", G_CALLBACK(click_leave), info);
	adw_preferences_group_add(leaving, leave_row);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(report_row), info->room->is_space ? TEXT_REPORT_SPACE
		: TEXT_REPORT_ROOM);
	g_signal_connect(report_row, "activated", G_CALLBACK(click_report), info);
	/* The page of the other person in a direct chat reports them */
	gtk_widget_set_visible(report_row, is_group(info->room));
	adw_preferences_group_add(leaving, report_row);
	adw_preferences_page_add(page, leaving);

	GtkWidget *header = adw_header_bar_new();
	info->edit = gtk_button_new_from_icon_name("document-edit-symbolic");
	gtk_widget_set_tooltip_text(info->edit, TEXT_EDIT);
	g_signal_connect(info->edit, "clicked", G_CALLBACK(click_edit), info);
	adw_header_bar_pack_start(ADW_HEADER_BAR(header), info->edit);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(page));
	return adw_navigation_page_new_with_tag(view, get_info_title(info->room), "info");
}


static void forget_dialog(AdwDialog *dialog, ChatInfo *info) {
	info->dialog = NULL;
	clear_media_cache(info->media);
	load_members(info->member_list, NULL);
	follow_info(info->session, NULL);
	g_clear_object(&info->room);
}


void open_chat_info(ChatInfo *info, GtkWidget *parent, CrimsonRoom *room, const char *tag) {
	const int DIALOG_WIDTH = 440;
	const int DIALOG_HEIGHT = 680;

	if (info->dialog)
		return;
	info->room = g_object_ref(room);
	follow_info(info->session, room->id);
	load_members(info->member_list, room->id);
	info->dialog = adw_dialog_new();
	adw_dialog_set_content_width(info->dialog, DIALOG_WIDTH);
	adw_dialog_set_content_height(info->dialog, DIALOG_HEIGHT);
	info->pages = ADW_NAVIGATION_VIEW(adw_navigation_view_new());
	AdwNavigationPage *pages[] = {create_info_page(info), create_invite_page(info), create_members_page(info->member_list, open_member, info),
		create_edit_page(info, room->is_space), create_access_page(info->session, room->id, room->is_space, &info->access_editor),
		create_more_rooms_page(info), create_space_chats_page(info->session, room->id),
		create_files_page(info->session, info->media, room->id, go_to_picked, info),
		create_threads_page(info->session, room->id, go_to_picked, info)};

	for (guint index = 0; index < G_N_ELEMENTS(pages); index++)
		adw_navigation_view_add(info->pages, pages[index]);
	if (tag)
		adw_navigation_view_replace_with_tags(info->pages, (const char *[]){"info", tag}, 2);
	set_dialog_content(info->dialog, GTK_WIDGET(info->pages));
	g_signal_connect(info->dialog, "closed", G_CALLBACK(forget_dialog), info);
	update_chat_notifications(info);
	show_kind(info);
	show_room_identity(info);
	adw_dialog_present(info->dialog, parent);
	if (g_strcmp0(tag, "invite") == 0)
		start_invite_search(info);
}


void return_to_more_rooms(ChatInfo *info, GtkWidget *parent, CrimsonRoom *space, double scroll) {
	open_chat_info(info, parent, space, "more-rooms");
	keep_scroll(info->more_rooms_scroll, scroll);
}


void close_chat_info(ChatInfo *info, const char *kept_id) {
	if (info->dialog && g_strcmp0(info->room->id, kept_id) != 0)
		adw_dialog_close(info->dialog);
}


void close_info_of(ChatInfo *info, const char *room_id) {
	if (info->dialog && g_str_equal(info->room->id, room_id))
		adw_dialog_close(info->dialog);
}


void show_media_of_info(ChatInfo *info, const char *request, GBytes *bytes) {
	receive_media(info->media, request, bytes);
}


void load_failed_media_of_info(ChatInfo *info) {
	load_failed_pictures(info->media);
}


ChatInfo *create_chat_info(Session *session, void (*left)(const char *room_id, gpointer data), MessagePicked picked,
	SpaceRoomChosen chosen, gpointer data) {
	ChatInfo *info = g_new0(ChatInfo, 1);

	info->session = session;
	info->left = left;
	info->picked = picked;
	info->chosen = chosen;
	info->member_list = create_member_list(session);
	info->media = create_media_cache(session);
	info->data = data;
	g_signal_connect(session->invitees, "items-changed", G_CALLBACK(follow_invitees), info);
	g_signal_connect(info->member_list->people, "items-changed", G_CALLBACK(follow_members), info);
	g_signal_connect(session->info_rooms, "items-changed", G_CALLBACK(follow_info_rooms), info);
	g_signal_connect(session->rooms, "items-changed", G_CALLBACK(follow_rooms), info);
	g_signal_connect(session->open_rooms, "items-changed", G_CALLBACK(follow_rooms), info);
	g_signal_connect(session->spaces, "items-changed", G_CALLBACK(follow_rooms), info);
	return info;
}
