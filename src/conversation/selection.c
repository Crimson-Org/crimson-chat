#include <adwaita.h>

#include "conversation/delete-messages.h"
#include "conversation/message-row.h"
#include "conversation/selection.h"
#include "lang/en.h"
#include "widgets/menu-popover.h"

struct MessageSelection {
	Session *session;
	GtkWidget *view, *bar, *forward, *delete;
	/* The text of a message that was clicked last, whose selected words a click elsewhere clears, or NULL */
	GtkLabel *clicked_text;
	/* What the bar and the menu do, which is off while it cannot be done with every message */
	GActionGroup *actions;
	void (*changed)(gpointer data);
	gpointer data;
	/* By the ID of the message, which stays the same once the server has it */
	GHashTable *ids;
	/* The message a drag began at, or NULL, and what was selected before it */
	char *start_id;
	GHashTable *ids_before;
	/* The drag selects what it passes, or leaves it out when it began at a selected message */
	gboolean is_adding, is_dragging;
	double start_x, start_y, pointer_y;
	guint scroll_tick;
};


static GHashTable *copy_ids(GHashTable *ids) {
	GHashTable *copy = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	GHashTableIter iter;
	gpointer id;

	g_hash_table_iter_init(&iter, ids);
	while (g_hash_table_iter_next(&iter, &id, NULL))
		g_hash_table_add(copy, g_strdup(id));
	return copy;
}


/* Only what the server has, or refused, since a message on its way cannot be changed */
static gboolean is_selectable(CrimsonMessage *message) {
	return is_bubble(message) && (*message->event_id || message->failed);
}


static GPtrArray *list_selected(MessageSelection *selection) {
	GPtrArray *selected = g_ptr_array_new_with_free_func(g_object_unref);
	GListModel *messages = G_LIST_MODEL(selection->session->messages);
	CrimsonMessage *message;

	for (guint index = 0; (message = g_list_model_get_item(messages, index)); index++) {
		if (is_selectable(message) && g_hash_table_contains(selection->ids, message->id))
			g_ptr_array_add(selected, message);
		else
			g_object_unref(message);
	}
	return selected;
}


static void allow_action(MessageSelection *selection, const char *name, gboolean is_allowed) {
	g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(selection->actions), name)),
		is_allowed);
}


static void show_selection(MessageSelection *selection) {
	g_autoptr(GPtrArray) selected = list_selected(selection);
	g_autofree char *forward = g_strdup_printf(TEXT_FORWARD_COUNT, selected->len);
	g_autofree char *delete = g_strdup_printf(TEXT_DELETE_COUNT, selected->len);
	gboolean has_text = FALSE, can_forward = !selection->session->previewed_room, can_delete = TRUE;

	for (guint index = 0; index < selected->len; index++) {
		CrimsonMessage *message = selected->pdata[index];
		has_text |= *message->text != '\0';
		can_forward &= !message->failed && !message->is_live_place;
		can_delete &= can_delete_message(selection->session, message);
	}
	/* The bar stays as it was while it fades out */
	if (selected->len > 0) {
		gtk_button_set_label(GTK_BUTTON(selection->forward), forward);
		gtk_button_set_label(GTK_BUTTON(selection->delete), delete);
		allow_action(selection, "copy", has_text);
		allow_action(selection, "forward", can_forward);
		allow_action(selection, "delete", can_delete);
		gtk_widget_set_tooltip_text(selection->delete, can_delete ? NULL : TEXT_DELETE_NOT_ALLOWED);
	}
	selection->changed(selection->data);
}


static guint find_position(MessageSelection *selection, const char *id) {
	GListModel *messages = G_LIST_MODEL(selection->session->messages);
	guint count = g_list_model_get_n_items(messages);

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index);
		if (g_str_equal(message->id, id))
			return index;
	}
	return count;
}


/* The message under the pointer, or at the edge the pointer went past */
static CrimsonMessage *find_message_under(MessageSelection *selection) {
	double lowest = gtk_widget_get_height(selection->view) - 1;

	return find_message_at(selection->view, CLAMP(selection->pointer_y, 0, lowest));
}


