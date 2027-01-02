#include "app/preferences.h"
#include "app/sounds.h"
#include "common/app/browser.h"
#include "common/app/desktop-notices.h"
#include "common/app/desktop-quiet.h"
#include "common/app/startup.h"
#include "common/storage/key-store.h"
#include "common/tray/tray.h"
#include "common/widgets/loading.h"
#include "common/widgets/panes.h"
#include "common/widgets/sidebar-width.h"
#include "common/widgets/search-title.h"
#include "common/widgets/spacing.h"
#include "common/widgets/still-page.h"
#include "common/widgets/toasts.h"
#include "common/window/navigation.h"
#include "common/window/window-geometry.h"
#include "conversation/conversation.h"
#include "conversation/long-editor.h"
#include "emoji/tile-preview.h"
#include "lang/en.h"
#include "media/animation.h"
#include "media/avatars.h"
#include "media/viewer.h"
#include "rooms/chat-list.h"
#include "rooms/more-rooms.h"
#include "rooms/room-card.h"
#include "rooms/space-rail.h"
#include "spelling/languages.h"
#include "voice/call-bar.h"
#include "voice/ring.h"
#include "voice/voice-strip.h"
#include "voice/voice-window.h"
#include "wall/chat-wall.h"
#include "widgets/css-class.h"
#include "widgets/dialog-toasts.h"
#include "widgets/kept-scroll.h"
#include "widgets/menu-popover.h"
#include "widgets/over-chat.h"
#include "widgets/questions.h"
#include "widgets/title-bar.h"
#include "widgets/window-focus.h"
#include "window/chat-info.h"
#include "window/forward.h"
#include "window/person-page.h"
#include "window/message-edits.h"
#include "window/message-search.h"
#include "window/members-panel.h"
#include "window/new-room.h"
#include "window/recovery.h"
#include "window/settings.h"
#include "window/shortcuts.h"
#include "window/sign-in.h"
#include "window/space-preview.h"
#include "window/verification.h"
#include "window/window.h"

#define MEMBERS_CONDITION "min-width: 700px"
#define CONTENT_MINIMUM_WIDTH 420
#define CONTENT_MINIMUM_HEIGHT 300
#define DEFAULT_WIDTH 1200
#define DEFAULT_HEIGHT 700
#define MINIMUM_WIDTH 452
#define MINIMUM_HEIGHT 668
#define SIDEBAR_WIDTH 420
#define SIDEBAR_MINIMUM 410
#define SIDEBAR_MAXIMUM 640
#define STATE_FILE "window.ini"
#define STATE_GROUP "Window"
#define SIDEBAR_KEY "sidebar-width"
#define MEMBERS_KEY "shows-members"
#define HEADER_AVATAR_SIZE 32
#define INVITE_SPINNER_HEIGHT 32

/* What the pane of the open chat shows */
typedef struct {
	/* NULL for no chat, which in a narrow window shows the list */
	CrimsonRoom *room;
	char *thread_id;
	gboolean is_preview;
	/* How far the page of a room to join is scrolled */
	double scroll;
	/* The space whose rooms to join show in its info over it, and how far those are scrolled, or NULL */
	CrimsonRoom *space;
	double space_scroll;
	/* What the list beside it showed, as shown_space_id tells */
	char *list_id;
	/* The user left it from that list */
	gboolean was_in_list;
	/* What a page with no chat yet waits for, or NULL */
	const char *request;
} Page;

struct Window {
	AdwApplicationWindow *window;
	Session *session;
	Tray *tray;
	WindowGeometry geometry;
	int sidebar_width;
	gboolean starts_with_members;
	MembersPanel *members;
	gboolean is_quitting;
	gboolean was_offline;
	GtkWidget *pages, *sign_in, *panes, *sidebar, *chat_pages, *chat_list, *more_rooms, *account_title, *search;
	/* The list's title, which the search button swaps for the search field */
	SearchTitle *search_title;
	/* The list's title, which opens the picked space's info */
	GtkWidget *account_title_button;
	/* The low priority chats have a way back in place of the menu */
	GtkWidget *main_menu, *list_back_button;
	RecoveryPrompt *recovery;
	VerificationPrompt *verification;
	NewRoomPrompt *new_room;
	ChatInfo *chat_info;
	/* The chat's name and picture over the chat, which open its info */
	GtkWidget *content_title_button, *message_search;
	VoiceWindow *voice;
	Ring *ring;
	/* The way to the voice chat of the open chat, who is in it, and the bars of the one that the user is in, one over the
	 * chat and one over the list, which a narrow window shows alone */
	GtkWidget *voice_button, *voice_strip, *chat_call, *list_call;
	Settings *settings;
	GtkWidget *content_title, *content_pages, *back_button, *conversation;
	/* One over the chat, and one over the list, which a narrow window shows alone */
	AdwBanner *chat_suspended, *list_suspended;
	GtkWidget *invite_buttons, *invite_safety, *invite_spinner;
	GtkWidget *join_button, *decline_button, *preview_button, *block_button;
	/* A still image of the chat pane, which a thread slides in over and the chat slides back over */
	GtkWidget *still_page;
	/* The same for the chat list, which waits for the chats of the next list before that slides in this way */
	GtkWidget *still_list;
	GtkStackTransitionType list_slide;
	AdwAvatar *content_avatar;
	/* A chat to join or an invite, and the picked space while no chat is open */
	RoomCard invite, space;
	AdwToastOverlay *toasts;
	/* The chat picked in the list, which may be an invite or a public chat with no timeline open */
	char *selected_room_id;
	/* What the waiting page waits for, which opens unless the user goes elsewhere first, or NULL */
	char *awaited_request;
	/* A link opened before an account was signed in, which opens once one is, or NULL */
	char *kept_link;
	/* The pages that led to the shown one, the nearest last, which going back returns to */
	GPtrArray *earlier_pages;
	/* The lists picked before the shown one, with the chat that was open beside each, and the nearest last. Each is there
	 * once, so going back through them never swings between two */
	GPtrArray *earlier_tabs;
	GtkAdjustment *invite_scroll;
	gboolean shows_invite;
	/* The chat, invite, public chat or person shown beside the list, as it was last listed, since a search may hide it
	 * and only the search lists hold public chats and people */
	CrimsonRoom *shown_room;
	/* The status of the other person when it is a direct chat, or NULL */
	CrimsonStatus *other_status;
	GtkWidget *space_rail, *empty_page, *empty_action, *no_results, *invite_friend, *section_line, *section_title, *section_close, *chat_column, *hint, *space_invite, *list_waiting, *list_waiting_text;
	/* The day of the year the dates on screen were named on */
	int shown_day;
};

static Window *main_window;


Window *get_main_window(void) {
	return main_window;
}


GtkWindow *get_gtk_window(Window *window) {
	return GTK_WINDOW(window->window);
}


static void load_window_state(Window *window) {
	g_autofree char *path = get_state_file_path(STATE_FILE);
	g_autoptr(GKeyFile) file = load_key_file(path, G_KEY_FILE_NONE);

	load_window_geometry(file, &window->geometry, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	window->sidebar_width = read_key_integer(file, STATE_GROUP, SIDEBAR_KEY, SIDEBAR_WIDTH, SIDEBAR_MINIMUM,
		SIDEBAR_MAXIMUM);
	window->starts_with_members = read_key_boolean(file, STATE_GROUP, MEMBERS_KEY, TRUE);
}


static void save_window_state(Window *window) {
	g_autofree char *path = get_state_file_path(STATE_FILE);
	g_autoptr(GKeyFile) file = g_key_file_new();

	read_window_geometry(GTK_WINDOW(window->window), &window->geometry);
	store_window_geometry(file, &window->geometry);
	if (window->sidebar_width != SIDEBAR_WIDTH)
		g_key_file_set_integer(file, STATE_GROUP, SIDEBAR_KEY, window->sidebar_width);
	g_key_file_set_boolean(file, STATE_GROUP, MEMBERS_KEY, wants_members(window->members));
	save_key_file(file, path);
}


static void remember_sidebar_width(int width, gpointer data) {
	Window *window = data;
	window->sidebar_width = width;
	save_window_state(window);
}


/* The list's header names the connection only while it does not work */
static const char *describe_connection(SessionState state) {
	switch (state) {
	case SESSION_ONLINE:
		return NULL;
	case SESSION_OFFLINE:
		return TEXT_STATE_OFFLINE;
	case SESSION_FAILED:
		return TEXT_STATE_ERROR;
	default:
		return TEXT_STATE_CONNECTING;
	}
}


/* What went wrong, or how the connection does not work, or NULL while all is well */
static const char *describe_trouble(Session *session) {
	return session->problem ? session->problem : describe_connection(session->state);
}


static void show_open_room(Window *window, CrimsonRoom *room);
static void leave_page(Window *window);
static void show_chat_header(Window *window, CrimsonRoom *room);
static GtkWidget *get_front_window(Window *window);
static void choose_space(const char *space_id, gpointer data);
static void show_empty_pane(Window *window);
static void set_inert(GtkWidget *button, gboolean is_inert);
static void show_tray_dot(Window *window);
static void choose_rail_space(const char *space_id, gpointer data);


static void show_suspension(Window *window) {
	Session *session = window->session;
	AdwBanner *const banners[] = {window->chat_suspended, window->list_suspended};
	const char *help = session->suspension_help;

	for (guint index = 0; index < G_N_ELEMENTS(banners); index++)
		adw_banner_set_button_label(banners[index], help && help[0] ? TEXT_CONTACT_ADMINS : NULL);
	adw_banner_set_revealed(window->chat_suspended, session->is_suspended);
	adw_banner_set_revealed(window->list_suspended,
		session->is_suspended && crimson_panes_get_collapsed(CRIMSON_PANES(window->panes)));
}


/* The user looks at a room they are not in, or waits for what a link leads to */
static gboolean is_visiting(Window *window) {
	return window->shows_invite || window->awaited_request;
}


/* Back leads out of a thread and to the page before, and in a narrow window from the chat to the list. An empty search
 * stays open for as long as Back may lead to it */
static void show_back_button(Window *window) {
	gboolean has_page_before = window->earlier_pages->len > 0 || is_visiting(window)
		|| crimson_panes_get_collapsed(CRIMSON_PANES(window->panes));

	gtk_widget_set_visible(window->back_button, window->session->open_thread_id || has_page_before);
	window->search_title->results = has_page_before ? window->panes : window->chat_column;
}


/* The picked space, or NULL for the chats in none */
static CrimsonRoom *find_shown_space(Session *session) {
	return session->shown_space_id ? find_room(G_LIST_MODEL(session->spaces), session->shown_space_id) : NULL;
}


static gboolean is_search_open(Window *window) {
	return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(window->search_title->button));
}


/* The list goes back to the space that was picked before the search */
static void close_search(Window *window) {
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(window->search_title->button), FALSE);
}


/* The low priority chats are a page over the lists of the rail, unless they are in the rail themselves */
static gboolean has_low_priority_page(Window *window) {
	return shows_low_priority(window->session) && !get_preferences()->shows_low_priority_row;
}


/* A list that slides in waits until its chats are there, so it never shows the ones before */
static void show_list_page(Window *window, const char *page) {
	gboolean is_slide = window->list_slide != GTK_STACK_TRANSITION_TYPE_NONE;

	if (is_slide && (is_search_open(window) || *window->session->rooms_text || !knows_shown_rooms(window->session)))
		return;
	gtk_stack_set_visible_child_full(GTK_STACK(window->chat_pages), page, window->list_slide);
	window->list_slide = GTK_STACK_TRANSITION_TYPE_NONE;
}


/* Each space stays as the user left it, so one they just joined shows its rooms */
static void keep_fold(gboolean is_folded, gpointer data) {
	Window *window = data;

	set_space_folded(window->session->joinable_space_id, is_folded);
}


/* An empty list offers what fills it */
static void describe_empty_list(Window *window) {
	Session *session = window->session;
	gboolean is_low_priority = shows_low_priority(session);
	gboolean can_join = g_list_model_get_n_items(G_LIST_MODEL(session->space_rooms)) > 0;
	g_autoptr(CrimsonRoom) space = find_shown_space(session);

	adw_status_page_set_title(ADW_STATUS_PAGE(window->empty_page), is_low_priority ? TEXT_NO_LOW_PRIORITY_CHATS_TITLE
		: can_join ? TEXT_IN_NO_SPACE_ROOM_TITLE : session->shown_space_id ? TEXT_NO_SPACE_ROOMS_TITLE : TEXT_NO_CHATS_TITLE);
	adw_status_page_set_description(ADW_STATUS_PAGE(window->empty_page),
		is_low_priority ? TEXT_NO_LOW_PRIORITY_CHATS : can_join || session->shown_space_id ? NULL : TEXT_NO_CHATS);
	gtk_widget_set_visible(window->empty_action, !is_low_priority && (!space || space->can_add_rooms));
	gtk_button_set_label(GTK_BUTTON(window->empty_action), space ? TEXT_NEW_ROOM : TEXT_FIND_CHATS);
}


static void click_empty_action(GtkButton *button, Window *window) {
	g_autoptr(CrimsonRoom) space = find_shown_space(window->session);

	if (space)
		gtk_widget_activate_action(GTK_WIDGET(button), "win.new-room", "s", space->id);
	else
		gtk_widget_activate_action(GTK_WIDGET(button), "win.search", NULL);
}


/* Whether the list has a chat of the user, besides a Saved Messages that they never opened */
static gboolean has_own_chats(Session *session) {
	guint count = g_list_model_get_n_items(G_LIST_MODEL(session->rooms));
	g_autoptr(CrimsonRoom) first = g_list_model_get_item(G_LIST_MODEL(session->rooms), 0);

	return count > 1 || (first && !is_unused(first));
}


/* Whether the user has nobody to talk to yet, once that is known */
static gboolean lacks_chats(Session *session) {
	return !session->shown_space_id && knows_shown_rooms(session) && !has_own_chats(session);
}


/* The pane beside the list has the room to say that there are no chats yet */
static gboolean says_beside_list(Window *window) {
	const char *shown = gtk_stack_get_visible_child_name(GTK_STACK(window->content_pages));

	return lacks_chats(window->session) && g_strcmp0(shown, "hint") == 0
		&& !crimson_panes_get_collapsed(CRIMSON_PANES(window->panes));
}


/* Only a search that the user has not begun offers it. The line slides while the search is open, and is there from the
 * start when that opens */
static void show_invite_link(Window *window, gboolean is_begun) {
	gboolean is_open = is_search_open(window);

	gtk_revealer_set_reveal_child(GTK_REVEALER(window->invite_friend), is_open && !is_begun);
	gtk_widget_set_visible(window->invite_friend, is_open);
}


/* An open section says that the search only looks in it, with the way back to all of them */
static void show_section_line(Window *window, OpenSection section, gboolean has_results) {
	g_autofree char *results = has_results ? g_strdup_printf(TEXT_RESULTS_IN, section.title, section.count) : NULL;

	gtk_widget_set_visible(window->section_line, section.title != NULL);
	set_css_class(window->chat_column, "in-section", section.title != NULL);
	if (!section.title)
		return;
	gtk_label_set_text(GTK_LABEL(window->section_title), results ? results : section.title);
	gtk_button_set_label(GTK_BUTTON(window->section_close),
		*gtk_editable_get_text(GTK_EDITABLE(window->search)) ? TEXT_SEARCH_ALL : TEXT_SHOW_FEWER);
}


