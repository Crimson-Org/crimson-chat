#include "conversation/emoji-popup.h"
#include "conversation/formatting.h"
#include "conversation/labels.h"
#include "conversation/link-editor.h"
#include "conversation/mention-popup.h"
#include "conversation/table-editor.h"
#include "conversation/writing-field.h"
#include "emoji/emoji-list.h"
#include "lang/en.h"
#include "session/engine.h"
#include "spelling/spell-check.h"
#include "widgets/menu-popover.h"

struct WritingField {
	Session *session;
	MediaCache *media;
	const char *room_id;
	GtkWidget *view, *hint;
	WordPopup *people, *emoji;
	/* The other ways to send the text */
	GMenu *send_menu;
	GSimpleAction *send_action;
	const WritingEvents *events;
	gpointer data;
	/* Of the emoji button */
	const EmojiPanelEvents *emoji_events;
	gpointer emoji_data;
};


static gboolean press_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	WritingField *field) {
	GdkEvent *event = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(controller));
	gboolean is_enter = key == GDK_KEY_Return || key == GDK_KEY_KP_Enter;

	/* A key such as Enter first ends the word that an input method still puts together */
	if (!g_unichar_isprint(gdk_keyval_to_unicode(key))
		&& gtk_text_view_im_context_filter_keypress(GTK_TEXT_VIEW(field->view), event))
		return GDK_EVENT_STOP;
	if (press_word_key(field->people, key) || press_word_key(field->emoji, key)
		|| field->events->key_pressed(key, state, field->data))
		return GDK_EVENT_STOP;
	if (!is_enter || !continue_line(gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view))))
		return GDK_EVENT_PROPAGATE;
	gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(field->view),
		gtk_text_buffer_get_insert(gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view))));
	return GDK_EVENT_STOP;
}


static void break_lines(GtkTextBuffer *buffer, GtkTextView *view) {
	g_autofree char *text = read_buffer_text(buffer);

	gtk_text_view_set_wrap_mode(view, has_endless_word(text) ? GTK_WRAP_CHAR : GTK_WRAP_WORD_CHAR);
}


static void paste(GtkTextView *view, WritingField *field) {
	if (field->events->pasted(view, field->data))
		g_signal_stop_emission_by_name(view, "paste-clipboard");
}


/* While GTK scrolls smoothly, a text that grows or shrinks keeps the scroll range of its old height */
static gboolean has_old_range(GtkWidget *view) {
	GtkAdjustment *scroll = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(view));

	return (int)gtk_adjustment_get_page_size(scroll) != gtk_widget_get_height(view);
}


static void renew_range(GtkWidget *view) {
	if (has_old_range(view))
		gtk_widget_queue_allocate(view);
}


static void follow_scroll(GtkWidget *view) {
	GtkAdjustment *scroll = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(view));

	if (scroll)
		g_signal_connect_object(scroll, "value-changed", G_CALLBACK(renew_range), view, G_CONNECT_SWAPPED);
}


/* With the old range, GTK would stop short of the cursor */
static gboolean show_cursor(GtkWidget *view, GdkFrameClock *clock, gpointer data) {
	if (has_old_range(view))
		return G_SOURCE_CONTINUE;
	gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(view),
		gtk_text_buffer_get_insert(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view))));
	return G_SOURCE_REMOVE;
}


/* GTK learns how high a long text is before anything idle runs */
static gboolean start_showing_cursor(gpointer view) {
	gtk_widget_add_tick_callback(view, show_cursor, NULL, NULL);
	return G_SOURCE_REMOVE;
}


void show_cursor_soon(GtkWidget *view) {
	g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, start_showing_cursor, g_object_ref(view), g_object_unref);
}


/* GTK scrolls there by itself, but before it knows how high a long text is */
static void follow_paste(GtkTextBuffer *buffer, GdkClipboard *clipboard, GtkWidget *view) {
	show_cursor_soon(view);
}


static GMenu *create_send_menu(void) {
	GMenu *menu = g_menu_new();
	g_autoptr(GMenuItem) action = g_menu_item_new(TEXT_SEND_AS_ACTION, "composer.send-action");

	g_menu_item_set_attribute(action, "hidden-when", "s", "action-disabled");
	g_menu_append_item(menu, action);
	return menu;
}