/* The drag covers every message between its start and the pointer, and gives back what it no longer covers */
static void select_dragged(MessageSelection *selection) {
	GListModel *messages = G_LIST_MODEL(selection->session->messages);
	CrimsonMessage *end = find_message_under(selection);
	guint from = find_position(selection, selection->start_id);
	guint to = end ? find_position(selection, end->id) : from;

	if (from == g_list_model_get_n_items(messages))
		return;
	g_hash_table_destroy(selection->ids);
	selection->ids = copy_ids(selection->ids_before);
	for (guint index = MIN(from, to); index <= MAX(from, to); index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index);
		if (!is_selectable(message))
			continue;
		if (selection->is_adding)
			g_hash_table_add(selection->ids, g_strdup(message->id));
		else
			g_hash_table_remove(selection->ids, message->id);
	}
	show_selection(selection);
}


/* The chat scrolls while a drag is held at its edge, faster the further out */
static gboolean scroll_at_edge(GtkWidget *view, GdkFrameClock *clock, gpointer data) {
	const double EDGE = 32, SPEED = 0.25;
	MessageSelection *selection = data;
	GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(view));
	double above = selection->pointer_y - EDGE;
	double below = selection->pointer_y - (gtk_widget_get_height(view) - EDGE);
	double before = gtk_adjustment_get_value(adjustment);

	gtk_adjustment_set_value(adjustment, before + SPEED * (above < 0 ? above : below > 0 ? below : 0));
	if (gtk_adjustment_get_value(adjustment) != before)
		select_dragged(selection);
	return G_SOURCE_CONTINUE;
}


static void unselect_text(MessageSelection *selection) {
	if (selection->clicked_text)
		gtk_label_select_region(selection->clicked_text, 0, 0);
}


static void unselect_left_text(gpointer label) {
	gtk_label_select_region(label, 0, 0);
	g_object_unref(label);
}


/* A click on text focuses it, and one in a field takes the focus away, while a menu only borrows it. A middle click
 * takes the focus before it pastes the selected words, so they stay until it is done */
static void follow_focus(GtkRoot *root, GParamSpec *spec, MessageSelection *selection) {
	GtkWidget *focus = gtk_root_get_focus(root);
	gboolean is_text = GTK_IS_LABEL(focus) && gtk_widget_is_ancestor(focus, selection->view);

	if (focus == GTK_WIDGET(selection->clicked_text) || (focus && gtk_widget_get_native(focus) != GTK_NATIVE(root)))
		return;
	if (selection->clicked_text)
		g_idle_add_once(unselect_left_text, g_object_ref(selection->clicked_text));
	g_set_weak_pointer(&selection->clicked_text, is_text ? GTK_LABEL(focus) : NULL);
}


static void watch_focus(GtkWidget *view, MessageSelection *selection) {
	g_signal_connect(gtk_widget_get_root(view), "notify::focus-widget", G_CALLBACK(follow_focus), selection);
}


static void stop_watching_focus(GtkWidget *view, MessageSelection *selection) {
	g_signal_handlers_disconnect_by_data(gtk_widget_get_root(view), selection);
}


/* What the press began, such as a selection of text or a click on a link, ends without effect */
static void cancel_press(MessageSelection *selection) {
	GtkWidget *widget = gtk_widget_pick(selection->view, selection->start_x, selection->start_y, GTK_PICK_DEFAULT);

	for (; widget && widget != selection->view; widget = gtk_widget_get_parent(widget)) {
		g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(widget);
		guint count = g_list_model_get_n_items(controllers);
		for (guint index = 0; index < count; index++) {
			g_autoptr(GtkEventController) controller = g_list_model_get_item(controllers, index);
			if (GTK_IS_GESTURE(controller))
				gtk_event_controller_reset(controller);
		}
	}
	unselect_text(selection);
}