static void describe_no_results(Window *window, const char *section) {
	g_autofree char *title = section ? g_strdup_printf(TEXT_NOTHING_FOUND_IN, section) : g_strdup(TEXT_NO_CHATS_FOUND);

	adw_status_page_set_title(ADW_STATUS_PAGE(window->no_results), title);
	adw_status_page_set_description(ADW_STATUS_PAGE(window->no_results), window->session->state == SESSION_OFFLINE
		? TEXT_SEARCH_OFFLINE : section ? NULL : TEXT_HOW_TO_FIND_PERSON);
}


/* The header names the picked list, and else the app, over a connection that does not work or the size of the space */
static void show_chat_list_state(Window *window) {
	Session *session = window->session;
	const char *subtitle = describe_trouble(session);
	gboolean has_chats = has_own_chats(session) || g_list_model_get_n_items(G_LIST_MODEL(session->people)) > 0
		|| g_list_model_get_n_items(G_LIST_MODEL(session->yourself)) > 0
		|| g_list_model_get_n_items(G_LIST_MODEL(session->found_messages)) > 0
		|| g_list_model_get_n_items(G_LIST_MODEL(session->directory)) > 0;
	gboolean has_rows = has_chats || g_list_model_get_n_items(G_LIST_MODEL(session->rooms)) > 0;

	gboolean is_searching = *gtk_editable_get_text(GTK_EDITABLE(window->search)) != '\0';
	/* A search looks through every chat, so it names no space */
	g_autoptr(CrimsonRoom) space = is_searching ? NULL : find_shown_space(session);

	/* A search belongs to no space, so it lists no rooms to join in one */
	gboolean has_more_rooms = !is_search_open(window) && !get_preferences()->hides_more_rooms
		&& g_list_model_get_n_items(G_LIST_MODEL(session->space_rooms)) > 0;
	show_more_rooms_bar(window->more_rooms, has_more_rooms, is_space_folded(session->joinable_space_id));
	show_low_priority_row(window->space_rail, get_preferences()->shows_low_priority_row);
	if (is_search_open(window) || has_low_priority_page(window))
		unpick_space(window->space_rail);
	else
		pick_space(window->space_rail, session->shown_space_id);
	show_space_badges(window->space_rail);
	show_back_button(window);
	gtk_widget_set_visible(window->main_menu, !has_low_priority_page(window));
	gtk_widget_set_visible(window->list_back_button, has_low_priority_page(window));
	show_listed_states(window->chat_list);
	if (!window->selected_room_id && !window->awaited_request)
		show_empty_pane(window);
	adw_window_title_set_title(ADW_WINDOW_TITLE(window->account_title), space ? space->name
		: shows_low_priority(session) && !is_searching ? TEXT_LOW_PRIORITY_CHATS : TEXT_APPLICATION_NAME);
	g_autofree char *members = space && !subtitle ? describe_members(space) : NULL;
	adw_window_title_set_subtitle(ADW_WINDOW_TITLE(window->account_title), subtitle ? subtitle : members ? members : "");
	gtk_widget_set_tooltip_text(window->account_title_button, subtitle ? subtitle : space ? TEXT_SPACE_INFO : NULL);
	/* Only a picked space has info to open, while the title keeps its tooltip */
	set_inert(window->account_title_button, space == NULL);
	/* A list with nothing in it yet waits for the server's answer before it says that it is empty, so its button never
	 * makes way for a list just as the user clicks it */
	OpenSection section = get_open_section(window->chat_list);
	gboolean is_more_coming = !is_searching ? session->is_listing_space
		: session->is_searching_directory && (!section.title || section.is_from_server);
	gboolean is_waiting = is_more_coming || !knows_shown_rooms(session);
	if (section.title)
		has_rows = section.count > 0;
	const char *page = has_rows || has_more_rooms ? "list" : is_waiting ? "loading"
		: is_searching || section.title ? "no-results" : "list";
	gboolean says_empty = !has_chats && !is_waiting && !is_searching && !says_beside_list(window);

	show_invite_link(window, is_searching || section.title);
	gtk_widget_set_visible(window->empty_page, says_empty);
	gtk_widget_set_visible(window->chat_list, has_rows || !says_empty);
	gtk_widget_set_vexpand(window->chat_list, !says_empty);
	show_list_page(window, page);
	gtk_widget_set_visible(window->list_waiting, is_more_coming);
	/* The words stay while the sign goes away */
	if (is_more_coming)
		gtk_label_set_text(GTK_LABEL(window->list_waiting_text), is_searching ? TEXT_SEARCHING : TEXT_LISTING_ROOMS);
	describe_empty_list(window);
	show_section_line(window, section, is_searching && (has_rows || !is_waiting));
	describe_no_results(window, section.title);
	if (window->tray)
		show_tray_dot(window);
	follow_recovery_need(window->recovery);
	update_settings(window->settings);
}


static void show_tray_dot(Window *window) {
	TrayDot dot = get_preferences()->tray_dot;

	set_tray_attention(window->tray, (dot == TRAY_DOT_WANTED && window->session->wants_attention)
		|| (dot == TRAY_DOT_ANY && window->session->has_unread));
}


static void set_inert(GtkWidget *button, gboolean is_inert) {
	gtk_widget_set_focusable(button, !is_inert);
	set_css_class(button, "inert", is_inert);
}


/* A direct chat says when the other person was last around, once that is known */
static char *describe_direct_chat(Session *session, CrimsonRoom *room) {
	char *status = room->other[0] ? describe_status(get_status(session, room->other)) : NULL;

	return status ? status : g_strdup(TEXT_DIRECT_CHAT);
}


static void follow_other(CrimsonStatus *status, Window *window) {
	if (window->shown_room)
		show_chat_header(window, window->shown_room);
}


static void watch_other(Window *window, CrimsonRoom *room) {
	CrimsonStatus *status = room && room->other[0] ? get_status(window->session, room->other) : NULL;

	if (status == window->other_status)
		return;
	if (window->other_status)
		g_signal_handlers_disconnect_by_data(window->other_status, window);
	g_set_object(&window->other_status, status);
	if (status)
		g_signal_connect(status, "changed", G_CALLBACK(follow_other), window);
}


static void show_call_bars(Window *window) {
	gboolean is_narrow = crimson_panes_get_collapsed(CRIMSON_PANES(window->panes));

	show_call_bar(window->list_call, TRUE);
	show_call_bar(window->chat_call, is_narrow);
}


/* Saved Messages has nobody to talk with, and neither has a direct chat that the other one left, a thread or a chat that
 * the user is not in */
static void show_voice_entry(Window *window) {
	const Session *session = window->session;
	CrimsonRoom *room = window->shown_room;
	gboolean is_talkable = room && !window->shows_invite && !session->previewed_room && !session->open_thread_id
		&& !room->is_saved && !room->is_space && !room->is_person && !room->is_public && !session->new_chat
		&& !(room->is_direct && is_only_user(room));
	gboolean is_inside = is_in_call(window->session, room);
	const char *hurdle = find_talk_hurdle(session);

	show_voice_strip(window->voice_strip, is_talkable ? room : NULL);
	gtk_widget_set_visible(window->voice_button, is_talkable && (session->call.is_offered || is_inside));
	gtk_widget_set_sensitive(window->voice_button, !hurdle || is_inside);
	set_css_class(window->voice_button, "success", is_inside);
	gtk_widget_set_tooltip_text(window->voice_button, is_inside ? TEXT_SHOW_VOICE_CHAT
		: hurdle ? hurdle : room && room->talkers ? TEXT_JOIN_VOICE_CHAT : TEXT_START_VOICE_CHAT);
}


void show_call_of_user(Window *window) {
	Call *call = &window->session->call;

	if (call->problem && !is_voice_window_shown(window->voice)) {
		show_toast(window, call->problem);
		g_clear_pointer(&call->problem, g_free);
	}
	show_call(window->voice);
	show_ring(window->ring);
	show_call_bars(window);
	show_voice_entry(window);
}


void answer_ring(Window *window) {
	g_autoptr(CrimsonRoom) caller = take_ring(window->session);

	if (caller)
		open_voice_chat(window->voice, caller);
}


static void voice_chat_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (window->shown_room)
		open_voice_chat(window->voice, window->shown_room);
}


/* The header of a chat names it and says what kind it is, so the user knows where they are */
static void show_chat_header(Window *window, CrimsonRoom *room) {
	Session *session = window->session;
	gboolean has_many = room && is_among_many(room);
	g_autofree char *kind = !room ? g_strdup("")
		: session->previewed_room ? g_strdup(TEXT_PREVIEW)
		: room->is_invite ? g_strdup(TEXT_INVITE)
		: room->is_asked ? g_strdup(TEXT_ASKED)
		: room->is_public ? g_strdup(describe_kind(room))
		: room->is_person ? g_strdup(is_yourself(session, room) ? TEXT_SEEN_BY_OTHERS : TEXT_PERSON)
		: !has_many ? describe_direct_chat(session, room)
		: is_only_user(room) ? g_strdup(TEXT_ONLY_YOU)
		: describe_members(room);

	gboolean is_thread = room && session->open_thread_id && g_strcmp0(room->id, session->open_room_id) == 0;
	/* A narrow window hides the list, which shows the chat's picture and any trouble otherwise */
	gboolean is_narrow = crimson_panes_get_collapsed(CRIMSON_PANES(window->panes));
	const char *trouble = room && is_narrow ? describe_trouble(session) : NULL;

	watch_other(window, has_many ? NULL : room);
	/* A thread names itself over the chat it belongs to */
	adw_window_title_set_title(ADW_WINDOW_TITLE(window->content_title), is_thread ? TEXT_THREAD : room ? room->name : "");
	if (room)
		show_room_avatar(window->content_avatar, room);
	gtk_widget_set_visible(GTK_WIDGET(window->content_avatar), room && is_narrow);
	adw_window_title_set_subtitle(ADW_WINDOW_TITLE(window->content_title),
		trouble ? trouble : is_thread ? room->name : kind);
	gboolean is_inside = room && !window->shows_invite && !session->previewed_room;
	if (room)
		show_senders(window->conversation, has_many);
	set_css_class(window->content_title, "active-status", is_inside && !trouble && !is_thread && window->other_status
		&& window->other_status->is_active);
	show_members_of(window->members, has_many && is_inside && !is_only_user(room) ? room->id : NULL);
	gtk_widget_set_visible(window->content_title_button, room != NULL);
	gtk_widget_set_tooltip_text(window->content_title_button, room ? get_info_title(room) : NULL);
	gtk_widget_set_can_target(window->content_title_button, room && !window->shows_invite);
	gtk_widget_set_focusable(window->content_title_button, room && !window->shows_invite);
	gtk_widget_set_visible(window->message_search, room && !window->shows_invite);
	show_voice_entry(window);
}


/* An invite shows who sent it, while a chat to join shows its topic */
static char *describe_join(CrimsonRoom *room) {
	if (room->is_asked)
		return g_strdup(TEXT_ASKED_DESCRIPTION);
	if (!room->is_invite)
		return NULL;
	if (room->sender[0])
		return g_markup_printf_escaped(room->is_space ? TEXT_INVITED_TO_SPACE_BY : TEXT_INVITED_BY, room->sender);
	return g_strdup(room->is_space ? TEXT_INVITED_TO_SPACE_BY_SOMEONE : TEXT_INVITED_BY_SOMEONE);
}


/* A join or a new chat waits for the server, so its buttons rest and a waiting sign shows if it takes a while */
static void set_invite_waiting(Window *window, gboolean is_waiting) {
	gtk_widget_set_sensitive(window->invite_buttons, !is_waiting);
	gtk_widget_set_sensitive(window->invite_safety, !is_waiting);
	g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(window->window), "join-chat")),
		!is_waiting);
	gtk_widget_set_visible(window->invite_spinner, is_waiting);
}


static void show_invite(Window *window, CrimsonRoom *room) {
	g_autofree char *description = describe_join(room);

	show_room_card(&window->invite, room, description);
	set_card_compact(&window->invite, room->is_space);
	/* What is in a space arrives later, and would move the buttons of a centred card */
	gtk_widget_set_valign(window->invite.box, room->is_space ? GTK_ALIGN_START : GTK_ALIGN_CENTER);
	gtk_button_set_label(GTK_BUTTON(window->join_button), room->is_person ? TEXT_SEND_MESSAGE
		: room->takes_requests ? TEXT_ASK_TO_JOIN : TEXT_JOIN);
	gtk_widget_set_visible(window->join_button, !room->is_asked && !is_yourself(window->session, room));
	gtk_button_set_label(GTK_BUTTON(window->decline_button), room->is_asked ? TEXT_TAKE_BACK_REQUEST : TEXT_DECLINE);
	gtk_widget_set_visible(window->decline_button, room->is_invite || room->is_asked);
	gtk_widget_set_visible(window->preview_button, room->can_preview && !room->is_space);
	gtk_widget_set_visible(window->invite_safety, room->is_invite);
	/* Nobody knows whom to block when the server does not tell who sent it */
	gtk_widget_set_visible(window->block_button, room->inviter[0]);
}


/* One notification for each chat and each thread, which its newest message replaces and opening the chat takes away */
static char *describe_notification_id(const char *room_id, const char *thread_id) {
	return g_strdup_printf("chat:%s %s", room_id, thread_id);
}


void withdraw_notices(const char *room_id) {
	withdraw_desktop_notices(room_id);
}


void withdraw_thread_notice(const char *room_id, const char *thread_id) {
	g_autofree char *id = describe_notification_id(room_id, thread_id);

	withdraw_desktop_notice(id);
}


/* With no chat open, the pane shows the picked space, so the user sees where they are, or what to do when the list
 * does not say it already */
static void show_empty_pane(Window *window) {
	g_autoptr(CrimsonRoom) space = find_shown_space(window->session);

	if (space) {
		show_room_card(&window->space, space, NULL);
		gtk_widget_set_visible(window->space_invite, space->can_invite);
	}
	gtk_label_set_text(GTK_LABEL(window->hint), lacks_chats(window->session) ? TEXT_NO_CHATS : TEXT_PICK_CHAT);
	gtk_stack_set_visible_child_name(GTK_STACK(window->content_pages), space ? "space"
		: !is_search_open(window) && (has_own_chats(window->session) || lacks_chats(window->session)) ? "hint" : "none");
}


static gboolean is_own_chat(CrimsonRoom *room) {
	return room && !room->is_invite && !room->is_asked && !room->is_public && !room->is_person;
}


static void free_page(gpointer data) {
	Page *page = data;

	g_clear_object(&page->room);
	g_clear_object(&page->space);
	g_free(page->thread_id);
	g_free(page->list_id);
	g_free(page);
}


static Page describe_shown_page(Window *window) {
	GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(window->window));

	return (Page){
		.room = window->shown_room,
		.thread_id = window->session->open_thread_id,
		.is_preview = window->session->previewed_room != NULL,
		.scroll = gtk_adjustment_get_value(window->invite_scroll),
		.list_id = window->session->shown_space_id,
		.was_in_list = focus && gtk_widget_is_ancestor(focus, window->sidebar),
	};
}


