#include <adwaita.h>

#include "common/text/numbers.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "rooms/chat-list.h"
#include "widgets/css-class.h"
#include "widgets/list-top.h"
#include "widgets/marked-label.h"
#include "widgets/menu-popover.h"
#include "widgets/send-state.h"

#define AVATAR_SIZE 52
#define COMPACT_AVATAR_SIZE 32
#define BADGE_MOST 999
/* How many rows each section shows while searching, until Show all opens it */
#define SEARCH_SECTION_ROWS 3

typedef struct ChatList ChatList;

/* One group of rows with its title, such as the people a search found */
typedef struct {
	ChatList *list;
	GListModel *rooms;
	GtkSliceListModel *slice;
	const char *title;
	/* A title that shows also outside a search, for a section that is never the user's own chats */
	gboolean is_always_titled;
	/* What the server finds later than the user's own chats fades in, instead of springing up under them */
	AdwAnimation *fade;
	double opacity;
} ChatSection;

struct ChatList {
	GtkSingleSelection *selection;
	/* The sections, and the models of their shown rows, which the view lists one after another */
	GPtrArray *sections;
	GListStore *slices;
	gboolean is_searching;
	/* Each row is one line, with the name and the number of members */
	gboolean is_compact;
	/* The list goes to its top and stays there while titles appear above the first row, until the user scrolls */
	ListTop *top;
	/* The section that Show all opened alone, or NULL */
	ChatSection *open_section;
	/* The bound headers, which follow their section when only rows out of sight change */
	GHashTable *headers;
	GtkListView *view;
	/* The chat open beside the list, kept by ID since the engine replaces a chat's row whenever it changes */
	char *selected_id;
	guint settle_timer;
	Session *session;
	/* The bound rows, whose second line follows who types */
	GHashTable *rows;
	/* The chat or found message under the pressed mouse button or finger, or NULL */
	CrimsonRoom *pressed;
	double pressed_x, pressed_y;
	ChatChosen chosen;
	SectionOpened section_opened;
	RoomMenuAsked menu_asked;
	gpointer data;
};

/* The widgets of one row, kept on the row so binding a chat only sets texts */
typedef struct {
	AdwAvatar *avatar;
	GtkLabel *name, *time, *preview, *badge;
	GtkWidget *pin;
	/* Somebody is in its voice chat */
	GtkWidget *voice;
	/* How far the user's own latest message has come, and the box with it and the time */
	GtkWidget *state, *moment;
	/* Only in a compact row */
	GtkLabel *members;
	GtkListItem *item;
	ChatList *list;
} ChatRow;


static GtkLabel *create_label(const char *css_class, gboolean expands) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_label_set_single_line_mode(GTK_LABEL(label), TRUE);
	gtk_widget_set_hexpand(label, expands);
	if (css_class)
		gtk_widget_add_css_class(label, css_class);
	return GTK_LABEL(label);
}


static CrimsonRoom *find_room_at(ChatList *list, double x, double y) {
	GtkWidget *view = GTK_WIDGET(list->view);

	for (GtkWidget *picked = gtk_widget_pick(view, x, y, GTK_PICK_DEFAULT); picked && picked != view;
		picked = gtk_widget_get_parent(picked)) {
		/* The list's own row widget is a little larger than the box in it */
		GtkWidget *child = gtk_widget_get_first_child(picked);
		ChatRow *row = g_object_get_data(G_OBJECT(picked), "chat-row");
		if (!row && child)
			row = g_object_get_data(G_OBJECT(child), "chat-row");
		if (row)
			return gtk_list_item_get_item(row->item);
	}
	return NULL;
}


static void press_list(GtkGestureClick *gesture, int presses, double x, double y, ChatList *list) {
	g_set_object(&list->pressed, find_room_at(list, x, y));
	list->pressed_x = x;
	list->pressed_y = y;
}