static void start_dragging(MessageSelection *selection) {
	cancel_press(selection);
	selection->is_dragging = TRUE;
	g_clear_pointer(&selection->ids_before, g_hash_table_destroy);
	selection->ids_before = copy_ids(selection->ids);
	selection->is_adding = !g_hash_table_contains(selection->ids, selection->start_id);
	selection->scroll_tick = gtk_widget_add_tick_callback(selection->view, scroll_at_edge, selection, NULL);
	select_dragged(selection);
}


static void stop_dragging(MessageSelection *selection) {
	if (selection->scroll_tick)
		gtk_widget_remove_tick_callback(selection->view, selection->scroll_tick);
	selection->scroll_tick = 0;
	selection->is_dragging = FALSE;
	g_clear_pointer(&selection->start_id, g_free);
}


static graphene_point_t find_pointer(MessageSelection *selection, GdkEvent *event) {
	GtkNative *native = gtk_widget_get_native(selection->view);
	graphene_point_t point = GRAPHENE_POINT_INIT_ZERO;
	double x = 0, y = 0, surface_x, surface_y;

	gdk_event_get_position(event, &x, &y);
	gtk_native_get_surface_transform(native, &surface_x, &surface_y);
	if (!gtk_widget_compute_point(GTK_WIDGET(native), selection->view,
		&GRAPHENE_POINT_INIT((float)(x - surface_x), (float)(y - surface_y)), &point))
		return GRAPHENE_POINT_INIT_ZERO;
	return point;
}


static gboolean press(MessageSelection *selection, GdkEvent *event) {
	graphene_point_t point = find_pointer(selection, event);

	stop_dragging(selection);
	selection->start_x = point.x;
	selection->start_y = selection->pointer_y = point.y;
	if (gtk_widget_pick(selection->view, point.x, point.y, GTK_PICK_DEFAULT) != GTK_WIDGET(selection->clicked_text))
		unselect_text(selection);
	CrimsonMessage *start = find_message_under(selection);
	if (!start)
		return GDK_EVENT_PROPAGATE;
	selection->start_id = g_strdup(start->id);
	if (g_hash_table_size(selection->ids) == 0)
		return GDK_EVENT_PROPAGATE;
	start_dragging(selection);
	return GDK_EVENT_STOP;
}


/* A drag inside one message selects its text, and one that leaves it selects messages */
static gboolean move(MessageSelection *selection, GdkEvent *event) {
	if (!selection->start_id)
		return GDK_EVENT_PROPAGATE;
	selection->pointer_y = find_pointer(selection, event).y;
	CrimsonMessage *under = find_message_under(selection);

	if (selection->is_dragging)
		select_dragged(selection);
	else if (under && !g_str_equal(under->id, selection->start_id))
		start_dragging(selection);
	return selection->is_dragging;
}


static gboolean release(MessageSelection *selection) {
	gboolean was_dragging = selection->is_dragging;

	stop_dragging(selection);
	return was_dragging;
}


/* A label takes the mouse for its text with the press, which ends every gesture around it, so the drag follows the
 * events themselves. Without the button, its release was lost, such as to another window */
static gboolean follow_mouse(GtkEventControllerLegacy *controller, GdkEvent *event, MessageSelection *selection) {
	GdkDevice *device = gdk_event_get_device(event);
	GdkEventType type = gdk_event_get_event_type(event);
	gboolean is_primary = (type == GDK_BUTTON_PRESS || type == GDK_BUTTON_RELEASE)
		&& gdk_button_event_get_button(event) == GDK_BUTTON_PRIMARY;

	if (!device || gdk_device_get_source(device) == GDK_SOURCE_TOUCHSCREEN)
		return GDK_EVENT_PROPAGATE;
	if (type == GDK_BUTTON_PRESS && is_primary)
		return press(selection, event);
	if (type == GDK_MOTION_NOTIFY && (gdk_event_get_modifier_state(event) & GDK_BUTTON1_MASK))
		return move(selection, event);
	if (is_primary || type == GDK_MOTION_NOTIFY)
		return release(selection);
	return GDK_EVENT_PROPAGATE;
}