static Page *copy_shown_page(Window *window) {
	Page *page = g_new(Page, 1);

	*page = describe_shown_page(window);
	page->room = page->room ? g_object_ref(page->room) : NULL;
	page->thread_id = g_strdup(page->thread_id);
	page->list_id = g_strdup(page->list_id);
	return page;
}


/* Going back from the next page returns to the shown one, or to the info of the space over it */
static void remember_page(Window *window, CrimsonRoom *space, double space_scroll) {
	if (!window->shown_room && !space)
		return;
	Page *page = copy_shown_page(window);
	page->space = space ? g_object_ref(space) : NULL;
	page->space_scroll = space_scroll;
	g_ptr_array_add(window->earlier_pages, page);
}


static gboolean is_same_page(const Page *page, const Page *other) {
	return page->room && other->room && g_str_equal(page->room->id, other->room->id)
		&& g_strcmp0(page->thread_id, other->thread_id) == 0 && page->is_preview == other->is_preview && !page->space;
}


/* A page that opens again right over itself, such as by a link to its own chat, is one step back and not two */
static void forget_same_page(Window *window, const Page *page) {
	GPtrArray *pages = window->earlier_pages;

	if (pages->len > 0 && is_same_page(g_ptr_array_index(pages, pages->len - 1), page))
		g_ptr_array_set_size(pages, (int)pages->len - 1);
}


static void close_page_room(Page *page) {
	g_clear_object(&page->room);
	g_clear_pointer(&page->thread_id, g_free);
	page->is_preview = FALSE;
}


/* A tab comes back with its chat, but not with a room to join or a person that was only looked at */
static void remember_tab(Window *window) {
	Page *tab = copy_shown_page(window);

	if (!is_own_chat(tab->room))
		close_page_room(tab);
	g_ptr_array_add(window->earlier_tabs, tab);
}


static void forget_tab(Window *window, const char *list_id) {
	for (guint index = window->earlier_tabs->len; index > 0; index--) {
		Page *tab = g_ptr_array_index(window->earlier_tabs, index - 1);
		if (g_strcmp0(tab->list_id, list_id) == 0)
			g_ptr_array_remove_index(window->earlier_tabs, index - 1);
	}
}


static void show_list(Window *window, const char *list_id) {
	forget_tab(window, list_id);
	show_space(window->session, list_id);
}


/* A chat or space that is gone is no longer a page to go back to */
static void forget_pages_of(Window *window, const char *room_id) {
	const Page shown = describe_shown_page(window);

	forget_tab(window, room_id);
	for (guint index = 0; index < window->earlier_tabs->len; index++) {
		Page *tab = g_ptr_array_index(window->earlier_tabs, index);
		if (tab->room && g_str_equal(tab->room->id, room_id))
			close_page_room(tab);
	}
	for (guint index = window->earlier_pages->len; index > 0; index--) {
		Page *page = g_ptr_array_index(window->earlier_pages, index - 1);
		if (page->space && g_str_equal(page->space->id, room_id))
			g_clear_object(&page->space);
		if (page->room ? g_str_equal(page->room->id, room_id) : !page->space)
			g_ptr_array_remove_index(window->earlier_pages, index - 1);
	}
	forget_same_page(window, &shown);
	show_back_button(window);
}


static void open_page(Window *window, const Page *page) {
	Session *session = window->session;
	CrimsonRoom *room = page->room;
	gboolean is_chat = is_own_chat(room);
	const char *opened_id = is_chat || page->is_preview ? room->id : NULL;
	gboolean is_list = !room && !page->request;

	forget_same_page(window, page);
	put_chat_away(window->conversation);
	g_free(window->selected_room_id);
	window->selected_room_id = room ? g_strdup(room->id) : NULL;
	g_free(window->awaited_request);
	window->awaited_request = g_strdup(page->request);
	g_set_object(&window->shown_room, room);
	window->shows_invite = room && !is_chat;
	/* Before anything on the page changes, so it slides away as it looked */
	if (is_list)
		crimson_panes_set_show_content(CRIMSON_PANES(window->panes), FALSE);
	preview_space(session, window->shows_invite && room->is_space ? room->id : NULL);
	if (window->shows_invite) {
		show_invite(window, room);
		keep_scroll(window->invite_scroll, page->scroll);
	}
	set_invite_waiting(window, FALSE);
	if (room)
		gtk_stack_set_visible_child_name(GTK_STACK(window->content_pages), opened_id ? "chat" : "invite");
	else if (page->request)
		gtk_stack_set_visible_child_name(GTK_STACK(window->content_pages), "waiting");
	else
		show_empty_pane(window);
	select_listed_chat(window->chat_list, window->selected_room_id);
	select_more_room(window->more_rooms, window->selected_room_id);
	/* Picking the chat that is already open keeps what the user wrote in it */
	gboolean is_new_chat = opened_id && (g_strcmp0(session->open_room_id, opened_id) != 0
		|| g_strcmp0(session->open_thread_id, page->thread_id) != 0 || session->previewed_room || page->is_preview);
	if (g_strcmp0(session->open_room_id, opened_id) != 0) {
		close_open_viewer();
		close_chat_info(window->chat_info, opened_id);
		close_dialogs(window->window, TRUE);
		close_message_search();
	}
	/* Before the chat opens, so its messages come with the right sign at once */
	if (opened_id)
		show_readers_by_name(session, shows_readers(room));
	if (page->is_preview)
		open_preview(session, room);
	else
		open_room(session, opened_id, page->thread_id);
	/* The header also tells of a thread or a preview, which only now are closed */
	show_chat_header(window, room);
	show_back_button(window);
	if (room)
		withdraw_notices(room->id);
	if (is_new_chat)
		show_new_conversation(window->conversation);
	else if (is_chat)
		go_to_box(window->conversation);
	if (!is_list)
		crimson_panes_set_show_content(CRIMSON_PANES(window->panes), TRUE);
}


/* The space's card shows beside its chats */
static void replace_with_space(Window *window, const char *space_id) {
	if (g_strcmp0(space_id, window->session->shown_space_id) != 0)
		remember_tab(window);
	open_page(window, &(Page){0});
	show_list(window, space_id);
	close_search(window);
}


/* A chat picked in the list starts over, with no page before it */
static void show_open_room(Window *window, CrimsonRoom *room) {
	g_ptr_array_set_size(window->earlier_pages, 0);
	open_page(window, &(Page){.room = room});
}


/* The user may choose another sign, or a third person may come into the open chat */
static void follow_seen_sign(Window *window) {
	Session *session = window->session;
	gboolean is_named = window->shown_room ? shows_readers(window->shown_room) : session->names_readers;

	if (is_named == session->names_readers)
		return;
	show_readers_by_name(session, is_named);
	show_seen_sign(window->conversation);
}


/* An accepted invite turns into its chat, and a chat or an invite that changed shows its new details. A room that
 * moves in the list leaves it for a moment, so a missing room changes nothing, and Decline closes the view itself */
static void follow_open_room(GListModel *rooms, guint position, guint removed, guint added, Window *window) {
	g_autoptr(CrimsonRoom) room = find_room(rooms, window->selected_room_id);

	if (window->session->previewed_room && room && (room->is_invite || room->is_asked))
		close_preview(window);
	/* A request that was sent answers the click on its button */
	if (room && window->shown_room && room->is_asked != window->shown_room->is_asked)
		set_invite_waiting(window, FALSE);
	if (room)
		g_set_object(&window->shown_room, room);
	if (room && window->shows_invite && !room->is_invite && !room->is_asked)
		open_page(window, &(Page){.room = room});
	else if (room)
		show_chat_header(window, room);
	if (room) {
		follow_seen_sign(window);
		follow_unread(window->conversation, room);
	}
	if (room && window->shows_invite)
		show_invite(window, room);
}


static void follow_rooms(GListModel *rooms, guint position, guint removed, guint added, Window *window) {
	show_chat_list_state(window);
	follow_open_room(rooms, position, removed, added, window);
}


static void join_chat_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	CrimsonRoom *room = window->shown_room;

	if (!room)
		return;
	set_invite_waiting(window, TRUE);
	if (room->is_person) {
		start_chat(window->session, room->id);
		return;
	}
	if (room->takes_requests)
		ask_to_join(window->session, room);
	else
		join_room(window->session, room);
	/* The joined chat must reach the list, which a search text that only its address matched would hide */
	if (room->is_public)
		close_search(window);
	/* So must a chat of another space than the picked one, or of none */
	g_autoptr(CrimsonRoom) in_picked_space = find_room(G_LIST_MODEL(window->session->space_rooms), room->id);
	if (room->is_public && !room->is_space && !in_picked_space)
		reveal_room(window->session, room->id);
}


static void click_decline(GtkButton *button, Window *window) {
	g_autofree char *room_id = g_strdup(window->selected_room_id);

	leave_page(window);
	leave_room(window->session, room_id);
}


/* The invite may be gone, or another one open, since the question came up */
static void close_invite(const char *room_id) {
	if (main_window->shows_invite && g_strcmp0(room_id, main_window->selected_room_id) == 0)
		leave_page(main_window);
}


static void accept_block(const char *text, gpointer data) {
	CrimsonRoom *invite = data;

	close_invite(invite->id);
	change_person(main_window->session, invite->id, invite->inviter, "block", NULL);
}


static void click_block_invite(GtkButton *button, Window *window) {
	g_autofree char *title = g_strdup_printf(TEXT_BLOCK_TITLE, window->shown_room->sender);
	const Question question = {.title = title, .description = TEXT_BLOCK_INVITE_DESCRIPTION, .accept = TEXT_BLOCK};

	ask_question(GTK_WIDGET(window->window), &question, accept_block, g_object_ref(window->shown_room), g_object_unref);
}


static void accept_invite_report(const char *reason, gpointer room_id) {
	close_invite(room_id);
	report_invite(main_window->session, room_id, reason);
}


static void click_report_invite(GtkButton *button, Window *window) {
	const Question question = {.title = TEXT_REPORT_INVITE_TITLE,
		.description = TEXT_REPORT_INVITE_DESCRIPTION, .accept = TEXT_REPORT, .hint = TEXT_REPORT_HINT};

	ask_question(GTK_WIDGET(window->window), &question, accept_invite_report, g_strdup(window->shown_room->id), g_free);
}


/* Whether the list has the chat to open. One that is new or in another space opens in follow_open_room, once the engine
 * lists it */
static gboolean open_once_listed(Window *window, const char *room_id) {
	g_autoptr(CrimsonRoom) room = find_room(G_LIST_MODEL(window->session->rooms), room_id);

	if (room) {
		open_page(window, &(Page){.room = room});
		return TRUE;
	}
	g_free(window->selected_room_id);
	window->selected_room_id = g_strdup(room_id);
	window->shows_invite = TRUE;
	return FALSE;
}


/* In place of the shown page, such as the one of the person whom the chat is with */
static void replace_with_chat(Window *window, const char *room_id) {
	if (!open_once_listed(window, room_id))
		reveal_room(window->session, room_id);
}


void open_listed_chat(Window *window, const char *room_id) {
	remember_page(window, NULL, 0);
	replace_with_chat(window, room_id);
}


/* A hidden chat has no place to keep, so its place comes first */
static void hold_page_still(Window *window) {
	put_chat_away(window->conversation);
	hold_still(window->content_pages, window->still_page);
}