/* The list may replace or move the row before the button is let go, so the click opens the chat that was pressed */
static void release_list(GtkGestureClick *gesture, int presses, double x, double y, ChatList *list) {
	g_autoptr(CrimsonRoom) pressed = g_steal_pointer(&list->pressed);
	guint count = g_list_model_get_n_items(G_LIST_MODEL(list->selection));

	if (!pressed || gtk_drag_check_threshold(GTK_WIDGET(list->view), (int)list->pressed_x, (int)list->pressed_y,
		(int)x, (int)y))
		return;
	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonRoom) room = g_list_model_get_item(G_LIST_MODEL(list->selection), index);
		if (!g_str_equal(room->id, pressed->id) || !g_str_equal(room->found_event, pressed->found_event))
			continue;
		gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
		list->chosen(room, list->data);
		return;
	}
}


static void ask_for_menu(GtkWidget *view, double x, double y, gpointer data) {
	ChatList *list = data;
	CrimsonRoom *room = find_room_at(list, x, y);

	if (list->menu_asked && !(room && room->found_event[0]))
		list->menu_asked(room, view, x, y, list->data);
}


/* A compact row has the number of members in place of the time and the whole second line */
static void make_compact(ChatRow *row, GtkWidget *box, GtkWidget *top, GtkWidget *bottom) {
	GtkWidget *members = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_TIGHT);

	row->members = create_label(NULL, FALSE);
	gtk_box_append(GTK_BOX(members), gtk_image_new_from_icon_name("system-users-symbolic"));
	gtk_box_append(GTK_BOX(members), GTK_WIDGET(row->members));
	gtk_box_append(GTK_BOX(top), members);
	gtk_widget_add_css_class(members, "chat-time");
	gtk_widget_add_css_class(box, "compact");
	gtk_widget_set_visible(bottom, FALSE);
	adw_avatar_set_size(row->avatar, COMPACT_AVATAR_SIZE);
}


static void set_up_row(GtkSignalListItemFactory *factory, GtkListItem *item, ChatList *list) {
	ChatRow *row = g_new0(ChatRow, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL);
	GtkWidget *lines = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT);
	GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	row->item = item;
	row->list = list;
	row->avatar = ADW_AVATAR(adw_avatar_new(AVATAR_SIZE, NULL, TRUE));
	row->name = create_label("chat-name", TRUE);
	row->time = create_label("chat-time", FALSE);
	row->state = create_send_state(0);
	gtk_widget_add_css_class(row->state, "chat-state");
	row->moment = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_TIGHT);
	gtk_box_append(GTK_BOX(row->moment), row->state);
	gtk_box_append(GTK_BOX(row->moment), GTK_WIDGET(row->time));
	row->preview = create_label("chat-preview", TRUE);
	row->pin = gtk_image_new_from_icon_name("view-pin-symbolic");
	gtk_widget_add_css_class(row->pin, "dim-label");
	row->voice = gtk_image_new_from_icon_name("audio-headset-symbolic");
	gtk_widget_set_tooltip_text(row->voice, TEXT_VOICE_CHAT);
	gtk_widget_add_css_class(row->voice, "success");
	row->badge = GTK_LABEL(gtk_label_new(NULL));
	gtk_widget_add_css_class(GTK_WIDGET(row->badge), "chat-badge");
	gtk_widget_set_valign(GTK_WIDGET(row->badge), GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(box, "chat-row");
	gtk_widget_set_valign(lines, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(top), GTK_WIDGET(row->name));
	gtk_box_append(GTK_BOX(top), row->moment);
	gtk_box_append(GTK_BOX(bottom), create_marked_label(GTK_WIDGET(row->preview)));
	gtk_box_append(GTK_BOX(bottom), row->voice);
	gtk_box_append(GTK_BOX(bottom), row->pin);
	gtk_box_append(GTK_BOX(bottom), GTK_WIDGET(row->badge));
	gtk_box_append(GTK_BOX(lines), top);
	gtk_box_append(GTK_BOX(lines), bottom);
	gtk_box_append(GTK_BOX(box), GTK_WIDGET(row->avatar));
	gtk_box_append(GTK_BOX(box), lines);
	if (list->is_compact)
		make_compact(row, box, top, bottom);
	g_object_set_data_full(G_OBJECT(item), "row", row, g_free);
	g_object_set_data(G_OBJECT(box), "chat-row", row);
	gtk_list_item_set_child(item, box);
}