/* A finger scrolls the chat when it drags, so only its tap selects */
static void begin_tap(GtkGestureClick *gesture, int presses, double x, double y, MessageSelection *selection) {
	if (g_hash_table_size(selection->ids) > 0)
		gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}


static void end_tap(GtkGestureClick *gesture, int presses, double x, double y, MessageSelection *selection) {
	CrimsonMessage *message = find_message_at(selection->view, y);

	if (g_hash_table_size(selection->ids) == 0 || !message || !is_selectable(message))
		return;
	if (!g_hash_table_remove(selection->ids, message->id))
		g_hash_table_add(selection->ids, g_strdup(message->id));
	show_selection(selection);
}


static void add_gestures(MessageSelection *selection) {
	GtkEventController *mouse = gtk_event_controller_legacy_new();
	GtkGesture *tap = gtk_gesture_click_new();

	gtk_event_controller_set_propagation_phase(mouse, GTK_PHASE_CAPTURE);
	g_signal_connect(mouse, "event", G_CALLBACK(follow_mouse), selection);
	gtk_widget_add_controller(selection->view, mouse);
	gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(tap), TRUE);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(tap), GTK_PHASE_CAPTURE);
	g_signal_connect(tap, "pressed", G_CALLBACK(begin_tap), selection);
	g_signal_connect(tap, "released", G_CALLBACK(end_tap), selection);
	gtk_widget_add_controller(selection->view, GTK_EVENT_CONTROLLER(tap));
}


static void select_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MessageSelection *selection = data;

	unselect_text(selection);
	g_hash_table_add(selection->ids, g_variant_dup_string(parameter, NULL));
	show_selection(selection);
}


static void clear_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	clear_selection(data);
}


/* Messages of more than one person say who wrote each */
static void copy_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MessageSelection *selection = data;
	g_autoptr(GPtrArray) selected = list_selected(selection);
	g_autoptr(GString) text = g_string_new(NULL);
	gboolean names_senders = FALSE;

	for (guint index = 1; index < selected->len; index++)
		names_senders |= !g_str_equal(((CrimsonMessage *)selected->pdata[index])->sender_id,
			((CrimsonMessage *)selected->pdata[0])->sender_id);
	for (guint index = 0; index < selected->len; index++) {
		CrimsonMessage *message = selected->pdata[index];
		if (!*message->text)
			continue;
		if (text->len > 0)
			g_string_append_c(text, '\n');
		if (names_senders)
			g_string_append_printf(text, "%s: ", message->sender);
		g_string_append(text, message->text);
	}
	gdk_clipboard_set_text(gtk_widget_get_clipboard(selection->view), text->str);
	clear_selection(selection);
}


static void forward_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MessageSelection *selection = data;
	g_autoptr(GPtrArray) selected = list_selected(selection);
	g_autoptr(GStrvBuilder) event_ids = g_strv_builder_new();

	for (guint index = 0; index < selected->len; index++)
		g_strv_builder_add(event_ids, ((CrimsonMessage *)selected->pdata[index])->event_id);
	g_auto(GStrv) ids = g_strv_builder_end(event_ids);
	gtk_widget_activate_action(selection->bar, "win.forward", "^as", ids);
}


static void finish_delete(gpointer data) {
	clear_selection(data);
}


static void delete_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MessageSelection *selection = data;
	g_autoptr(GPtrArray) selected = list_selected(selection);

	ask_to_delete(selection->bar, selection->session, selected, finish_delete, selection);
}


static GtkWidget *create_button(const char *label, const char *action) {
	GtkWidget *button = gtk_button_new_with_label(label);

	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), action);
	return button;
}