/* In place while the list covers the pane, which then slides away itself */
static void change_page(Window *window, const Page *page, GtkStackTransitionType transition) {
	GtkStack *pages = GTK_STACK(window->content_pages);

	if ((page->room || page->request) && gtk_widget_get_mapped(window->content_pages)) {
		hold_page_still(window);
		gtk_stack_set_transition_type(pages, transition);
	}
	open_page(window, page);
	gtk_stack_set_transition_type(pages, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
}


/* The answer may take a while, so its page opens before it is there. What was open comes back when nothing is found */
static void show_waiting_page(Window *window, const char *request, const char *title, const char *subtitle) {
	remember_page(window, NULL, 0);
	change_page(window, &(Page){.request = request}, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	adw_window_title_set_title(ADW_WINDOW_TITLE(window->content_title), title);
	adw_window_title_set_subtitle(ADW_WINDOW_TITLE(window->content_title), subtitle);
	gtk_widget_set_visible(window->content_title_button, TRUE);
}


/* The address that a link leads to, such as #chat:example.org */
static char *describe_link(const char *link) {
	const char *address = strstr(link, "/#/");
	g_autofree char *name = address ? g_uri_unescape_string(address + strlen("/#/"), NULL) : NULL;

	return g_strndup(name ? name : link, strcspn(name ? name : link, "?/"));
}


void open_matrix_link(Window *window, const char *link) {
	g_autofree char *address = describe_link(link);

	if (!is_signed_in(window->session)) {
		g_set_str(&window->kept_link, link);
		return;
	}
	show_waiting_page(window, link, address, "");
	open_link(window->session, link);
}


/* The info names the space, since its chats alone would look as if the link had only led back to the list */
static void show_own_space(Window *window, const char *space_id) {
	g_autoptr(CrimsonRoom) space = find_room(G_LIST_MODEL(window->session->spaces), space_id);

	if (g_strcmp0(window->session->shown_space_id, space_id) != 0) {
		if (!window->awaited_request)
			remember_page(window, NULL, 0);
		replace_with_space(window, space_id);
	} else if (window->awaited_request) {
		leave_page(window);
	}
	if (space)
		open_chat_info(window->chat_info, get_front_window(window), space, NULL);
}


void show_found_chat(Window *window, const FoundChat *found) {
	if (g_strcmp0(found->request, window->awaited_request) != 0)
		return;
	if (found->room_id && found->is_space)
		show_own_space(window, found->room_id);
	else if (found->room_id)
		replace_with_chat(window, found->room_id);
	else if (found->room)
		open_page(window, &(Page){.room = found->room});
	else {
		leave_page(window);
		show_toast(window, found->reason);
	}
}


void show_started_chat(Window *window, const char *person, const char *room_id) {
	if (window->shown_room && g_str_equal(window->shown_room->id, person))
		replace_with_chat(window, room_id);
}


/* A chat on screen shows its new message itself, so it only sounds */
void show_notice(Window *window, const Notice *notice) {
	const Preferences *preferences = get_preferences();
	gboolean is_shown = gtk_window_is_active(GTK_WINDOW(window->window))
		&& g_strcmp0(notice->room_id, window->selected_room_id) == 0;

	if (preferences->plays_sounds && !is_desktop_quiet() && (!is_shown || preferences->plays_in_open_chat))
		play_sound(notice->is_mention && !is_shown ? preferences->mention_sound : preferences->message_sound);
	if (is_shown || !preferences->shows_notifications)
		return;
	g_autofree char *id = describe_notification_id(notice->room_id, notice->thread_id);
	g_autofree char *invite = !notice->sender[0]
		? g_strdup(notice->is_space ? TEXT_INVITED_TO_SPACE_BY_SOMEONE : TEXT_INVITED_BY_SOMEONE)
		: g_strdup_printf(notice->is_space ? TEXT_INVITED_TO_SPACE_BY : TEXT_INVITED_BY, notice->sender);
	g_autofree char *text = !preferences->shows_message_text ? g_strdup(TEXT_NEW_MESSAGE)
		: notice->sender[0] ? g_strdup_printf("%s: %s", notice->sender, notice->body) : g_strdup(notice->body);
	DesktopNotice shown = {
		.id = id,
		.group = notice->room_id,
		.title = notice->title,
		.body = notice->is_invite ? invite : text,
		.target = notice->room_id,
		.open_action = "app.open-chat",
	};
	if (!notice->is_invite) {
		shown.buttons[0] = (NoticeButton){TEXT_MARK_READ, "app.mark-chat-read"};
	}
	if (notice->can_reply) {
		shown.reply = TEXT_REPLY;
		shown.reply_action = "app.reply-in-chat";
		shown.reply_target = g_variant_new("(sss)", notice->room_id, notice->thread_id, notice->event_id);
	}
	send_desktop_notice(&shown);
}


void send_notice_reply(Window *window, const char *room_id, const char *thread_id, const char *event_id, const char *text) {
	withdraw_thread_notice(room_id, thread_id);
	answer_message(window->session, room_id, thread_id, event_id, text);
}


void show_blocked_message(const char *room_id, const char *reason) {
	g_autofree char *id = g_strdup_printf("blocked:%s", room_id);
	g_autofree char *body = g_strdup_printf(TEXT_WORDS_WAIT, reason);

	send_desktop_notice(&(DesktopNotice){
		.id = id,
		.group = room_id,
		.title = TEXT_MESSAGE_NOT_SENT,
		.body = body,
		.target = room_id,
		.open_action = "app.open-chat",
	});
}


void show_notification_rules(Window *window) {
	update_notification_settings(window->settings);
	update_chat_notifications(window->chat_info);
}


void show_chat_access(Window *window) {
	update_chat_access(window->chat_info);
}


void mark_chat_read(Window *window, const char *room_id) {
	withdraw_notices(room_id);
	mark_room_read(window->session, room_id);
}


void show_membership_failure(Window *window, const char *room_id, const char *reason) {
	if (window->shows_invite && g_strcmp0(room_id, window->selected_room_id) == 0)
		set_invite_waiting(window, FALSE);
	show_toast(window, reason);
}


/* The card sits on a page of its own, which centres it */
static GtkWidget *create_card_page(RoomCard *card) {
	const int WIDTH = 480;
	GtkWidget *page = gtk_scrolled_window_new();
	GtkWidget *clamp = adw_clamp_new();

	create_room_card(card, FALSE);
	gtk_widget_set_valign(card->box, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(clamp, "card-page");
	adw_clamp_set_maximum_size(ADW_CLAMP(clamp), WIDTH);
	adw_clamp_set_child(ADW_CLAMP(clamp), card->box);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(page), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(page), clamp);
	/* A page full of text keeps the plain wall, which is easy to read on */
	gtk_widget_add_css_class(page, "plain-wall");
	gtk_widget_add_css_class(page, "grain-wall");
	return page;
}


static void open_over(CrimsonRoom *room, CrimsonRoom *space, double space_scroll, gpointer data) {
	Window *window = data;

	remember_page(window, space, space_scroll);
	change_page(window, &(Page){.room = room}, GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT);
}


static void open_previewed(CrimsonRoom *room, gpointer data) {
	open_over(room, NULL, 0, data);
}


/* A space that the user left since has no list to go back to */
static void return_list(Window *window, const char *list_id) {
	Session *session = window->session;
	g_autoptr(CrimsonRoom) space = list_id ? find_room(G_LIST_MODEL(session->spaces), list_id) : NULL;
	gboolean is_there = !list_id || g_str_equal(list_id, LOW_PRIORITY_LIST) || space;

	if (is_there && g_strcmp0(list_id, session->shown_space_id) != 0)
		show_list(window, list_id);
}


/* The room may have changed since, such as when the user joined it. A search beside the page goes on where the user was
 * in it */
static void return_to_page(Window *window, GPtrArray *pages) {
	Session *session = window->session;
	Page *page = g_ptr_array_steal_index(pages, pages->len - 1);
	g_autoptr(CrimsonRoom) room = page->room ? find_room(G_LIST_MODEL(session->rooms), page->room->id) : NULL;
	g_autoptr(CrimsonRoom) joined_space = page->room ? find_room(G_LIST_MODEL(session->spaces), page->room->id) : NULL;

	if (room)
		g_set_object(&page->room, room);
	page->is_preview = page->is_preview && !is_own_chat(page->room);
	if (joined_space) {
		replace_with_space(window, joined_space->id);
	} else {
		return_list(window, page->list_id);
		change_page(window, page, GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
	}
	if (page->space)
		return_to_more_rooms(window->chat_info, get_front_window(window), page->space, page->space_scroll);
	if (page->was_in_list && is_search_open(window) && !crimson_panes_get_collapsed(CRIMSON_PANES(window->panes)))
		focus_listed_chat(window->chat_list);
	free_page(page);
}


/* The keyboard would go to the first button of the window */
static void return_to_list(Window *window) {
	show_open_room(window, NULL);
	focus_listed_chat(window->chat_list);
}


static void leave_page(Window *window) {
	if (window->earlier_pages->len > 0)
		return_to_page(window, window->earlier_pages);
	else
		return_to_list(window);
}


static void slide_to_page(Window *window, const char *page, GtkStackTransitionType slide) {
	GtkStack *pages = GTK_STACK(window->content_pages);

	show_chat_header(window, window->shown_room);
	show_back_button(window);
	gtk_stack_set_transition_type(pages, slide);
	gtk_stack_set_visible_child_name(pages, page);
	gtk_stack_set_transition_type(pages, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
}


static void click_preview(GtkButton *button, Window *window) {
	hold_page_still(window);
	open_preview(window->session, window->shown_room);
	show_new_conversation(window->conversation);
	slide_to_page(window, "chat", GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT);
}


void close_preview(Window *window) {
	hold_page_still(window);
	close_open_viewer();
	open_room(window->session, NULL, NULL);
	slide_to_page(window, "invite", GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
}


/* Buttons of one width beside each other, and below each other where a language has long words */
static GtkWidget *create_answers(GtkWidget **buttons, int count) {
	GtkWidget *answers = adw_wrap_box_new();
	g_autoptr(GtkSizeGroup) widths = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);

	adw_wrap_box_set_align(ADW_WRAP_BOX(answers), 0.5);
	adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(answers), SPACING_NORMAL);
	adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(answers), SPACING_NORMAL);
	for (int index = 0; index < count; index++) {
		gtk_size_group_add_widget(widths, buttons[index]);
		adw_wrap_box_append(ADW_WRAP_BOX(answers), buttons[index]);
	}
	return answers;
}


/* What to do about an invite that nobody wants, apart from the answers to one */
static GtkWidget *create_invite_safety(Window *window) {
	GtkWidget *block = window->block_button = gtk_button_new_with_label(TEXT_BLOCK);
	GtkWidget *report = gtk_button_new_with_label(TEXT_REPORT);

	gtk_widget_add_css_class(block, "flat");
	gtk_widget_add_css_class(report, "flat");
	g_signal_connect(block, "clicked", G_CALLBACK(click_block_invite), window);
	g_signal_connect(report, "clicked", G_CALLBACK(click_report_invite), window);
	return create_answers((GtkWidget *[]){block, report}, 2);
}


static GtkWidget *create_invite_page(Window *window) {
	GtkWidget *join = gtk_button_new_with_label(TEXT_JOIN);
	GtkWidget *decline = gtk_button_new_with_label(TEXT_DECLINE);
	GtkWidget *preview = gtk_button_new_with_label(TEXT_PREVIEW);
	GtkWidget *page = create_card_page(&window->invite);

	window->invite_scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page));
	window->join_button = join;
	window->decline_button = decline;
	window->preview_button = preview;
	window->invite_buttons = create_answers((GtkWidget *[]){decline, preview, join}, 3);
	gtk_widget_add_css_class(join, "pill");
	gtk_widget_add_css_class(join, "suggested-action");
	gtk_widget_add_css_class(decline, "pill");
	gtk_widget_add_css_class(preview, "pill");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(join), "win.join-chat");
	g_signal_connect(preview, "clicked", G_CALLBACK(click_preview), window);
	g_signal_connect(decline, "clicked", G_CALLBACK(click_decline), window);
	GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_NORMAL);
	gtk_widget_set_halign(actions, GTK_ALIGN_CENTER);
	window->invite_safety = create_invite_safety(window);
	gtk_box_append(GTK_BOX(window->invite.box), actions);
	gtk_box_append(GTK_BOX(actions), window->invite_buttons);
	gtk_box_append(GTK_BOX(actions), window->invite_safety);
	/* The waiting sign keeps its room while hidden, so the page never moves when it shows */
	GtkWidget *spinner_space = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	window->invite_spinner = create_loading_spinner();
	gtk_widget_set_halign(window->invite_spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_visible(window->invite_spinner, FALSE);
	gtk_widget_set_size_request(spinner_space, -1, INVITE_SPINNER_HEIGHT);
	gtk_box_append(GTK_BOX(spinner_space), window->invite_spinner);
	gtk_box_append(GTK_BOX(actions), spinner_space);
	gtk_box_append(GTK_BOX(window->invite.box), create_space_preview(window->session, open_previewed, window));
	return page;
}


/* A room to join shows over the chat that was open, in place of any other such room and what led to it */
static void look_at(Window *window, CrimsonRoom *room) {
	GPtrArray *pages = window->earlier_pages;

	if (!is_visiting(window))
		remember_page(window, NULL, 0);
	while (pages->len > 0 && !is_own_chat(((Page *)g_ptr_array_index(pages, pages->len - 1))->room))
		g_ptr_array_set_size(pages, (int)pages->len - 1);
	if (pages->len > 0) {
		Page *chat = g_ptr_array_index(pages, pages->len - 1);
		g_clear_object(&chat->space);
		chat->was_in_list = TRUE;
	}
	open_page(window, &(Page){.room = room});
}


static void follow_open_section(gpointer data) {
	Window *window = data;

	show_chat_list_state(window);
}


static void choose_chat(CrimsonRoom *room, gpointer data) {
	Window *window = data;

	if (is_unused(room)) {
		show_waiting_page(window, SAVED_MESSAGES_REQUEST, room->name, TEXT_ONLY_YOU);
		select_listed_chat(window->chat_list, room->id);
		open_saved_messages(window->session);
		return;
	}
	if (is_own_chat(room) && room->is_space)
		choose_rail_space(room->id, window);
	else if (is_own_chat(room))
		show_open_room(window, room);
	else
		look_at(window, room);
	if (room->found_event[0])
		go_to_message(window->conversation, room->found_event, room->found_thread);
}


static void slide_chat_pane(Window *window, const char *thread_id, GtkStackTransitionType slide) {
	hold_page_still(window);
	open_room(window->session, window->selected_room_id, thread_id);
	show_new_conversation(window->conversation);
	slide_to_page(window, "chat", slide);
}


static void open_thread_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (window->selected_room_id)
		slide_chat_pane(window, g_variant_get_string(parameter, NULL), GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT);
}


static void show_edits_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (window->session->open_room_id)
		present_edits(GTK_WIDGET(window->window), window->session, get_conversation_media(window->conversation),
			g_variant_get_string(parameter, NULL));
}


static void return_to_tab(Window *window) {
	return_to_page(window, window->earlier_tabs);
	if (!window->shown_room)
		focus_listed_chat(window->chat_list);
}


static void slide_list(Window *window, GtkStackTransitionType slide) {
	hold_still(window->chat_pages, window->still_list);
	window->list_slide = slide;
}


/* The space they were opened from may be gone */
static void leave_low_priority(Window *window) {
	close_search(window);
	slide_list(window, GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
	if (window->earlier_tabs->len > 0)
		return_to_tab(window);
	else
		choose_space(NULL, window);
}


static void leave_low_priority_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	leave_low_priority(data);
}


static void low_priority_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (!get_preferences()->shows_low_priority_row && !shows_low_priority(window->session))
		slide_list(window, GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT);
	choose_rail_space(LOW_PRIORITY_LIST, window);
}


/* Dialogs open one at a time, and nothing moves behind one, so the shortcuts wait while one is open */
static gboolean has_open_dialog(Window *window) {
	return adw_application_window_get_visible_dialog(window->window) != NULL;
}


/* Whether something was open to leave. A thread goes back to its chat, a preview to its Join page, any other page to the
 * one before it or the list, and the low priority chats to the list before them */
static gboolean leave_shown(Window *window) {
	CrimsonPanes *panes = CRIMSON_PANES(window->panes);

	if (has_open_dialog(window) || end_selection(window->conversation))
		return TRUE;
	if (window->session->open_thread_id)
		slide_chat_pane(window, NULL, GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
	else if (window->session->previewed_room)
		close_preview(window);
	else if (window->earlier_pages->len > 0 || is_visiting(window)
		|| (crimson_panes_get_collapsed(panes) && crimson_panes_get_show_content(panes)))
		leave_page(window);
	else if (close_chat_section(window->chat_list))
		return TRUE;
	else if (is_search_open(window))
		close_search(window);
	else if (has_low_priority_page(window))
		leave_low_priority(window);
	else
		return FALSE;
	return TRUE;
}


static void leave_shown_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	leave_shown(data);
}


/* Then to the list picked before this one */
static void go_back(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (!leave_shown(window) && window->earlier_tabs->len > 0)
		return_to_tab(window);
}


static void answer_sign_out(AdwAlertDialog *dialog, const char *response, Window *window) {
	if (g_str_equal(response, "show-key"))
		request_recovery_key(window->session);
	if (!g_str_equal(response, "sign-out"))
		return;
	show_open_room(window, NULL);
	sign_out(window->session);
}


/* Asks before signing out, and warns when the older messages could not be opened again */
static void sign_out_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	const Session *session = window->session;
	AdwDialog *dialog = adw_alert_dialog_new(TEXT_SIGN_OUT_TITLE,
		session->sign_out_loses_history ? TEXT_SIGN_OUT_LOSES_HISTORY : TEXT_SIGN_OUT_KEEPS_HISTORY);

	adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "cancel", TEXT_CANCEL);
	/* Only a device that has the keys can show or make the one that opens them */
	if (session->is_unlocked)
		adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "show-key", TEXT_SHOW_KEY);
	adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "sign-out", TEXT_SIGN_OUT);
	adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "sign-out", ADW_RESPONSE_DESTRUCTIVE);
	adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "cancel");
	adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
	/* Over the window that asked, which may be Settings */
	GtkWindow *parent = gtk_application_get_active_window(gtk_window_get_application(GTK_WINDOW(window->window)));

	g_signal_connect(dialog, "response", G_CALLBACK(answer_sign_out), window);
	adw_dialog_present(dialog, parent ? GTK_WIDGET(parent) : GTK_WIDGET(window->window));
}