/* The box of the open chat shows the draft itself, and new messages or one that was not sent matter more */
static gboolean shows_draft(ChatList *list, CrimsonRoom *room) {
	return room->draft[0] && room->unread == 0 && !room->failed && !room->found_event[0]
		&& g_strcmp0(room->id, list->selected_id) != 0;
}


static char *describe_preview(CrimsonRoom *room) {
	/* The title over what a search found says what it is */
	if (room->is_public)
		return describe_members(room);
	if (room->is_invite)
		return room->sender[0] ? g_strdup_printf(TEXT_INVITED_YOU, room->sender) : g_strdup(TEXT_INVITED);
	if (room->is_asked)
		return g_strdup(TEXT_ASKED);
	if (room->is_space)
		return describe_find(room);
	if (room->failed)
		return g_strdup_printf(TEXT_NOT_SENT_LINE, room->preview);
	/* Only the latest message shows by its state that it is the user's own */
	if (room->is_own && room->found_event[0] && !is_only_user(room))
		return g_strdup_printf("%s: %s", TEXT_YOU, room->preview);
	if (!room->is_own && !room->is_direct && room->sender[0] && room->preview[0])
		return g_strdup_printf("%s: %s", room->sender, room->preview);
	/* The newest message may still be on its way or wait for its key, so the row only says what is known */
	if (!room->preview[0])
		return g_strdup(room->is_encrypted ? TEXT_ENCRYPTED_CHAT : room->unread > 0 ? TEXT_NEW_MESSAGES : "");
	return g_strdup(room->preview);
}


/* A mention outranks a count, and an invite says so in words */
static char *describe_badge(CrimsonRoom *room) {
	if (room->mentions > 0)
		return g_strdup("@");
	if (room->is_invite)
		return g_strdup(TEXT_NEW);
	if (room->unread == 0 && room->is_marked_unread)
		return g_strdup(" ");
	if (room->unread > BADGE_MOST)
		return g_strdup_printf("%d+", BADGE_MOST);
	if (room->unread > 0)
		return g_strdup_printf("%" G_GINT64_FORMAT, room->unread);
	return NULL;
}


/* Where nobody else is, nobody can read what the user wrote, and a draft is no message yet. With pictures in the chats,
 * only what is on its way or went wrong shows */
static gboolean shows_state(CrimsonRoom *room, gboolean is_draft) {
	gboolean has_sign = room->is_sending || room->failed || !shows_readers(room);

	return has_sign && room->is_own && room->preview[0] && !room->found_event[0] && !is_draft && !is_only_user(room);
}


/* Typing and muting reach the list apart from its chats: someone typing takes the place of the latest message,
 * since it is the newest news, and a muted chat counts quietly. A message that a search found stays as it is */
static void show_row_state(ChatList *list, ChatRow *row) {
	CrimsonRoom *room = gtk_list_item_get_item(row->item);
	GPtrArray *typing = room->found_event[0] ? NULL : g_hash_table_lookup(list->session->typing, room->id);
	gboolean is_draft = !typing && shows_draft(list, room);
	g_autofree char *preview = typing ? describe_typing(typing, room->is_direct)
		: is_draft ? g_strdup_printf(TEXT_DRAFT_LINE, room->draft) : describe_preview(room);
	g_autofree char *single_line = g_strdelimit(g_strdup(preview), "\n\r", ' ');
	/* Times follow the clock too, so Today's moves on to a weekday after midnight */
	g_autofree char *time = is_yourself(list->session, room) ? g_strdup(TEXT_YOU) : describe_time(room->time);

	gtk_label_set_text(row->time, time);
	gtk_widget_set_visible(row->state, shows_state(room, is_draft));
	show_send_state(row->state, room->is_sending, room->failed, room->is_read);
	set_css_class(row->state, "error", room->failed);
	show_covered_line(row->preview, single_line);
	set_css_class(GTK_WIDGET(row->preview), "typing", typing != NULL);
	/* A tint tells what someone did from what they wrote */
	set_css_class(GTK_WIDGET(row->preview), "action",
		!typing && !is_draft && (room->is_action || room->is_invite || room->is_asked));
	set_css_class(GTK_WIDGET(row->preview), "draft", is_draft);
	set_css_class(GTK_WIDGET(row->preview), "error", !typing && room->failed);
	/* A muted chat still counts its messages, quietly, unless one mentions the user */
	set_css_class(GTK_WIDGET(row->badge), "muted",
		get_notification_mode(list->session, room->id) == NOTIFY_OFF && room->mentions == 0);
}