static void create_bar(MessageSelection *selection) {
	selection->bar = adw_header_bar_new();
	selection->forward = create_button(TEXT_FORWARD, "selection.forward");
	selection->delete = create_button(TEXT_DELETE, "selection.delete");
	gtk_widget_add_css_class(selection->delete, "destructive-action");
	/* The buttons say how many messages they act on, so the bar has no title */
	adw_header_bar_set_show_title(ADW_HEADER_BAR(selection->bar), FALSE);
	/* Cancel takes the place of the window buttons, which would leave no room for the words in a narrow window */
	adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(selection->bar), FALSE);
	adw_header_bar_pack_start(ADW_HEADER_BAR(selection->bar), selection->forward);
	adw_header_bar_pack_start(ADW_HEADER_BAR(selection->bar), selection->delete);
	adw_header_bar_pack_end(ADW_HEADER_BAR(selection->bar), create_button(TEXT_CANCEL, "selection.clear"));
	gtk_widget_add_css_class(selection->bar, "title-bar");
}


static void add_actions(MessageSelection *selection) {
	static const GActionEntry ENTRIES[] = {
		{"select", select_action, "s", NULL, NULL, {0}},
		{"copy", copy_action, NULL, NULL, NULL, {0}},
		{"forward", forward_action, NULL, NULL, NULL, {0}},
		{"delete", delete_action, NULL, NULL, NULL, {0}},
		{"clear", clear_action, NULL, NULL, NULL, {0}},
	};
	GSimpleActionGroup *actions = g_simple_action_group_new();

	g_action_map_add_action_entries(G_ACTION_MAP(actions), ENTRIES, G_N_ELEMENTS(ENTRIES), selection);
	selection->actions = G_ACTION_GROUP(actions);
	gtk_widget_insert_action_group(selection->view, "selection", selection->actions);
	gtk_widget_insert_action_group(selection->bar, "selection", selection->actions);
}


void open_selection_menu(MessageSelection *selection, GtkWidget *widget, double x, double y) {
	g_autoptr(GMenu) menu = g_menu_new();

	g_menu_append(menu, TEXT_COPY_SELECTED, "selection.copy");
	g_menu_append(menu, TEXT_FORWARD_SELECTED, "selection.forward");
	g_menu_append(menu, TEXT_DELETE_SELECTED, "selection.delete");
	g_menu_append(menu, TEXT_CLEAR_SELECTION, "selection.clear");
	open_popover_at(create_menu_popover(menu), widget, x, y);
}


MessageSelection *create_message_selection(Session *session, GtkWidget *view, void (*changed)(gpointer data), gpointer data) {
	MessageSelection *selection = g_new0(MessageSelection, 1);

	selection->session = session;
	selection->view = view;
	selection->changed = changed;
	selection->data = data;
	selection->ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	create_bar(selection);
	add_actions(selection);
	add_gestures(selection);
	g_signal_connect(view, "realize", G_CALLBACK(watch_focus), selection);
	g_signal_connect(view, "unrealize", G_CALLBACK(stop_watching_focus), selection);
	return selection;
}


void free_message_selection(MessageSelection *selection) {
	g_clear_weak_pointer(&selection->clicked_text);
	g_hash_table_destroy(selection->ids);
	g_clear_pointer(&selection->ids_before, g_hash_table_destroy);
	g_object_unref(selection->actions);
	g_free(selection->start_id);
	g_free(selection);
}


GtkWidget *get_selection_bar(MessageSelection *selection) {
	return selection->bar;
}


GHashTable *get_selected_messages(MessageSelection *selection) {
	return selection->ids;
}


void clear_selection(MessageSelection *selection) {
	stop_dragging(selection);
	if (g_hash_table_size(selection->ids) == 0)
		return;
	g_hash_table_remove_all(selection->ids);
	show_selection(selection);
}


void refresh_selection(MessageSelection *selection) {
	if (g_hash_table_size(selection->ids) == 0)
		return;
	g_autoptr(GPtrArray) selected = list_selected(selection);

	g_hash_table_remove_all(selection->ids);
	for (guint index = 0; index < selected->len; index++)
		g_hash_table_add(selection->ids, g_strdup(((CrimsonMessage *)selected->pdata[index])->id));
	show_selection(selection);
}