static void leave_account(Window *window) {
	close_dialogs(window->window, FALSE);
	close_search(window);
	show_open_room(window, NULL);
	g_ptr_array_set_size(window->earlier_tabs, 0);
	close_verification(window->verification);
	forget_account(window->conversation);
	clear_avatars();
}


void show_session(Window *window) {
	Session *session = window->session;
	const char *page = "chats";

	if (session->state == SESSION_STARTING)
		page = "starting";
	else if (!is_signed_in(session))
		page = "sign-in";
	gboolean is_new_page = g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(window->pages)), page) != 0;
	update_sign_in_page(window->sign_in);
	if (is_new_page && session->state == SESSION_SIGNED_OUT)
		leave_account(window);
	if (is_new_page && !is_signed_in(session))
		withdraw_desktop_notices(NULL);
	g_autoptr(CrimsonRoom) open = find_room(G_LIST_MODEL(window->session->rooms), window->selected_room_id);
	if (open && !window->shows_invite)
		show_chat_header(window, open);
	show_typing(window->conversation);
	gtk_stack_set_visible_child_name(GTK_STACK(window->pages), page);
	if (is_new_page && g_str_equal(page, "sign-in"))
		enter_sign_in_page(window->sign_in);
	show_chat_list_state(window);
	show_suspension(window);
	if (window->kept_link && is_signed_in(session)) {
		g_autofree char *link = g_steal_pointer(&window->kept_link);
		open_matrix_link(window, link);
	}
	if (window->was_offline && session->state == SESSION_ONLINE) {
		load_failed_media(window->conversation);
		load_failed_media_of_info(window->chat_info);
		load_failed_avatars();
		load_lost_dictionaries();
	}
	window->was_offline = session->state != SESSION_ONLINE;
}


void show_media_of_chat(Window *window, const char *request, GBytes *bytes) {
	receive_avatar(request, bytes);
	show_loaded_media(window->conversation, request, bytes);
	show_media_of_info(window->chat_info, request, bytes);
}


void show_link_of_chat(Window *window, const char *link) {
	show_loaded_link(window->conversation, link);
}


void show_draft_of_chat(Window *window, const Draft *draft) {
	show_draft(window->conversation, draft);
}


void wait_for_window_tray(Window *window, guint seconds) {
	wait_for_tray(window->tray, seconds);
}


void show_history_in_chat(Window *window) {
	show_history(window->conversation);
}


void expect_new_messages_in_chat(Window *window, guint count) {
	expect_new_messages(window->conversation, count);
}


void show_part_in_chat(Window *window, gboolean is_missing) {
	show_part_of_chat(window->conversation, is_missing);
}


void show_day_in_chat(Window *window, const char *event_id) {
	show_found_day(window->conversation, event_id);
}


void let_sent_file_of_chat_go(Window *window, gint64 number, gboolean is_done) {
	let_sent_file_go(get_attachments_of(window->conversation), number, is_done);
}


gboolean has_sent_files_left(Window *window) {
	return has_sent_files(get_attachments_of(window->conversation));
}


void return_words_to_chat(Window *window, const Draft *returned) {
	return_words(window->conversation, returned);
}


void show_upload_in_chat(Window *window, CrimsonMessage *message) {
	show_upload(window->conversation, message);
}


void show_readers_in_chat(Window *window, gboolean is_first) {
	show_readers(window->conversation, is_first);
}


void show_rights_in_chat(Window *window) {
	show_rights(window->conversation);
	show_voice_entry(window);
}


/* On top of whatever covers the window */
static void add_toast(Window *window, AdwToast *toast) {
	AdwDialog *dialog = adw_application_window_get_visible_dialog(window->window);

	if (show_viewer_toast(toast))
		return;
	if (!dialog || !show_dialog_toast(dialog, toast))
		adw_toast_overlay_add_toast(window->toasts, toast);
}


void show_toast(Window *window, const char *text) {
	add_toast(window, create_message_toast(text));
}


void show_sent_toast(Window *window, const char *text, const char *room_id) {
	if (g_strcmp0(room_id, window->session->open_room_id) == 0)
		show_toast(window, text);
	else
		add_toast(window, create_link_toast(text, "app.open-chat", g_variant_new_string(room_id)));
}


void show_recovery_result(Window *window, const char *reason) {
	if (!show_recovery_answer(window->recovery, reason))
		show_toast(window, reason ? reason : TEXT_HISTORY_UNLOCKED);
}


/* A dialog asked for from the settings window opens on top of it */
static GtkWidget *get_front_window(Window *window) {
	GtkWindow *front = gtk_application_get_active_window(gtk_window_get_application(GTK_WINDOW(window->window)));

	return GTK_WIDGET(front ? front : GTK_WINDOW(window->window));
}


static void answer_recovery_key(AdwAlertDialog *dialog, const char *response, Window *window) {
	if (g_str_equal(response, "copy")) {
		gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(window->window)),
			g_object_get_data(G_OBJECT(dialog), "key"));
		show_toast(window, TEXT_RECOVERY_KEY_COPIED);
	} else if (g_str_equal(response, "make")) {
		show_toast(window, TEXT_START_OVER_WORKING);
		make_recovery_key(window->session);
	}
}


void show_recovery_key(Window *window, const char *key) {
	AdwDialog *dialog = adw_alert_dialog_new(TEXT_RECOVERY_KEY_TITLE, key[0] ? TEXT_RECOVERY_KEY_DESCRIPTION
		: TEXT_NO_RECOVERY_KEY);

	close_unlock_guide(window->recovery);
	adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", TEXT_CLOSE);
	if (key[0]) {
		GtkWidget *label = gtk_label_new(key);
		gtk_label_set_wrap(GTK_LABEL(label), TRUE);
		gtk_widget_add_css_class(label, "recovery-key");
		adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), label);
		adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "copy", TEXT_COPY_KEY);
		adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "copy", ADW_RESPONSE_SUGGESTED);
		adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "copy");
		g_object_set_data_full(G_OBJECT(dialog), "key", g_strdup(key), g_free);
	} else {
		adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "make", TEXT_MAKE_RECOVERY_KEY);
	}
	g_signal_connect(dialog, "response", G_CALLBACK(answer_recovery_key), window);
	adw_dialog_present(dialog, get_front_window(window));
}


void show_sign_in_failure(Window *window, const char *reason) {
	show_sign_in_problem(window->sign_in, reason);
}


static char *describe_loss(const LostChat *lost) {
	const char *const TEXTS[] = {
		[LOST_CHAT] = TEXT_REMOVED_BY,
		[LOST_INVITE] = TEXT_INVITE_TAKEN_BACK_BY,
		[LOST_REQUEST] = TEXT_REQUEST_DECLINED_BY,
	};

	return g_strdup_printf(lost->is_banned ? TEXT_BANNED_BY : TEXTS[lost->kind], lost->by, lost->name);
}


/* A reason may be long, so the user closes it when they are done */
static void ask_to_close_loss(Window *window, const char *title, const char *reason) {
	AdwDialog *dialog = adw_alert_dialog_new(title, reason);

	adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", TEXT_CLOSE);
	adw_dialog_present(dialog, GTK_WIDGET(window->window));
}


static void notify_loss(const LostChat *lost, const char *title, const char *reason) {
	const Preferences *preferences = get_preferences();

	if (!preferences->shows_notifications)
		return;
	g_autofree char *id = describe_notification_id(lost->room_id, "");

	send_desktop_notice(&(DesktopNotice){
		.id = id,
		.group = lost->room_id,
		.title = title,
		.body = reason && preferences->shows_message_text ? reason : "",
		.open_action = "app.show",
	});
}


/* Tells of it where the user looks: over the chat that closed, in the window, or on the desktop. An invite that is gone
 * never reaches the desktop, where strangers could write to the user over and over that way */
void close_lost_chat(Window *window, const LostChat *lost) {
	gboolean is_active = gtk_window_is_active(GTK_WINDOW(window->window));
	gboolean is_open = g_strcmp0(lost->room_id, window->selected_room_id) == 0;
	g_autofree char *reason = lost->reason[0] ? g_strdup_printf(TEXT_REMOVAL_REASON, lost->reason) : NULL;
	g_autofree char *title = lost->by[0] ? describe_loss(lost) : g_strdup_printf(TEXT_CHAT_LOST, lost->name);
	g_autofree char *notice = reason ? g_strdup_printf("%s\n%s", title, reason) : g_strdup(title);

	withdraw_notices(lost->room_id);
	close_info_of(window->chat_info, lost->room_id);
	forget_pages_of(window, lost->room_id);
	if (lost->kind == LOST_CHAT)
		strand_long_editors(lost->room_id);
	if (is_open)
		leave_page(window);
	if (!lost->by[0]) {
		if (is_open && lost->kind == LOST_CHAT)
			show_toast(window, notice);
		return;
	}
	if (is_open)
		ask_to_close_loss(window, title, reason);
	else if (is_active)
		show_toast(window, notice);
	if (!is_active && lost->kind != LOST_INVITE)
		notify_loss(lost, title, reason);
}


static void copy_own_link(Window *window) {
	ask_for_link(window->session, window->session->user_id, NULL);
}


static void copy_link_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	const char *id = NULL;
	g_autofree const char **via = NULL;

	g_variant_get(parameter, "(&s^a&s)", &id, &via);
	ask_for_link(window->session, id, via);
}


static void copy_own_link_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	copy_own_link(data);
}


/* The pane beside the list always belongs to the picked space, so picking one closes a chat from elsewhere */
static void choose_space(const char *space_id, gpointer data) {
	Window *window = data;

	g_ptr_array_set_size(window->earlier_pages, 0);
	replace_with_space(window, space_id);
}


/* The space picked before a search keeps its open chat */
static void choose_rail_space(const char *space_id, gpointer data) {
	Window *window = data;

	if (g_strcmp0(space_id, window->session->shown_space_id) == 0)
		close_search(window);
	else
		choose_space(space_id, window);
}


static void move_rail_space(const char *space_id, const char *const *order, gpointer data) {
	move_space(((Window *)data)->session, space_id, order);
}


/* A new space opens in the rail, and a new group in its space, where each shows once the engine lists it */
void show_created_room(Window *window, const char *room_id, const char *space_id, gboolean is_space,
	const char *reason) {
	show_new_room_answer(window->new_room, reason);
	if (!room_id)
		return;
	if (!is_space && !space_id) {
		close_search(window);
		open_listed_chat(window, room_id);
		return;
	}
	/* The engine places a new group in its space only once the space lists it */
	choose_space(is_space ? room_id : space_id, window);
	if (!is_space)
		open_once_listed(window, room_id);
}


static void chat_info_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (window->shown_room && !window->shows_invite)
		open_chat_info(window->chat_info, get_front_window(window), window->shown_room, NULL);
}


static void show_toast_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	show_toast(data, g_variant_get_string(parameter, NULL));
}


/* Asked from the viewer over the chat, where the info may still be open under it */
static void show_pictures_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (window->shown_room)
		open_chat_info(window->chat_info, GTK_WIDGET(window->window), window->shown_room, "files");
}


static void go_to_message_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	const char *event_id, *thread_id;

	g_variant_get(parameter, "(&s&s)", &event_id, &thread_id);
	close_chat_info(window->chat_info, NULL);
	go_to_message(window->conversation, event_id, thread_id);
}


static GMenuItem *create_chat_menu_item(const char *label, const char *action, const char *room_id) {
	GMenuItem *item = g_menu_item_new(label, NULL);

	g_menu_item_set_action_and_target_value(item, action, g_variant_new_string(room_id));
	return item;
}


static void change_chat_mode(GSimpleAction *action, GVariant *mode, gpointer data) {
	Window *window = data;

	set_notification_mode(window->session, g_object_get_data(G_OBJECT(action), "room"),
		(NotificationMode)g_variant_get_int32(mode));
}


/* The mode is a state of the menu's own, so the menu marks the one in use */
static void add_notification_mode_action(Window *window, GtkWidget *menu, CrimsonRoom *room) {
	g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
	g_autoptr(GSimpleAction) action = g_simple_action_new_stateful("mode", G_VARIANT_TYPE_INT32,
		g_variant_new_int32(get_notification_mode(window->session, room->id)));

	g_object_set_data_full(G_OBJECT(action), "room", g_strdup(room->id), g_free);
	g_signal_connect(action, "change-state", G_CALLBACK(change_chat_mode), window);
	g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(action));
	gtk_widget_insert_action_group(menu, "notifications", G_ACTION_GROUP(group));
}


static void show_space_menu(CrimsonRoom *space, GtkWidget *widget, double x, double y, gpointer data) {
	g_autoptr(GMenu) menu = g_menu_new();
	g_autoptr(GMenuItem) info = create_chat_menu_item(get_info_title(space), "win.show-info", space->id);
	g_autoptr(GMenuItem) room = create_chat_menu_item(TEXT_NEW_ROOM, "win.new-room", space->id);
	g_autoptr(GMenuItem) invite = create_chat_menu_item(TEXT_INVITE_PEOPLE, "win.invite-to-space", space->id);
	g_autoptr(GMenuItem) leave = create_chat_menu_item(TEXT_LEAVE_SPACE, "win.leave-chat", space->id);

	g_menu_append_item(menu, info);
	if (space->can_add_rooms)
		g_menu_append_item(menu, room);
	if (space->can_invite)
		g_menu_append_item(menu, invite);
	g_menu_append_item(menu, leave);
	open_popover_at(create_menu_popover(menu), widget, x, y);
}


static GMenu *create_making_section(void) {
	GMenu *making = g_menu_new();

	g_menu_append(making, TEXT_FIND_CHATS, "win.search");
	g_menu_append(making, TEXT_NEW_ROOM, "win.new-room::");
	g_menu_append(making, TEXT_NEW_SPACE, "win.new-space");
	g_menu_append(making, TEXT_COPY_LINK_TO_ME, "win.copy-own-link");
	return making;
}


/* Beside the chats, the menu is the one of the space that lists them, or has the ways to new chats when none does */
static void show_list_menu(GtkWidget *widget, double x, double y, gpointer data) {
	Window *window = data;
	g_autoptr(CrimsonRoom) space = find_shown_space(window->session);
	g_autoptr(GMenu) making = create_making_section();

	if (is_search_open(window) || shows_low_priority(window->session))
		return;
	if (space)
		show_space_menu(space, widget, x, y, window);
	else
		open_popover_at(create_menu_popover(making), widget, x, y);
}