static ChatSection *find_section_at(ChatList *list, guint position) {
	for (guint index = 0; index < list->sections->len; index++) {
		ChatSection *section = g_ptr_array_index(list->sections, index);
		guint count = g_list_model_get_n_items(G_LIST_MODEL(section->slice));
		if (position < count)
			return section;
		position -= count;
	}
	return NULL;
}


static void show_opacity(ChatList *list, GtkWidget *widget, guint position) {
	ChatSection *section = find_section_at(list, position);

	gtk_widget_set_opacity(widget, section ? section->opacity : 1);
}


static void show_member_count(ChatRow *row, CrimsonRoom *room) {
	g_autofree char *count = format_count(room->members), *members = describe_members(room);

	gtk_label_set_text(row->members, count);
	gtk_widget_set_tooltip_text(gtk_widget_get_parent(GTK_WIDGET(row->members)), members);
}


static void bind_row(GtkSignalListItemFactory *factory, GtkListItem *item, ChatList *list) {
	ChatRow *row = g_object_get_data(G_OBJECT(item), "row");
	CrimsonRoom *room = gtk_list_item_get_item(item);
	g_autofree char *badge = describe_badge(room);
	gboolean is_you = is_yourself(list->session, room);

	g_hash_table_add(list->rows, row);
	show_opacity(list, gtk_list_item_get_child(item), gtk_list_item_get_position(item));
	show_room_avatar(row->avatar, room);
	gtk_label_set_text(row->name, room->name);
	set_css_class(GTK_WIDGET(row->name), "accent", is_you);
	show_row_state(list, row);
	gtk_widget_set_visible(row->pin, room->is_favourite);
	gtk_widget_set_visible(row->voice, room->talkers != NULL);
	gtk_label_set_text(row->badge, badge ? badge : "");
	gtk_widget_set_visible(GTK_WIDGET(row->badge), badge != NULL);
	/* An invite's time is when the app learned of it, which says nothing, and nobody writes in a space */
	gtk_widget_set_visible(row->moment, is_you || (!room->is_invite && !room->is_asked && !room->is_space && room->time > 0));
	if (list->is_compact)
		show_member_count(row, room);
}


static void unbind_row(GtkSignalListItemFactory *factory, GtkListItem *item, ChatList *list) {
	g_hash_table_remove(list->rows, g_object_get_data(G_OBJECT(item), "row"));
}


static guint count_rooms(ChatSection *section) {
	return g_list_model_get_n_items(section->rooms);
}


/* While searching, each section shows its first few rows, or only the open section shows, in full */
static void size_sections(ChatList *list) {
	for (guint index = 0; index < list->sections->len; index++) {
		ChatSection *section = g_ptr_array_index(list->sections, index);
		guint size = !list->is_searching || section == list->open_section ? G_MAXUINT
			: list->open_section ? 0 : SEARCH_SECTION_ROWS;
		gtk_slice_list_model_set_size(section->slice, size);
	}
}


static void show_header(ChatList *list, GtkListHeader *header) {
	guint start = gtk_list_header_get_start(header);
	ChatSection *section = find_section_at(list, start);
	GtkWidget *box = gtk_list_header_get_child(header);
	GtkWidget *label = gtk_widget_get_first_child(box);
	GtkWidget *more = gtk_widget_get_last_child(box);
	gboolean is_titled = section && section->title && section != list->open_section
		&& (list->is_searching || section->is_always_titled);

	gtk_label_set_text(GTK_LABEL(label), is_titled ? section->title : "");
	gtk_widget_set_visible(box, is_titled);
	show_opacity(list, box, start);
	gtk_widget_set_visible(more, section && list->is_searching && count_rooms(section) > SEARCH_SECTION_ROWS);
}


static void show_headers(ChatList *list) {
	GHashTableIter iter;
	gpointer header;

	g_hash_table_iter_init(&iter, list->headers);
	while (g_hash_table_iter_next(&iter, &header, NULL))
		show_header(list, header);
}