/* What the keys do to the text, for those who do not know them */
static void add_menu(WritingField *field, GMenuModel *items) {
	g_autoptr(GMenu) menu = g_menu_new(), formatting = g_menu_new();
	g_autoptr(GMenuModel) formats = create_format_menu(-1);

	g_menu_append_submenu(formatting, TEXT_FORMATTING, formats);
	g_menu_append_section(menu, NULL, G_MENU_MODEL(formatting));
	g_menu_append_section(menu, NULL, G_MENU_MODEL(field->send_menu));
	if (items)
		g_menu_append_section(menu, NULL, items);
	gtk_text_view_set_extra_menu(GTK_TEXT_VIEW(field->view), G_MENU_MODEL(menu));
}


WritingField *create_writing_field(Session *session, MediaCache *media, const char *room_id, GMenuModel *items,
	const WritingEvents *events, gpointer data) {
	WritingField *field = g_new0(WritingField, 1);
	GtkEventController *keys = gtk_event_controller_key_new();

	field->session = session;
	field->media = media;
	field->room_id = room_id;
	field->events = events;
	field->data = data;
	field->send_menu = create_send_menu();
	field->view = create_wavy_text();
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view));
	gtk_accessible_update_property(GTK_ACCESSIBLE(field->view), GTK_ACCESSIBLE_PROPERTY_LABEL, TEXT_MESSAGE_HINT, -1);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(field->view), GTK_WRAP_WORD_CHAR);
	g_signal_connect(field->view, "notify::vadjustment", G_CALLBACK(follow_scroll), NULL);
	/* The text outlives the field while something is pasted */
	g_signal_connect_object(buffer, "changed", G_CALLBACK(break_lines), field->view, 0);
	g_signal_connect_object(buffer, "paste-done", G_CALLBACK(follow_paste), field->view, 0);
	gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(field->view), FALSE);
	field->people = create_mention_popup(session, GTK_TEXT_VIEW(field->view), room_id);
	field->emoji = create_emoji_popup(session, media, GTK_TEXT_VIEW(field->view), room_id);
	add_menu(field, items);
	add_spell_check(CRIMSON_WAVY_TEXT(field->view));
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_key), field);
	gtk_widget_add_controller(field->view, keys);
	add_format_keys(field->view);
	g_signal_connect(field->view, "paste-clipboard", G_CALLBACK(paste), field);
	return field;
}


void free_writing_field(WritingField *field) {
	free_word_popup(field->people);
	free_word_popup(field->emoji);
	g_object_unref(field->send_menu);
	g_free(field);
}


GtkWidget *get_writing_view(WritingField *field) {
	return field->view;
}


static void show_hint(GtkTextBuffer *buffer, GtkWidget *hint) {
	gtk_widget_set_visible(hint, gtk_text_buffer_get_char_count(buffer) == 0);
}


/* A text view has no hint of its own */
GtkWidget *cover_with_hint(WritingField *field, GtkWidget *child) {
	GtkWidget *overlay = gtk_overlay_new();
	GtkTextView *view = GTK_TEXT_VIEW(field->view);
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);

	field->hint = gtk_label_new(TEXT_MESSAGE_HINT);
	gtk_widget_add_css_class(field->hint, "writing-hint");
	gtk_widget_set_can_target(field->hint, FALSE);
	gtk_widget_set_halign(field->hint, GTK_ALIGN_START);
	gtk_widget_set_valign(field->hint, GTK_ALIGN_START);
	gtk_widget_set_margin_start(field->hint, gtk_text_view_get_left_margin(view));
	gtk_widget_set_margin_top(field->hint, gtk_text_view_get_top_margin(view));
	g_signal_connect_object(buffer, "changed", G_CALLBACK(show_hint), field->hint, 0);
	show_hint(buffer, field->hint);
	gtk_overlay_set_child(GTK_OVERLAY(overlay), child);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), field->hint);
	return overlay;
}


void set_writing_hint(WritingField *field, const char *hint) {
	gtk_label_set_text(GTK_LABEL(field->hint), hint);
}


void offer_action(WritingField *field, gboolean is_offered) {
	g_autofree char *text = read_buffer_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view)));
	g_autofree char *action = action_write(text);

	g_simple_action_set_enabled(field->send_action, is_offered && action);
}


static void send_action(GSimpleAction *simple, GVariant *parameter, gpointer data) {
	WritingField *field = data;
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view));

	finish_formatting(buffer);
	g_autofree char *text = read_buffer_text(buffer), *action = action_write(text);
	if (!action)
		return;
	gtk_text_buffer_set_text(buffer, action, -1);
	gtk_widget_activate_action(field->view, "composer.send", NULL);
}