/* A chat the user is in offers its info, Mark as Read or Unread, a pin that keeps it on top, which of its messages notify, and Leave */
static void show_chat_menu(CrimsonRoom *room, GtkWidget *widget, double x, double y, gpointer data) {
	Window *window = data;
	g_autoptr(GMenu) menu = g_menu_new();
	g_autoptr(GMenu) leaving = g_menu_new();
	GtkWidget *popover;

	if (!room) {
		show_list_menu(widget, x, y, window);
		return;
	}
	if (room->is_invite || room->is_asked || room->is_public || room->is_person || is_unused(room))
		return;
	if (room->is_space) {
		show_space_menu(room, widget, x, y, data);
		return;
	}
	gboolean is_unread = room->unread > 0 || room->mentions > 0 || room->is_marked_unread;
	g_autoptr(GMenuItem) info = create_chat_menu_item(get_info_title(room), "win.show-info", room->id);
	g_autoptr(GMenuItem) read = create_chat_menu_item(is_unread ? TEXT_MARK_READ : TEXT_MARK_UNREAD,
		is_unread ? "win.mark-chat-read" : "win.mark-chat-unread", room->id);
	g_autoptr(GMenuItem) favourite = create_chat_menu_item(room->is_favourite ? TEXT_UNPIN_CHAT : TEXT_PIN_CHAT,
		room->is_favourite ? "win.unpin-chat" : "win.pin-chat", room->id);
	g_menu_append_item(menu, info);
	g_menu_append_item(menu, read);
	/* The mark for the top and the one for low priority replace each other */
	if (!room->is_low_priority)
		g_menu_append_item(menu, favourite);
	g_autoptr(GMenuItem) priority = create_chat_menu_item(room->is_low_priority ? TEXT_RAISE_CHAT : TEXT_LOWER_CHAT,
		room->is_low_priority ? "win.raise-chat" : "win.lower-chat", room->id);
	g_menu_append_item(menu, priority);
	g_autoptr(GMenu) modes = g_menu_new();
	for (int mode = NOTIFY_USUAL; mode <= NOTIFY_OFF; mode++) {
		g_autoptr(GMenuItem) item = g_menu_item_new(describe_notification_mode((NotificationMode)mode), NULL);
		g_menu_item_set_action_and_target(item, "notifications.mode", "i", mode);
		g_menu_append_item(modes, item);
	}
	g_menu_append_submenu(menu, TEXT_NOTIFICATIONS, G_MENU_MODEL(modes));
	g_autoptr(GMenuItem) leave = create_chat_menu_item(is_group(room) ? TEXT_LEAVE_ROOM : TEXT_LEAVE_CHAT,
		"win.leave-chat", room->id);
	g_menu_append_item(leaving, leave);
	g_menu_append_section(menu, NULL, G_MENU_MODEL(leaving));
	popover = create_menu_popover(menu);
	add_notification_mode_action(window, popover, room);
	open_popover_at(popover, widget, x, y);
}


static void mark_chat_read_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	mark_chat_read(window, g_variant_get_string(parameter, NULL));
}


static void mark_chat_unread_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	mark_room_unread(((Window *)data)->session, g_variant_get_string(parameter, NULL));
}


static void pin_chat_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	set_favourite(((Window *)data)->session, g_variant_get_string(parameter, NULL),
		g_str_equal(g_action_get_name(G_ACTION(action)), "pin-chat"));
}


static void lower_chat_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	set_low_priority(((Window *)data)->session, g_variant_get_string(parameter, NULL),
		g_str_equal(g_action_get_name(G_ACTION(action)), "lower-chat"));
}


static void forward_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	g_autofree const char **event_ids = g_variant_get_strv(parameter, NULL);

	ask_where_to_forward(GTK_WIDGET(window->window), window->session, event_ids);
}


static void end_selection_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	end_selection(((Window *)data)->conversation);
}


void show_verification(Window *window) {
	show_verification_step(window->verification, get_front_window(window));
}


void copy_message_link(Window *window, const char *link, const char *message) {
	gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(window->window)), link);
	show_toast(window, message);
}


static void show_browser_failure(gpointer window) {
	show_toast(window, TEXT_BROWSER_FAILED);
}


void open_web_page(Window *window, const char *address) {
	open_in_browser(address, show_browser_failure, window);
	follow_opened_page(window->recovery, address);
}


static void finish_link_question(AdwAlertDialog *dialog, const char *response, gpointer data) {
	if (g_str_equal(response, "open"))
		open_web_page(data, g_object_get_data(G_OBJECT(dialog), "address"));
}


/* The text of a link may name another page than it opens, so the user sees the whole address first */
static void ask_to_open_link(Window *window, const char *link) {
	AdwDialog *dialog = adw_alert_dialog_new(TEXT_OPEN_LINK_TITLE, NULL);
	GtkWidget *address = gtk_label_new(link);

	gtk_label_set_wrap(GTK_LABEL(address), TRUE);
	gtk_label_set_wrap_mode(GTK_LABEL(address), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_justify(GTK_LABEL(address), GTK_JUSTIFY_CENTER);
	adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), address);
	g_object_set_data_full(G_OBJECT(dialog), "address", g_strdup(link), g_free);
	adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", TEXT_CANCEL, "open", TEXT_OPEN_LINK, NULL);
	adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "open", ADW_RESPONSE_SUGGESTED);
	adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "open");
	g_signal_connect(dialog, "response", G_CALLBACK(finish_link_question), window);
	adw_dialog_present(dialog, GTK_WIDGET(window->window));
}


/* What the page offers belongs to the chat behind it, so it closes with that */
static void show_person_over_chat(Window *window, CrimsonRoom *person) {
	keep_over_chat(open_person(GTK_WIDGET(window->window), window->session,
		window->selected_room_id ? window->selected_room_id : "", person));
}


/* A link to a person or a chat opens them here, in place of the dialog that holds the link */
static void open_link_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	const char *link = g_variant_get_string(parameter, NULL);
	g_autofree char *person_id = read_person_link(link);
	gboolean is_matrix_link = g_str_has_prefix(link, "https://matrix.to/") || g_str_has_prefix(link, "matrix:");
	AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window->window));

	if (is_matrix_link && dialog)
		adw_dialog_close(dialog);
	if (person_id) {
		g_autoptr(CrimsonRoom) person = crimson_person_new(person_id, person_id, "");
		show_person_over_chat(window, person);
	} else if (is_matrix_link)
		open_matrix_link(data, link);
	else
		ask_to_open_link(data, link);
}


static void open_space_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	show_own_space(window, g_variant_get_string(parameter, NULL));
}


static void show_person_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	const char *id, *name, *avatar;

	g_variant_get(parameter, "(&s&s&s)", &id, &name, &avatar);
	g_autoptr(CrimsonRoom) person = crimson_person_new(id, name, avatar);
	show_person_over_chat(window, person);
}


static void message_person_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	const char *id, *name, *avatar;

	g_variant_get(parameter, "(&s&s&s)", &id, &name, &avatar);
	g_autoptr(CrimsonRoom) person = crimson_person_new(id, name, avatar);
	/* The person shows until the server has made the chat */
	open_over(person, NULL, 0, window);
	set_invite_waiting(window, TRUE);
	start_chat(window->session, id);
}


static void send_report(const char *reason, gpointer data) {
	const char *room_id, *event_id;

	g_variant_get(data, "(&s&s)", &room_id, &event_id);
	report_message(main_window->session, room_id, event_id, reason);
}


static void report_message_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	const Question question = {.title = TEXT_REPORT_MESSAGE_TITLE, .description = TEXT_REPORT_DESCRIPTION,
		.accept = TEXT_REPORT, .hint = TEXT_REPORT_HINT};

	ask_question(GTK_WIDGET(window->window), &question, send_report,
		g_variant_ref_sink(g_variant_new("(ss)", window->session->open_room_id, g_variant_get_string(parameter, NULL))),
		(GDestroyNotify)g_variant_unref);
}


static void refresh_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	show_chat_list_state(data);
	follow_seen_sign(data);
}


/* The space or the chat in the list with the ID, which the caller owns, or NULL */
static CrimsonRoom *find_listed(Window *window, const char *id) {
	CrimsonRoom *space = find_room(G_LIST_MODEL(window->session->spaces), id);

	return space ? space : find_room(G_LIST_MODEL(window->session->rooms), id);
}


/* The space or chat with the ID, or the picked space for an empty ID */
static CrimsonRoom *find_named(Window *window, GVariant *id) {
	const char *text = g_variant_get_string(id, NULL);

	return text[0] ? find_listed(window, text) : find_shown_space(window->session);
}


/* The room belongs to the space when the user may add rooms there, and to none otherwise */
static void new_room_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	g_autoptr(CrimsonRoom) named = find_named(window, parameter);
	const CrimsonRoom *space = named && named->can_add_rooms ? named : NULL;

	open_new_room_dialog(window->new_room, get_front_window(window), FALSE, space ? space->id : NULL,
		space ? space->name : NULL);
}


static void new_space_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	open_new_room_dialog(window->new_room, get_front_window(window), TRUE, NULL, NULL);
}


static void leave_chat_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	g_autoptr(CrimsonRoom) room = find_listed(window, g_variant_get_string(parameter, NULL));

	if (room)
		ask_to_leave(window->chat_info, get_front_window(window), room);
}


/* Opens the info or the invite page of the space or chat with the ID, or of the picked space for an empty ID */
static void show_info_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	g_autoptr(CrimsonRoom) room = find_named(window, parameter);
	const char *tag = g_str_equal(g_action_get_name(G_ACTION(action)), "invite-to-space") ? "invite" : NULL;

	if (room)
		open_chat_info(window->chat_info, get_front_window(window), room, tag);
}


static GtkWidget *create_space_page(Window *window) {
	GtkWidget *page = create_card_page(&window->space);
	GtkWidget *buttons = adw_wrap_box_new();
	GtkWidget *invite = window->space_invite = gtk_button_new_with_label(TEXT_INVITE_PEOPLE);
	GtkWidget *info = gtk_button_new_with_label(TEXT_SPACE_INFO);

	gtk_widget_add_css_class(page, "space-page");
	gtk_widget_add_css_class(invite, "pill");
	gtk_widget_add_css_class(invite, "suggested-action");
	gtk_actionable_set_detailed_action_name(GTK_ACTIONABLE(invite), "win.invite-to-space::");
	gtk_widget_add_css_class(info, "pill");
	gtk_actionable_set_detailed_action_name(GTK_ACTIONABLE(info), "win.show-info::");
	/* The buttons stack in a narrow pane */
	adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(buttons), SPACING_NORMAL);
	adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(buttons), SPACING_NORMAL);
	adw_wrap_box_set_align(ADW_WRAP_BOX(buttons), 0.5);
	adw_wrap_box_append(ADW_WRAP_BOX(buttons), invite);
	adw_wrap_box_append(ADW_WRAP_BOX(buttons), info);
	gtk_box_append(GTK_BOX(window->space.box), buttons);
	return page;
}


static void close_left_chat(const char *room_id, gpointer data) {
	Window *window = data;

	forget_pages_of(window, room_id);
	if (g_strcmp0(window->selected_room_id, room_id) == 0)
		leave_page(window);
	/* A space left goes away at once, and its chats show with those in none, an open one too */
	if (g_strcmp0(window->session->shown_space_id, room_id) == 0)
		show_list(window, NULL);
}


static void unlock_messages_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	open_unlock_guide(window->recovery, get_front_window(window));
}


static void settings_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	present_settings(window->settings, GTK_WIDGET(window->window));
}


static GtkWidget *create_menu_button(GMenu *menu) {
	GtkWidget *button = gtk_menu_button_new();

	gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "open-menu-symbolic");
	gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), G_MENU_MODEL(menu));
	gtk_widget_set_tooltip_text(button, TEXT_MAIN_MENU);
	/* The button keeps its own square size in the taller title bar, rather than stretching to its height */
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	return button;
}


static GMenu *create_app_section(void) {
	GMenu *app = g_menu_new();

	g_menu_append(app, TEXT_SETTINGS, "win.settings");
	g_menu_append(app, TEXT_SHORTCUTS, "win.show-shortcuts");
	g_menu_append(app, TEXT_ABOUT, "app.about");
	g_menu_append(app, TEXT_QUIT_APPLICATION, "app.quit");
	return app;
}


static GtkWidget *create_main_menu(void) {
	g_autoptr(GMenu) menu = g_menu_new();
	g_autoptr(GMenu) lists = g_menu_new();
	g_autoptr(GMenu) making = create_making_section();
	g_autoptr(GMenu) app = create_app_section();

	g_menu_append(lists, TEXT_LOW_PRIORITY_CHATS, "win.low-priority");
	g_menu_append_section(menu, NULL, G_MENU_MODEL(lists));
	g_menu_append_section(menu, NULL, G_MENU_MODEL(making));
	g_menu_append_section(menu, NULL, G_MENU_MODEL(app));
	return create_menu_button(menu);
}


/* Before sign in there is nothing to make yet, so the menu holds only the app's own items */
static GtkWidget *create_sign_in_menu(void) {
	g_autoptr(GMenu) app = create_app_section();

	return create_menu_button(app);
}


/* A space joined from its page joins the rail, and opens in place of the page */
static void follow_spaces(GListModel *spaces, guint position, guint removed, guint added, Window *window) {
	guint count = g_list_model_get_n_items(spaces);

	for (guint index = 0; index < count && window->shows_invite; index++) {
		g_autoptr(CrimsonRoom) space = g_list_model_get_item(spaces, index);
		if (g_strcmp0(space->id, window->selected_room_id) == 0)
			replace_with_space(window, space->id);
	}
	/* The picked space may have a new name */
	show_chat_list_state(window);
}


static gboolean is_found_space(gpointer item, gpointer data) {
	return CRIMSON_ROOM(item)->is_space;
}


static gboolean is_found_chat(gpointer item, gpointer data) {
	return !CRIMSON_ROOM(item)->is_space;
}


/* An open search with nothing typed yet shows the biggest public spaces and chats, to browse */
static void search(Window *window) {
	const char *text = gtk_editable_get_text(GTK_EDITABLE(window->search));
	gboolean is_open = is_search_open(window);

	set_chat_list_searching(window->chat_list, is_open);
	filter_rooms(window->session, is_open ? text : NULL);
	search_directory(window->session, is_open ? text : NULL);
	show_chat_list_state(window);
}


static void change_search(GtkSearchEntry *entry, Window *window) {
	search(window);
}


static void follow_search_title(GtkStack *stack, GParamSpec *spec, Window *window) {
	search(window);
}


static void stop_search(GtkSearchEntry *entry, Window *window) {
	gtk_editable_set_text(GTK_EDITABLE(entry), "");
}


static GtkWidget *create_no_results_page(void) {
	GtkWidget *page = adw_status_page_new();

	adw_status_page_set_icon_name(ADW_STATUS_PAGE(page), "edit-find-symbolic");
	gtk_widget_add_css_class(page, "compact");
	return page;
}


static int compare_pinned(gconstpointer first, gconstpointer second, gpointer data) {
	return ((const CrimsonRoom *)second)->is_favourite - ((const CrimsonRoom *)first)->is_favourite;
}


/* Chats that compare the same keep the order of the engine, the latest first */
static GListModel *sort_pinned_first(GListModel *rooms) {
	return G_LIST_MODEL(gtk_sort_list_model_new(g_object_ref(rooms),
		GTK_SORTER(gtk_custom_sorter_new(compare_pinned, NULL, NULL))));
}


static GtkWidget *create_back_button(const char *action) {
	GtkWidget *button = gtk_button_new_from_icon_name("go-previous-symbolic");

	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), action);
	gtk_widget_set_tooltip_text(button, TEXT_BACK);
	return button;
}