static void open_section(ChatList *list, ChatSection *section) {
	list->open_section = section;
	size_sections(list);
	show_headers(list);
	go_to_list_top(list->top);
	if (list->section_opened)
		list->section_opened(list->data);
}


static void click_more(GtkButton *button, GtkListHeader *header) {
	ChatList *list = g_object_get_data(G_OBJECT(button), "chat-list");

	open_section(list, find_section_at(list, gtk_list_header_get_start(header)));
}


static void set_up_header(GtkSignalListItemFactory *factory, GtkListHeader *header, ChatList *list) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *label = gtk_label_new(NULL);
	GtkWidget *more = gtk_button_new_with_label(TEXT_SHOW_ALL);

	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_widget_set_hexpand(label, TRUE);
	gtk_widget_add_css_class(box, "chat-section");
	gtk_widget_add_css_class(more, "flat");
	gtk_widget_add_css_class(more, "quiet-link");
	gtk_widget_set_valign(more, GTK_ALIGN_CENTER);
	/* The button sits in a header that the list may replace, which must never hold the keyboard */
	gtk_widget_set_focus_on_click(more, FALSE);
	g_object_set_data(G_OBJECT(more), "chat-list", list);
	g_signal_connect(more, "clicked", G_CALLBACK(click_more), header);
	gtk_box_append(GTK_BOX(box), label);
	gtk_box_append(GTK_BOX(box), more);
	gtk_list_header_set_child(header, box);
}


static void bind_header(GtkSignalListItemFactory *factory, GtkListHeader *header, ChatList *list) {
	g_hash_table_add(list->headers, header);
	show_header(list, header);
}


static void unbind_header(GtkSignalListItemFactory *factory, GtkListHeader *header, ChatList *list) {
	g_hash_table_remove(list->headers, header);
}


static gboolean settle_list(gpointer data) {
	ChatList *list = data;
	guint count = g_list_model_get_n_items(G_LIST_MODEL(list->selection));

	guint selected = GTK_INVALID_LIST_POSITION;

	list->settle_timer = 0;
	for (guint index = 0; list->selected_id && selected == GTK_INVALID_LIST_POSITION && index < count; index++) {
		g_autoptr(CrimsonRoom) room = g_list_model_get_item(G_LIST_MODEL(list->selection), index);
		if (g_str_equal(room->id, list->selected_id) && !room->found_event[0])
			selected = index;
	}
	gtk_single_selection_set_selected(list->selection, selected);
	/* The view misplaces a header when rows join the end of a section and the next one is out of sight */
	if (count > 0)
		gtk_section_model_sections_changed(GTK_SECTION_MODEL(list->selection), 0, count);
	show_headers(list);
	return G_SOURCE_REMOVE;
}


/* The sections, their sorting and the selection each take in a change in turn, and rows read before the last of them
 * is done may be missing. So the selection and the headers wait until all are, which is still before the next frame, as
 * GTK draws one at G_PRIORITY_DEFAULT + 1 while a key or the mouse waits for it */
static void settle_soon(ChatList *list) {
	if (!list->settle_timer)
		list->settle_timer = g_idle_add_full(G_PRIORITY_DEFAULT, settle_list, list, NULL);
}


static void follow_rooms(GListModel *rooms, guint position, guint removed, guint added, ChatList *list) {
	settle_soon(list);
}


static void free_chat_list(gpointer data) {
	ChatList *list = data;
	g_clear_handle_id(&list->settle_timer, g_source_remove);
	g_signal_handlers_disconnect_by_data(list->selection, list);
	g_object_unref(list->selection);
	for (guint index = 0; index < list->sections->len; index++) {
		ChatSection *section = g_ptr_array_index(list->sections, index);
		g_signal_handlers_disconnect_by_data(section->rooms, section);
	}
	g_ptr_array_unref(list->sections);
	g_hash_table_destroy(list->headers);
	g_hash_table_destroy(list->rows);
	g_clear_object(&list->pressed);
	g_free(list->selected_id);
	g_free(list);
}