/* The menu stands beside the button and never over it */
static void ask_how_to_send(GtkWidget *send, double x, double y, gpointer data) {
	WritingField *field = data;
	GtkPositionType side = find_roomy_side(send, y);
	GtkWidget *popover;

	if (!g_action_get_enabled(G_ACTION(field->send_action)))
		return;
	popover = create_menu_popover(field->send_menu);
	gtk_popover_set_position(GTK_POPOVER(popover), side);
	open_popover_at(popover, send, x, side == GTK_POS_TOP ? 0 : gtk_widget_get_height(send));
}


void add_send_menu(WritingField *field, GtkWidget *send) {
	follow_menu_presses(send, ask_how_to_send, field);
}


void offer_words(WritingField *field) {
	follow_word_text(field->people);
	follow_word_text(field->emoji);
}


void hide_offers(WritingField *field) {
	hide_words(field->people);
	hide_words(field->emoji);
}


static void format_text(GSimpleAction *action, GVariant *name, gpointer data) {
	WritingField *field = data;
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view));

	apply_format(buffer, g_variant_get_string(name, NULL));
	gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(field->view), gtk_text_buffer_get_insert(buffer));
}


static void write_link(GSimpleAction *action, GVariant *parameter, gpointer data) {
	WritingField *field = data;

	open_link_editor(field->view, gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view)));
}


static void write_table(GSimpleAction *action, GVariant *parameter, gpointer data) {
	WritingField *field = data;

	open_table_editor(field->view, gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view)));
}


void add_writing_actions(WritingField *field, GActionMap *actions) {
	static const GActionEntry ACTIONS[] = {
		{"format", format_text, "s", NULL, NULL, {0}},
		{"write-link", write_link, NULL, NULL, NULL, {0}},
		{"write-table", write_table, NULL, NULL, NULL, {0}},
		{"send-action", send_action, NULL, NULL, NULL, {0}},
	};

	g_action_map_add_action_entries(actions, ACTIONS, G_N_ELEMENTS(ACTIONS), field);
	field->send_action = G_SIMPLE_ACTION(g_action_map_lookup_action(actions, "send-action"));
}


void write_at_cursor(WritingField *field, const char *text) {
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->view));

	gtk_text_buffer_begin_user_action(buffer);
	gtk_text_buffer_delete_selection(buffer, TRUE, TRUE);
	gtk_text_buffer_insert_at_cursor(buffer, text, -1);
	gtk_text_buffer_end_user_action(buffer);
}


static gboolean focus_view(gpointer view) {
	gtk_widget_grab_focus(view);
	return G_SOURCE_REMOVE;
}


/* GTK gives the keyboard to the button once every handler of the closing has run */
static void leave_popover(GtkPopover *popover, WritingField *field) {
	g_idle_add_full(G_PRIORITY_HIGH_IDLE, focus_view, g_object_ref(field->view), g_object_unref);
}


void return_keyboard(WritingField *field, GtkPopover *popover) {
	g_signal_connect(popover, "closed", G_CALLBACK(leave_popover), field);
}


static void open_emoji(GtkMenuButton *button, gpointer data) {
	WritingField *field = data;

	if (!gtk_menu_button_get_popover(button)) {
		GtkWidget *panel = create_emoji_panel(field->session, field->media, field->room_id, field->view,
			field->emoji_events, field->emoji_data);
		return_keyboard(field, GTK_POPOVER(panel));
		gtk_menu_button_set_popover(button, panel);
	}
	place_emoji_panel(GTK_WIDGET(gtk_menu_button_get_popover(button)), GTK_WIDGET(button),
		&(GdkRectangle){0, 0, gtk_widget_get_width(GTK_WIDGET(button)), gtk_widget_get_height(GTK_WIDGET(button))});
}


GtkWidget *create_emoji_button(WritingField *field, const EmojiPanelEvents *events, gpointer data) {
	GtkWidget *button = gtk_menu_button_new();

	field->emoji_events = events;
	field->emoji_data = data;
	start_emoji_list();
	gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "face-smile-symbolic");
	gtk_menu_button_set_create_popup_func(GTK_MENU_BUTTON(button), open_emoji, field, NULL);
	gtk_widget_set_tooltip_text(button, TEXT_EMOJI);
	gtk_widget_add_css_class(button, "flat");
	return button;
}