/* What the server finds or lists arrives under the chats already shown, so a waiting sign marks where they will be */
static GtkWidget *create_list_waiting_sign(Window *window) {
	GtkWidget *sign = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	window->list_waiting = sign;
	window->list_waiting_text = gtk_label_new(NULL);
	gtk_box_append(GTK_BOX(sign), adw_spinner_new());
	gtk_box_append(GTK_BOX(sign), window->list_waiting_text);
	gtk_widget_add_css_class(sign, "over-list");
	gtk_widget_set_halign(sign, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(sign, GTK_ALIGN_END);
	gtk_widget_set_margin_bottom(sign, SPACING_LARGE);
	gtk_widget_set_can_target(sign, FALSE);
	reveal_after_delay(sign, NULL, NULL);
	return sign;
}


static GtkWidget *create_invite_link(Window *window) {
	GtkWidget *link = gtk_button_new_with_label(TEXT_INVITE_FRIEND), *revealer = gtk_revealer_new();

	gtk_widget_add_css_class(link, "flat");
	gtk_widget_add_css_class(link, "quiet-link");
	gtk_widget_set_halign(link, GTK_ALIGN_START);
	gtk_widget_set_margin_top(link, SPACING_NORMAL);
	gtk_widget_set_margin_start(link, SPACING_SMALL);
	g_signal_connect_swapped(link, "clicked", G_CALLBACK(copy_own_link), window);
	gtk_revealer_set_child(GTK_REVEALER(revealer), link);
	return revealer;
}


static void click_section_close(GtkButton *button, Window *window) {
	close_chat_section(window->chat_list);
}


static GtkWidget *create_section_line(Window *window) {
	GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *title = gtk_label_new(NULL), *close = gtk_button_new_with_label(TEXT_SHOW_FEWER);

	window->section_line = line;
	window->section_title = title;
	window->section_close = close;
	gtk_label_set_xalign(GTK_LABEL(title), 0);
	gtk_label_set_wrap(GTK_LABEL(title), TRUE);
	gtk_widget_set_hexpand(title, TRUE);
	gtk_widget_add_css_class(line, "chat-section");
	gtk_widget_add_css_class(line, "over-section");
	gtk_widget_add_css_class(close, "flat");
	gtk_widget_add_css_class(close, "quiet-link");
	gtk_widget_set_valign(close, GTK_ALIGN_CENTER);
	/* The user goes on typing after a click */
	gtk_widget_set_focus_on_click(close, FALSE);
	gtk_widget_set_visible(line, FALSE);
	g_signal_connect(close, "clicked", G_CALLBACK(click_section_close), window);
	gtk_box_append(GTK_BOX(line), title);
	gtk_box_append(GTK_BOX(line), close);
	return line;
}


static void contact_admins(AdwBanner *banner, Window *window) {
	open_web_page(window, window->session->suspension_help);
}


static AdwBanner *create_suspended_banner(Window *window) {
	AdwBanner *banner = ADW_BANNER(adw_banner_new(TEXT_SUSPENDED));

	g_signal_connect(banner, "button-clicked", G_CALLBACK(contact_admins), window);
	return banner;
}


static GtkWidget *put_below(GtkWidget *const *bars, guint count, GtkWidget *content) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	gtk_widget_set_vexpand(content, TRUE);
	for (guint index = 0; index < count; index++)
		gtk_box_append(GTK_BOX(box), bars[index]);
	gtk_box_append(GTK_BOX(box), content);
	return box;
}


static GtkWidget *create_sidebar(Window *window) {
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *header = create_title_bar();
	GtkWidget *empty = adw_status_page_new();

	window->account_title = GTK_WIDGET(adw_window_title_new(TEXT_APPLICATION_NAME, ""));
	window->account_title_button = gtk_button_new();
	gtk_button_set_child(GTK_BUTTON(window->account_title_button), window->account_title);
	gtk_widget_add_css_class(window->account_title_button, "flat");
	gtk_widget_add_css_class(window->account_title_button, "chat-title");
	gtk_actionable_set_detailed_action_name(GTK_ACTIONABLE(window->account_title_button), "win.show-info::");
	window->search_title = create_search_title(window->account_title_button, TEXT_SEARCH_CHATS);
	window->search = window->search_title->search;
	g_signal_connect(window->search, "search-changed", G_CALLBACK(change_search), window);
	g_signal_connect(window->search_title->stack, "notify::visible-child-name", G_CALLBACK(follow_search_title), window);
	g_signal_connect(window->search, "stop-search", G_CALLBACK(stop_search), window);
	adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), window->search_title->stack);
	window->main_menu = create_main_menu();
	window->list_back_button = create_back_button("win.leave-low-priority");
	pack_title_button(header, GTK_PACK_START, window->main_menu);
	pack_title_button(header, GTK_PACK_START, window->list_back_button);
	pack_title_button(header, GTK_PACK_END, window->search_title->button);
	adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(header), FALSE);
	/* The bar keeps the theme's colour while the window is unfocused, which only the view's own bar shows then */
	gtk_widget_add_css_class(view, "title-bar");
	g_object_set_data(G_OBJECT(window->window), "sidebar-header", header);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
	window->space_rail = create_space_rail(G_LIST_MODEL(window->session->spaces), window->session->space_badges,
		choose_rail_space, move_rail_space, show_space_menu, window);
	g_signal_connect(window->session->spaces, "items-changed", G_CALLBACK(follow_spaces), window);

	adw_status_page_set_icon_name(ADW_STATUS_PAGE(empty), "io.github.CrimsonOrg.CrimsonChat-symbolic");
	gtk_widget_add_css_class(empty, "compact");
	window->empty_page = empty;
	window->empty_action = gtk_button_new();
	g_signal_connect(window->empty_action, "clicked", G_CALLBACK(click_empty_action), window);
	gtk_widget_add_css_class(window->empty_action, "pill");
	gtk_widget_set_halign(window->empty_action, GTK_ALIGN_CENTER);
	adw_status_page_set_child(ADW_STATUS_PAGE(empty), window->empty_action);
	follow_menu_presses(empty, show_list_menu, window);
	g_autoptr(GtkFilterListModel) spaces = gtk_filter_list_model_new(
		g_object_ref(G_LIST_MODEL(window->session->directory)), GTK_FILTER(gtk_custom_filter_new(is_found_space, NULL, NULL)));
	g_autoptr(GtkFilterListModel) public_chats = gtk_filter_list_model_new(
		g_object_ref(G_LIST_MODEL(window->session->directory)), GTK_FILTER(gtk_custom_filter_new(is_found_chat, NULL, NULL)));
	window->chat_list = create_chat_list(window->session, choose_chat, show_chat_menu,
		window);
	g_autoptr(GListModel) listed = sort_pinned_first(G_LIST_MODEL(window->session->rooms));
	follow_chat_sections(window->chat_list, follow_open_section);
	add_chat_section(window->chat_list, G_LIST_MODEL(window->session->yourself), NULL, FALSE);
	add_chat_section(window->chat_list, listed, TEXT_YOUR_CHATS, FALSE);
	add_chat_section(window->chat_list, G_LIST_MODEL(window->session->found_messages), TEXT_FOUND_MESSAGES, TRUE);
	add_chat_section(window->chat_list, G_LIST_MODEL(spaces), TEXT_SPACES, TRUE);
	add_chat_section(window->chat_list, G_LIST_MODEL(public_chats), TEXT_PUBLIC_ROOMS, TRUE);
	add_chat_section(window->chat_list, G_LIST_MODEL(window->session->people), TEXT_PEOPLE, TRUE);
	window->chat_pages = gtk_stack_new();
	GtkWidget *list_overlay = gtk_overlay_new(), *list_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *chats = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_vexpand(empty, TRUE);
	gtk_box_append(GTK_BOX(chats), window->chat_list);
	gtk_box_append(GTK_BOX(chats), empty);
	gtk_overlay_set_child(GTK_OVERLAY(list_overlay), chats);
	gtk_overlay_add_overlay(GTK_OVERLAY(list_overlay), create_list_waiting_sign(window));
	gtk_widget_set_vexpand(list_overlay, TRUE);
	window->more_rooms = create_more_rooms_bar(window->session, G_LIST_MODEL(window->session->space_rooms), choose_chat,
		keep_fold, window);
	gtk_box_append(GTK_BOX(list_page), list_overlay);
	gtk_box_append(GTK_BOX(list_page), window->more_rooms);
	gtk_stack_add_named(GTK_STACK(window->chat_pages), list_page, "list");
	window->no_results = create_no_results_page();
	gtk_stack_add_named(GTK_STACK(window->chat_pages), window->no_results, "no-results");
	GtkWidget *spinner = create_loading_spinner();
	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
	gtk_stack_add_named(GTK_STACK(window->chat_pages), spinner, "loading");
	window->still_list = add_still_page(window->chat_pages);
	/* The rail runs beside the search and the list, under the header they share */
	GtkWidget *beside = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *column = window->chat_column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_hexpand(column, TRUE);
	gtk_widget_add_css_class(column, "chat-column");
	gtk_widget_set_vexpand(window->chat_pages, TRUE);
	window->invite_friend = create_invite_link(window);
	gtk_box_append(GTK_BOX(column), window->invite_friend);
	gtk_box_append(GTK_BOX(column), create_section_line(window));
	gtk_box_append(GTK_BOX(column), window->chat_pages);
	window->search_title->results = column;
	gtk_box_append(GTK_BOX(beside), window->space_rail);
	gtk_box_append(GTK_BOX(beside), column);
	window->list_suspended = create_suspended_banner(window);
	window->list_call = create_call_bar(window->session, window->voice);
	GtkWidget *const bars[] = {GTK_WIDGET(window->list_suspended), window->list_call};
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), put_below(bars, G_N_ELEMENTS(bars), beside));
	g_signal_connect(window->session->rooms, "items-changed", G_CALLBACK(follow_rooms), window);
	g_signal_connect(window->session->open_rooms, "items-changed", G_CALLBACK(follow_open_room), window);
	return view;
}


/* Nothing waits here, so the hint stays quiet, with the way to find someone new */
static GtkWidget *create_hint_page(Window *window) {
	GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *find = gtk_button_new_with_label(TEXT_FIND_CHATS), *find_place = adw_bin_new();

	window->hint = gtk_label_new(NULL);
	gtk_widget_add_css_class(window->hint, "wall-note");
	gtk_widget_set_halign(window->hint, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(find, "pill");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(find), "win.search");
	/* The note lies under the button, which keeps its own look and its answer to the mouse */
	adw_bin_set_child(ADW_BIN(find_place), find);
	gtk_widget_add_css_class(find_place, "wall-note");
	gtk_widget_set_halign(find_place, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(page, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(page), window->hint);
	gtk_box_append(GTK_BOX(page), find_place);
	return page;
}


static void let_members_fit(AdwBreakpoint *breakpoint, Window *window) {
	set_members_fit(window->members, TRUE);
}


static void leave_no_room_for_members(AdwBreakpoint *breakpoint, Window *window) {
	set_members_fit(window->members, FALSE);
}


/* The members only show beside a chat that stays wide enough to read, however wide the chat list is */
static GtkWidget *fit_members(Window *window, GtkWidget *content) {
	GtkWidget *bin = adw_breakpoint_bin_new();
	AdwBreakpoint *breakpoint = adw_breakpoint_new(adw_breakpoint_condition_parse(MEMBERS_CONDITION));

	gtk_widget_set_size_request(bin, CONTENT_MINIMUM_WIDTH, CONTENT_MINIMUM_HEIGHT);
	g_signal_connect(breakpoint, "apply", G_CALLBACK(let_members_fit), window);
	g_signal_connect(breakpoint, "unapply", G_CALLBACK(leave_no_room_for_members), window);
	adw_breakpoint_bin_set_child(ADW_BREAKPOINT_BIN(bin), content);
	adw_breakpoint_bin_add_breakpoint(ADW_BREAKPOINT_BIN(bin), breakpoint);
	return bin;
}


static GtkWidget *create_content(Window *window) {
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *header = create_title_bar();

	window->content_title = GTK_WIDGET(adw_window_title_new("", ""));
	window->back_button = create_back_button("win.go-back");
	pack_title_button(header, GTK_PACK_START, window->back_button);
	GtkWidget *title = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	window->content_avatar = ADW_AVATAR(adw_avatar_new(HEADER_AVATAR_SIZE, NULL, TRUE));
	gtk_widget_set_visible(GTK_WIDGET(window->content_avatar), FALSE);
	gtk_widget_set_margin_end(GTK_WIDGET(window->content_avatar), SPACING_WIDE);
	gtk_box_append(GTK_BOX(title), GTK_WIDGET(window->content_avatar));
	gtk_box_append(GTK_BOX(title), window->content_title);
	gtk_widget_set_hexpand(window->content_title, TRUE);
	window->content_title_button = gtk_button_new();
	gtk_button_set_child(GTK_BUTTON(window->content_title_button), title);
	window->message_search = gtk_button_new_from_icon_name("edit-find-symbolic");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(window->message_search), "win.search-messages");
	gtk_widget_set_tooltip_text(window->message_search, TEXT_SEARCH_MESSAGES);
	window->voice_button = gtk_button_new_from_icon_name("audio-headset-symbolic");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(window->voice_button), "win.voice-chat");
	gtk_widget_add_css_class(window->content_title_button, "flat");
	gtk_widget_add_css_class(window->content_title_button, "chat-title");
	gtk_widget_set_focusable(window->content_title_button, FALSE);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(window->content_title_button), "win.chat-info");
	add_centred_title(header, window->content_title_button, window->content_title);
	/* The bar keeps the theme's colour while the window is unfocused, which only the view's own bar shows then */
	gtk_widget_add_css_class(view, "title-bar");

	window->content_pages = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(window->content_pages), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_add_named(GTK_STACK(window->content_pages), adw_bin_new(), "none");
	gtk_stack_add_named(GTK_STACK(window->content_pages), create_hint_page(window), "hint");
	gtk_stack_add_named(GTK_STACK(window->content_pages), create_invite_page(window), "invite");
	gtk_stack_add_named(GTK_STACK(window->content_pages), create_space_page(window), "space");
	gtk_stack_add_named(GTK_STACK(window->content_pages), create_wall_spinner(), "waiting");
	window->conversation = create_conversation(window->session);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), add_selection_bar(window->conversation, header));
	gtk_stack_add_named(GTK_STACK(window->content_pages), window->conversation, "chat");
	window->still_page = add_still_page(window->content_pages);
	window->members = create_members_panel(window->session, G_ACTION_MAP(window->window),
		create_chat_wall(window->content_pages), window->starts_with_members);
	pack_title_button(header, GTK_PACK_END, create_members_button(window->members));
	pack_title_button(header, GTK_PACK_END, window->message_search);
	pack_title_button(header, GTK_PACK_END, window->voice_button);
	window->chat_suspended = create_suspended_banner(window);
	window->chat_call = create_call_bar(window->session, window->voice);
	window->voice_strip = create_voice_strip(window->session);
	GtkWidget *const bars[] = {GTK_WIDGET(window->chat_suspended), window->chat_call, window->voice_strip};
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view),
		put_below(bars, G_N_ELEMENTS(bars), get_members_split(window->members)));
	return fit_members(window, view);
}