/* Enter opens the chat that the arrow keys moved to */
static void activate_row(GtkListView *view, guint position, ChatList *list) {
	g_autoptr(CrimsonRoom) room = g_list_model_get_item(G_LIST_MODEL(list->selection), position);

	if (room)
		list->chosen(room, list->data);
}


/* The open chat is marked again once the arrow keys no longer look for another */
static void leave_list(GtkEventControllerFocus *focus, ChatList *list) {
	settle_soon(list);
}


static void free_section(gpointer data) {
	ChatSection *section = data;

	if (section->fade)
		adw_animation_pause(section->fade);
	g_clear_object(&section->fade);
	g_object_unref(section->rooms);
	g_free(section);
}


GtkWidget *create_chat_list(Session *session, ChatChosen chosen, RoomMenuAsked menu_asked,
	gpointer data) {
	ChatList *list = g_new0(ChatList, 1);
	GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
	GtkWidget *scroller = gtk_scrolled_window_new();

	list->session = session;
	list->rows = g_hash_table_new(NULL, NULL);
	list->headers = g_hash_table_new(NULL, NULL);
	list->sections = g_ptr_array_new_with_free_func(free_section);
	list->slices = g_list_store_new(G_TYPE_LIST_MODEL);
	list->chosen = chosen;
	list->menu_asked = menu_asked;
	list->data = data;
	list->selection = gtk_single_selection_new(G_LIST_MODEL(gtk_flatten_list_model_new(G_LIST_MODEL(list->slices))));
	/* The view holds a reference of its own, which the list drops when it goes */
	g_object_ref(list->selection);
	gtk_single_selection_set_autoselect(list->selection, FALSE);
	gtk_single_selection_set_can_unselect(list->selection, TRUE);
	gtk_single_selection_set_selected(list->selection, GTK_INVALID_LIST_POSITION);
	g_signal_connect(factory, "setup", G_CALLBACK(set_up_row), list);
	g_signal_connect(factory, "bind", G_CALLBACK(bind_row), list);
	g_signal_connect(factory, "unbind", G_CALLBACK(unbind_row), list);
	GtkWidget *view = gtk_list_view_new(GTK_SELECTION_MODEL(list->selection), factory);
	GtkEventController *focus = gtk_event_controller_focus_new();

	/* The arrow keys move between the chats, so Tab goes on to what is beside them */
	gtk_list_view_set_tab_behavior(GTK_LIST_VIEW(view), GTK_LIST_TAB_ITEM);
	g_signal_connect(view, "activate", G_CALLBACK(activate_row), list);
	g_signal_connect(focus, "leave", G_CALLBACK(leave_list), list);
	gtk_widget_add_controller(view, focus);
	follow_menu_presses(view, ask_for_menu, list);
	GtkGesture *click = gtk_gesture_click_new();
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
	g_signal_connect(click, "pressed", G_CALLBACK(press_list), list);
	g_signal_connect(click, "released", G_CALLBACK(release_list), list);
	gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(click));
	GtkListItemFactory *header_factory = gtk_signal_list_item_factory_new();
	g_signal_connect(header_factory, "setup", G_CALLBACK(set_up_header), list);
	g_signal_connect(header_factory, "bind", G_CALLBACK(bind_header), list);
	g_signal_connect(header_factory, "unbind", G_CALLBACK(unbind_header), list);
	gtk_list_view_set_header_factory(GTK_LIST_VIEW(view), header_factory);
	g_object_unref(header_factory);
	gtk_widget_add_css_class(view, "navigation-sidebar");
	gtk_widget_add_css_class(view, "chat-list");
	g_signal_connect(list->selection, "items-changed", G_CALLBACK(follow_rooms), list);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	/* Lists in one column share its height by what each needs */
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), view);
	list->view = GTK_LIST_VIEW(view);
	list->top = hold_list_top(GTK_SCROLLED_WINDOW(scroller), list->view);
	g_object_set_data_full(G_OBJECT(scroller), "chat-list", list, free_chat_list);
	return scroller;
}


void select_listed_chat(GtkWidget *widget, const char *room_id) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");

	g_free(list->selected_id);
	list->selected_id = g_strdup(room_id);
	settle_soon(list);
	show_listed_states(widget);
}


void focus_listed_chat(GtkWidget *widget) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");
	guint selected = gtk_single_selection_get_selected(list->selection);

	leave_list_top(list->top);
	if (selected != GTK_INVALID_LIST_POSITION)
		gtk_list_view_scroll_to(list->view, selected, GTK_LIST_SCROLL_FOCUS, NULL);
	/* The list only takes note of the row while the keyboard is elsewhere */
	gtk_widget_grab_focus(GTK_WIDGET(list->view));
}


void step_listed_chat(GtkWidget *widget, int step) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");
	int count = (int)g_list_model_get_n_items(G_LIST_MODEL(list->selection));
	guint selected = gtk_single_selection_get_selected(list->selection);
	/* Without an open chat, a step down opens the first and a step up the last */
	int position = selected != GTK_INVALID_LIST_POSITION ? (int)selected + step : step > 0 ? 0 : count - 1;

	if (position < 0 || position >= count)
		return;
	leave_list_top(list->top);
	gtk_list_view_scroll_to(list->view, (guint)position, GTK_LIST_SCROLL_SELECT, NULL);
	activate_row(list->view, (guint)position, list);
}


void show_listed_states(GtkWidget *widget) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, list->rows);
	while (g_hash_table_iter_next(&iter, &row, NULL))
		show_row_state(list, row);
}


static void fade_section(double opacity, gpointer data) {
	ChatSection *section = data;
	GHashTableIter iter;
	gpointer bound;

	section->opacity = opacity;
	g_hash_table_iter_init(&iter, section->list->rows);
	while (g_hash_table_iter_next(&iter, &bound, NULL)) {
		GtkListItem *item = ((ChatRow *)bound)->item;
		show_opacity(section->list, gtk_list_item_get_child(item), gtk_list_item_get_position(item));
	}
	show_headers(section->list);
}


/* A section's rows change out of sight too, which changes whether it has more to show */
static void follow_section(GListModel *rooms, guint position, guint removed, guint added, ChatSection *section) {
	gboolean was_empty = g_list_model_get_n_items(rooms) + removed == added;

	if (section->fade && was_empty && added > 0) {
		fade_section(0, section);
		adw_animation_play(section->fade);
	}
	settle_soon(section->list);
}


void add_chat_section(GtkWidget *widget, GListModel *rooms, const char *title, gboolean is_always_titled) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");
	const guint FADE_MILLISECONDS = 500;
	ChatSection *section = g_new0(ChatSection, 1);

	section->rooms = g_object_ref(rooms);
	section->slice = gtk_slice_list_model_new(g_object_ref(rooms), 0, G_MAXUINT);
	section->title = title;
	section->is_always_titled = is_always_titled;
	section->list = list;
	section->opacity = 1;
	if (is_always_titled)
		section->fade = adw_timed_animation_new(GTK_WIDGET(list->view), 0, 1, FADE_MILLISECONDS,
			adw_callback_animation_target_new(fade_section, section, NULL));
	g_ptr_array_add(list->sections, section);
	g_list_store_append(list->slices, section->slice);
	g_object_unref(section->slice);
	g_signal_connect(rooms, "items-changed", G_CALLBACK(follow_section), section);
	size_sections(list);
}


OpenSection get_open_section(GtkWidget *widget) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");
	ChatSection *section = list->open_section;

	return section ? (OpenSection){section->title, count_rooms(section), section->is_always_titled} : (OpenSection){0};
}


void follow_chat_sections(GtkWidget *widget, SectionOpened opened) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");

	list->section_opened = opened;
}


void set_chat_list_compact(GtkWidget *widget) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");

	list->is_compact = TRUE;
}


void set_chat_list_searching(GtkWidget *widget, gboolean is_searching) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");

	if (list->is_searching == is_searching)
		return;
	list->is_searching = is_searching;
	list->open_section = NULL;
	size_sections(list);
	show_headers(list);
	go_to_list_top(list->top);
}


gboolean close_chat_section(GtkWidget *widget) {
	ChatList *list = g_object_get_data(G_OBJECT(widget), "chat-list");

	if (!list->open_section)
		return FALSE;
	open_section(list, NULL);
	return TRUE;
}