/* Side by side, only the chat's header carries the window buttons, at the window's right edge */
static void follow_collapse(CrimsonPanes *panes, GParamSpec *spec, Window *window) {
	gboolean is_narrow = crimson_panes_get_collapsed(panes);
	GtkWidget *sidebar_header = g_object_get_data(G_OBJECT(window->window), "sidebar-header");

	adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(sidebar_header), is_narrow);
	show_chat_list_state(window);
	show_suspension(window);
	show_call_bars(window);
	if (window->shown_room)
		show_chat_header(window, window->shown_room);
}


/* A swipe slides the chat away by itself, which then closes as it does with the button */
static void follow_swipe(CrimsonPanes *panes, GParamSpec *spec, Window *window) {
	if ((window->shown_room || window->awaited_request) && !crimson_panes_get_show_content(panes))
		show_open_room(window, NULL);
}


/* A window without room for the whole list beside a chat shows one of them at a time */
static void add_breakpoint(Window *window) {
	const double LARGEST_NARROW = SIDEBAR_MINIMUM + CONTENT_MINIMUM_WIDTH - 1;
	AdwBreakpoint *breakpoint = adw_breakpoint_new(
		adw_breakpoint_condition_new_length(ADW_BREAKPOINT_CONDITION_MAX_WIDTH, LARGEST_NARROW, ADW_LENGTH_UNIT_SP));
	GValue collapsed = G_VALUE_INIT;

	g_value_init(&collapsed, G_TYPE_BOOLEAN);
	g_value_set_boolean(&collapsed, TRUE);
	adw_breakpoint_add_setter(breakpoint, G_OBJECT(window->panes), "collapsed", &collapsed);
	adw_application_window_add_breakpoint(window->window, breakpoint);
}


static void quit_app(const char *text, gpointer data) {
	g_action_group_activate_action(G_ACTION_GROUP(g_application_get_default()), "quit", NULL);
}


/* Closing keeps the chats syncing in the tray, unless no panel took the icon */
static gboolean close_window(GtkWindow *gtk_window, Window *window) {
	const Question question = {.title = TEXT_QUIT_TITLE, .description = TEXT_QUIT_LEAVES_CALL, .accept = TEXT_QUIT_APPLICATION};

	if (window->is_quitting)
		return TRUE;
	save_window_state(window);
	if (get_preferences()->closes_to_tray && window->tray && is_tray_shown(window->tray))
		gtk_widget_set_visible(GTK_WIDGET(gtk_window), FALSE);
	else if (window->session->call.state != CALL_NONE)
		ask_question(GTK_WIDGET(gtk_window), &question, quit_app, NULL, NULL);
	else
		quit_app(NULL, NULL);
	return TRUE;
}


/* How long ago somebody was seen counts on, and Today and Yesterday move on when the date changes, which a minute's
 * check also catches after a sleep or a new time zone */
static gboolean follow_date(gpointer data) {
	Window *window = data;
	g_autoptr(GDateTime) now = g_date_time_new_now_local();
	int day = g_date_time_get_day_of_year(now);

	if (window->other_status)
		show_chat_header(window, window->shown_room);
	if (day != window->shown_day) {
		window->shown_day = day;
		show_listed_states(window->chat_list);
		show_days_again(window->conversation);
	}
	return G_SOURCE_CONTINUE;
}


static void show_presence(GtkWidget *window_widget, Window *window) {
	window->session->is_here = gtk_widget_get_mapped(window_widget);
	share_presence(window->session);
	follow_window_activity(window->conversation);
}


/* A chat open in the window the user comes back to is seen, so its notification goes */
static void follow_activity(GtkWindow *gtk_window, GParamSpec *spec, Window *window) {
	rest_animations(!gtk_window_is_active(gtk_window));
	if (gtk_window_is_active(gtk_window) && window->selected_room_id)
		withdraw_notices(window->selected_room_id);
	follow_window_activity(window->conversation);
}


void present_window(Window *window) {
	gtk_window_present(GTK_WINDOW(window->window));
}


void withdraw_window(Window *window) {
	window->is_quitting = TRUE;
	save_window_state(window);
	hide_closing_window(GTK_WINDOW(window->window));
	withdraw_long_editors();
	withdraw_voice_window(window->voice);
	if (window->tray)
		remove_tray(window->tray);
}


static void open_found_message(CrimsonMessage *message, gpointer data) {
	go_to_message(((Window *)data)->conversation, message->event_id, message->thread_id);
}


static void search_messages_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (window->session->open_room_id && !window->shows_invite && !has_open_dialog(window))
		search_messages(GTK_WIDGET(window->window), window->session, window->shown_room->name, open_found_message, window);
}


static void go_to_day_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	close_message_search();
	if (window->session->open_thread_id)
		slide_chat_pane(window, NULL, GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
	go_to_day(window->conversation, g_variant_get_int64(parameter));
}


static void go_to_messages_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (gtk_widget_get_mapped(window->conversation) && !has_open_dialog(window))
		go_to_messages(window->conversation);
}


static void step_chat_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (!has_open_dialog(window))
		step_listed_chat(window->chat_list, g_variant_get_int32(parameter));
}


static void search_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	CrimsonPanes *panes = CRIMSON_PANES(window->panes);

	if (has_open_dialog(window))
		return;
	/* The search is in the list, which an open chat covers in a narrow window */
	if (crimson_panes_get_collapsed(panes) && crimson_panes_get_show_content(panes))
		show_open_room(window, NULL);
	open_search_title(window->search_title);
}


/* Finds in what the user looks at: the chat, or the list while a narrow window shows it or no chat is open */
static void find_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;
	CrimsonPanes *panes = CRIMSON_PANES(window->panes);
	gboolean shows_chat = !crimson_panes_get_collapsed(panes) || crimson_panes_get_show_content(panes);

	if (shows_chat && gtk_widget_get_visible(window->message_search))
		search_messages_action(action, parameter, data);
	else
		search_action(action, parameter, data);
}


/* Where the keyboard is while the user does nothing with it: in the message field, or on the way in */
static void rest_keyboard(gpointer data) {
	Window *window = data;
	CrimsonPanes *panes = CRIMSON_PANES(window->panes);
	gboolean shows_chat = !crimson_panes_get_collapsed(panes) || crimson_panes_get_show_content(panes);

	if (gtk_widget_get_mapped(window->sign_in))
		focus_sign_in_page(window->sign_in);
	else if (window->shown_room && !window->shows_invite && shows_chat)
		go_to_box(window->conversation);
}


/* Escape leaves what is open, only when the focused widget has no use for it, such as a search field with text to clear */
static void add_escape_navigation(Window *window) {
	GtkEventController *shortcuts = gtk_shortcut_controller_new();

	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(shortcuts),
		gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, 0), gtk_named_action_new("win.leave-shown")));
	gtk_widget_add_controller(GTK_WIDGET(window->window), shortcuts);
}


static void show_shortcuts_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Window *window = data;

	if (!has_open_dialog(window))
		present_shortcuts(GTK_WIDGET(window->window));
}


static void add_window_actions(Window *window) {
	static const GActionEntry ENTRIES[] = {
		{"go-back", go_back, NULL, NULL, NULL, {0}},
		{"leave-shown", leave_shown_action, NULL, NULL, NULL, {0}},
		{"join-chat", join_chat_action, NULL, NULL, NULL, {0}},
		{"open-thread", open_thread_action, "s", NULL, NULL, {0}},
		{"show-edits", show_edits_action, "s", NULL, NULL, {0}},
		{"sign-out", sign_out_action, NULL, NULL, NULL, {0}},
		{"find", find_action, NULL, NULL, NULL, {0}},
		{"search", search_action, NULL, NULL, NULL, {0}},
		{"search-messages", search_messages_action, NULL, NULL, NULL, {0}},
		{"go-to-messages", go_to_messages_action, NULL, NULL, NULL, {0}},
		{"go-to-day", go_to_day_action, "x", NULL, NULL, {0}},
		{"step-chat", step_chat_action, "i", NULL, NULL, {0}},
		{"settings", settings_action, NULL, NULL, NULL, {0}},
		{"show-shortcuts", show_shortcuts_action, NULL, NULL, NULL, {0}},
		{"unlock-messages", unlock_messages_action, NULL, NULL, NULL, {0}},
		{"new-room", new_room_action, "s", NULL, NULL, {0}},
		{"new-space", new_space_action, NULL, NULL, NULL, {0}},
		{"copy-link", copy_link_action, "(sas)", NULL, NULL, {0}},
		{"copy-own-link", copy_own_link_action, NULL, NULL, NULL, {0}},
		{"chat-info", chat_info_action, NULL, NULL, NULL, {0}},
		{"voice-chat", voice_chat_action, NULL, NULL, NULL, {0}},
		{"show-toast", show_toast_action, "s", NULL, NULL, {0}},
		{"show-pictures", show_pictures_action, NULL, NULL, NULL, {0}},
		{"go-to-message", go_to_message_action, "(ss)", NULL, NULL, {0}},
		{"show-info", show_info_action, "s", NULL, NULL, {0}},
		{"invite-to-space", show_info_action, "s", NULL, NULL, {0}},
		{"mark-chat-read", mark_chat_read_action, "s", NULL, NULL, {0}},
		{"mark-chat-unread", mark_chat_unread_action, "s", NULL, NULL, {0}},
		{"pin-chat", pin_chat_action, "s", NULL, NULL, {0}},
		{"unpin-chat", pin_chat_action, "s", NULL, NULL, {0}},
		{"lower-chat", lower_chat_action, "s", NULL, NULL, {0}},
		{"raise-chat", lower_chat_action, "s", NULL, NULL, {0}},
		{"low-priority", low_priority_action, NULL, NULL, NULL, {0}},
		{"leave-low-priority", leave_low_priority_action, NULL, NULL, NULL, {0}},
		{"forward", forward_action, "as", NULL, NULL, {0}},
		{"end-selection", end_selection_action, NULL, NULL, NULL, {0}},
		{"open-space", open_space_action, "s", NULL, NULL, {0}},
		{"show-person", show_person_action, "(sss)", NULL, NULL, {0}},
		{"message-person", message_person_action, "(sss)", NULL, NULL, {0}},
		{"report-message", report_message_action, "s", NULL, NULL, {0}},
		{"open-link", open_link_action, "s", NULL, NULL, {0}},
		{"refresh", refresh_action, NULL, NULL, NULL, {0}},
		{"leave-chat", leave_chat_action, "s", NULL, NULL, {0}},
	};

	g_action_map_add_action_entries(G_ACTION_MAP(window->window), ENTRIES, G_N_ELEMENTS(ENTRIES), window);
}


Window *create_window(GtkApplication *application, Session *session) {
	Window *window = g_new0(Window, 1);

	window->earlier_pages = g_ptr_array_new_with_free_func(free_page);
	window->earlier_tabs = g_ptr_array_new_with_free_func(free_page);
	GtkWidget *starting = adw_bin_new();

	main_window = window;
	window->session = session;
	window->recovery = create_recovery_prompt(session);
	window->verification = create_verification_prompt(session);
	window->new_room = create_new_room_prompt(session);
	window->chat_info = create_chat_info(session, close_left_chat, open_found_message, open_over, window);
	window->settings = create_settings(session, window->recovery);
	window->window = ADW_APPLICATION_WINDOW(adw_application_window_new(application));
	gtk_window_set_title(GTK_WINDOW(window->window), TEXT_APPLICATION_NAME);
	load_window_state(window);
	apply_window_geometry(GTK_WINDOW(window->window), &window->geometry);
	gtk_widget_set_size_request(GTK_WIDGET(window->window), MINIMUM_WIDTH, MINIMUM_HEIGHT);
	add_window_actions(window);

	window->voice = create_voice_window(session, application);
	window->ring = create_ring(session);
	window->sidebar = create_sidebar(window);
	window->panes = crimson_panes_new(window->sidebar, create_content(window));
	g_signal_connect(window->panes, "notify::collapsed", G_CALLBACK(follow_collapse), window);
	g_signal_connect(window->panes, "notify::show-content", G_CALLBACK(follow_swipe), window);
	GtkWidget *chats = add_panes_sidebar_handle(CRIMSON_PANES(window->panes), window->sidebar_width, SIDEBAR_MINIMUM,
		SIDEBAR_MAXIMUM, remember_sidebar_width, window);
	window->sign_in = create_sign_in_page(window->session);
	GtkWidget *sign_in_view = adw_toolbar_view_new();
	GtkWidget *sign_in_header = create_title_bar();
	gtk_widget_add_css_class(sign_in_view, "welcome-page");
	gtk_widget_add_css_class(sign_in_view, "grain-wall");
	/* The header lies over the page, so the page centres on the whole window */
	adw_toolbar_view_set_extend_content_to_top_edge(ADW_TOOLBAR_VIEW(sign_in_view), TRUE);
	adw_header_bar_set_show_title(ADW_HEADER_BAR(sign_in_header), FALSE);
	pack_title_button(sign_in_header, GTK_PACK_START, create_sign_in_menu());
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(sign_in_view), sign_in_header);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(sign_in_view), window->sign_in);
	GtkWidget *spinner = create_loading_spinner();
	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
	adw_bin_set_child(ADW_BIN(starting), spinner);

	window->pages = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(window->pages), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_add_named(GTK_STACK(window->pages), starting, "starting");
	gtk_stack_add_named(GTK_STACK(window->pages), sign_in_view, "sign-in");
	gtk_stack_add_named(GTK_STACK(window->pages), chats, "chats");
	window->toasts = ADW_TOAST_OVERLAY(adw_toast_overlay_new());
	gtk_widget_add_css_class(GTK_WIDGET(window->toasts), "above-composer");
	adw_toast_overlay_set_child(window->toasts, window->pages);
	adw_application_window_set_content(window->window, create_preview_layer(GTK_WIDGET(window->toasts)));
	add_breakpoint(window);
	add_mouse_navigation(GTK_WIDGET(window->window), "win.go-back", NULL);
	add_escape_navigation(window);
	keep_focus_at_rest(window->window, rest_keyboard, window);
	g_signal_connect(window->window, "close-request", G_CALLBACK(close_window), window);
	/* A new window has no focus yet */
	rest_animations(TRUE);
	g_signal_connect(window->window, "notify::is-active", G_CALLBACK(follow_activity), window);
	g_signal_connect(window->window, "notify::visible-dialog", G_CALLBACK(follow_activity), window);
	g_signal_connect_after(window->window, "map", G_CALLBACK(show_presence), window);
	g_signal_connect_after(window->window, "unmap", G_CALLBACK(show_presence), window);
	follow_date(window);
	g_timeout_add_seconds(60, follow_date, window);

	const TrayEntry TRAY_ENTRIES[] = {
		{TEXT_SHOW_WINDOW, "app.show"},
		{NULL, NULL},
		{TEXT_QUIT_APPLICATION, "app.quit"},
	};
	const TraySetup TRAY = {TRAY_ENTRIES, G_N_ELEMENTS(TRAY_ENTRIES), NULL, NULL};
	window->tray = create_tray(G_APPLICATION(application), GTK_WINDOW(window->window), &TRAY);
	follow_collapse(CRIMSON_PANES(window->panes), NULL, window);
	show_open_room(window, NULL);
	show_session(window);
	watch_window_frames(GTK_WIDGET(window->window));
	return window;
}
