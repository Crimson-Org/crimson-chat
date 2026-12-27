#include <adwaita.h>

#include "common/storage/key-store.h"
#include "common/text/numbers.h"
#include "common/widgets/smooth-scroll.h"
#include "common/widgets/toasts.h"
#include "common/window/window-geometry.h"
#include "conversation/attachments.h"
#include "conversation/formatting.h"
#include "conversation/long-editor.h"
#include "conversation/message-text.h"
#include "conversation/writing-field.h"
#include "lang/en.h"
#include "session/engine.h"
#include "widgets/text-scroll.h"
#include "widgets/window-focus.h"

#define STATE_FILE "message-window.ini"

typedef struct {
	Session *session;
	MediaCache *media;
	char *room_id, *thread_id;
	/* The message this one answers, or replaces when is_edit, or NULL */
	CrimsonMessage *target;
	gboolean is_edit, is_encrypted, is_previewing;
	/* The user left the chat, so nothing can go there */
	gboolean is_stranded;
	/* Its own window, and the one of the chat, where links open */
	GtkWindow *window, *chat_window;
	WritingField *field;
	GtkTextBuffer *buffer;
	GSimpleActionGroup *actions;
	const LongEditorEvents *events;
	gpointer data;
	/* The text and its preview */
	GtkWidget *pages, *preview_button, *preview_label, *formats;
	AdwWindowTitle *title;
	char *title_text;
	AdwBanner *stranded;
	/* The bar with how much more fits, which shows once the message is nearly full */
	AdwToolbarView *bars;
	GtkLabel *length;
	AdwToastOverlay *toasts;
	MessageText *preview;
} LongEditor;

/* One for each chat or thread that has a window */
static GSList *editors;


static LongEditor *get_editor(GtkWindow *window) {
	return g_object_get_data(G_OBJECT(window), "long-editor");
}


static ChatAddress get_address(const LongEditor *editor) {
	return (ChatAddress){editor->room_id, editor->thread_id};
}


static char *read_message(LongEditor *editor) {
	return g_strstrip(read_buffer_text(editor->buffer));
}


/* The number is an estimate, so it has no more than two digits that count */
static char *round_letters(gint64 count) {
	gint64 step = 1;

	while (count / step >= 100)
		step *= 10;
	return format_count((guint64)(count / step * step));
}


static void show_length(LongEditor *editor, const char *message, gint64 left) {
	const int NEARLY_FULL = 5;
	gboolean is_too_long = left < 0;
	g_autofree char *letters = round_letters(ABS(left));
	g_autofree char *text = g_strdup_printf(is_too_long ? TEXT_LETTERS_TOO_MANY((gulong)-left)
		: TEXT_LETTERS_LEFT((gulong)left), letters);

	adw_toolbar_view_set_reveal_bottom_bars(editor->bars, left < g_utf8_strlen(message, -1) / NEARLY_FULL);
	gtk_label_set_text(editor->length, text);
	if (is_too_long)
		gtk_widget_add_css_class(GTK_WIDGET(editor->length), "error");
	else
		gtk_widget_remove_css_class(GTK_WIDGET(editor->length), "error");
}


/* The title, the button and the row of tools all tell whether this is the text or its preview */
static void show_state(LongEditor *editor) {
	gtk_revealer_set_reveal_child(GTK_REVEALER(editor->formats), !editor->is_previewing);
	gtk_stack_set_visible_child_name(GTK_STACK(editor->preview_label), editor->is_previewing ? "edit" : "preview");
	adw_window_title_set_title(editor->title, editor->is_previewing ? TEXT_PREVIEW_MESSAGE : editor->title_text);
}


static void show_text(LongEditor *editor) {
	editor->is_previewing = FALSE;
	show_state(editor);
	gtk_stack_set_visible_child_name(GTK_STACK(editor->pages), "text");
}


/* The user can only send what is there and fits */
static void show_choices(LongEditor *editor) {
	g_autofree char *message = read_message(editor);
	/* Only the open chat tells when it becomes encrypted */
	if (g_strcmp0(editor->session->open_room_id, editor->room_id) == 0)
		editor->is_encrypted = editor->session->is_open_encrypted;
	GAction *send = g_action_map_lookup_action(G_ACTION_MAP(editor->actions), "send");
	gint64 left = message_count_left(message, editor->is_edit, editor->is_encrypted);
	gboolean can_send = message[0] != 0 && left >= 0 && !editor->is_stranded;

	show_length(editor, message, left);
	g_simple_action_set_enabled(G_SIMPLE_ACTION(send), can_send);
	offer_action(editor->field, can_send && !editor->is_edit);
	gtk_widget_set_sensitive(editor->preview_button, message[0] != 0);
	if (!message[0] && editor->is_previewing)
		show_text(editor);
}


static void follow_text(GtkWindow *window) {
	LongEditor *editor = get_editor(window);
	g_autofree char *text = read_buffer_text(editor->buffer);

	show_choices(editor);
	offer_words(editor->field);
	set_typing(editor->session, editor->room_id, text[0] != 0);
	keep_window_draft(editor->session, get_address(editor),
		&(Draft){.text = text, .target = editor->target, .is_edit = editor->is_edit});
}


/* The preview shows once it is there, so nothing empty shows before it. Another window may have asked for this one */
static void show_preview(GtkWindow *window) {
	LongEditor *editor = get_editor(window);
	g_autoptr(CrimsonMessage) message = g_list_model_get_item(G_LIST_MODEL(editor->session->message_preview), 0);
	g_autofree char *text = read_message(editor);

	if (!message || !editor->is_previewing || g_strcmp0(editor->session->previewed_text, text) != 0)
		return;
	show_message_text(editor->preview, message);
	gtk_stack_set_visible_child_name(GTK_STACK(editor->pages), "preview");
}


static void switch_preview(GtkButton *button, LongEditor *editor) {
	if (editor->is_previewing) {
		show_text(editor);
		gtk_widget_grab_focus(get_writing_view(editor->field));
		return;
	}
	finish_formatting(editor->buffer);
	g_autofree char *text = read_message(editor);
	editor->is_previewing = TRUE;
	show_state(editor);
	preview_message(editor->session, editor->room_id, text);
}


/* The size of the last one that closed is the size of the next */
static void keep_size(GtkWindow *window) {
	g_autofree char *path = get_state_file_path(STATE_FILE);
	g_autoptr(GKeyFile) file = g_key_file_new();
	WindowGeometry geometry;

	read_window_geometry(window, &geometry);
	store_window_geometry(file, &geometry);
	save_key_file(file, path);
}


static void apply_size(GtkWindow *window) {
	const int WIDTH = 680, HEIGHT = 640;
	g_autofree char *path = get_state_file_path(STATE_FILE);
	g_autoptr(GKeyFile) file = load_key_file(path, G_KEY_FILE_NONE);
	WindowGeometry geometry;

	load_window_geometry(file, &geometry, WIDTH, HEIGHT);
	apply_window_geometry(window, &geometry);
}


static void end_editor(LongEditor *editor) {
	keep_size(editor->window);
	editors = g_slist_remove(editors, editor);
	set_typing(editor->session, editor->room_id, FALSE);
}


static gboolean close_editor(GtkWindow *window, LongEditor *editor) {
	end_editor(editor);
	leave_window(editor->session, get_address(editor));
	return GDK_EVENT_PROPAGATE;
}


static void send_message(GSimpleAction *action, GVariant *parameter, gpointer data) {
	LongEditor *editor = data;
	ChatAddress address = get_address(editor);

	finish_formatting(editor->buffer);
	g_autofree char *text = read_message(editor);
	const char *about = editor->target ? editor->target->event_id : NULL;
	end_editor(editor);
	keep_window_draft(editor->session, address, &(Draft){.text = ""});
	send_pending_draft(editor->session);
	if (editor->is_edit)
		edit_message(editor->session, address, about, text);
	else
		send_text(editor->session, address, text, about);
	editor->events->sent(address, editor->data);
	gtk_window_destroy(editor->window);
}


/* Enter only makes a new line here, whatever it does in the message field */
static gboolean press_key(guint key, GdkModifierType state, gpointer data) {
	LongEditor *editor = data;
	gboolean is_enter = key == GDK_KEY_Return || key == GDK_KEY_KP_Enter;

	if (!is_enter || !(state & GDK_CONTROL_MASK))
		return FALSE;
	g_action_group_activate_action(G_ACTION_GROUP(editor->actions), "send", NULL);
	return TRUE;
}


/* The window has no place for files, so it says where they are */
static void tell_of_files(GSimpleAction *action, GVariant *parameter, gpointer data) {
	LongEditor *editor = data;

	adw_toast_overlay_add_toast(editor->toasts, create_message_toast(TEXT_FILE_IN_BOX));
}


static void show_toast_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	LongEditor *editor = data;

	adw_toast_overlay_add_toast(editor->toasts, create_message_toast(g_variant_get_string(parameter, NULL)));
}


static void open_link_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	LongEditor *editor = data;

	if (!editor->chat_window)
		return;
	gtk_window_present(editor->chat_window);
	g_action_group_activate_action(G_ACTION_GROUP(editor->chat_window), "open-link", parameter);
}


static gboolean take_pasted(GtkTextView *view, gpointer data) {
	LongEditor *editor = data;

	return editor->events->pasted(view, get_address(editor), editor->data);
}


static gboolean take_dropped(GtkDropTarget *target, const GValue *files, double x, double y, gpointer data) {
	LongEditor *editor = data;

	if (!editor->events->dropped(g_value_get_boxed(files), get_address(editor), editor->data))
		return FALSE;
	tell_of_files(NULL, NULL, editor);
	return TRUE;
}


static void insert_emoji(GtkWidget *panel, const char *emoji, gpointer data) {
	LongEditor *editor = data;

	write_at_cursor(editor->field, emoji);
}


static GtkWidget *create_heading_button(LongEditor *editor) {
	GtkWidget *button = gtk_menu_button_new();
	g_autoptr(GMenuModel) headings = create_format_menu(FORMAT_HEADINGS);

	gtk_menu_button_set_label(GTK_MENU_BUTTON(button), "Aa");
	gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), headings);
	gtk_widget_set_tooltip_text(button, TEXT_HEADINGS);
	gtk_widget_add_css_class(button, "flat");
	return_keyboard(editor->field, gtk_menu_button_get_popover(GTK_MENU_BUTTON(button)));
	return button;
}


/* The buttons never take the keyboard, so what is selected stays so. Those of one group stand close together, and the last
 * groups go on a second line in a narrow window */
static GtkWidget *create_format_bar(LongEditor *editor) {
	static const EmojiPanelEvents EMOJI_EVENTS = {insert_emoji, NULL, NULL};
	const int GROUP_GAP = 12;
	GtkWidget *bar = adw_wrap_box_new(), *group = NULL;
	GtkWidget *revealer = gtk_revealer_new();
	guint count;
	const Format *formats = list_formats(&count);

	adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(bar), GROUP_GAP);
	adw_wrap_box_set_align(ADW_WRAP_BOX(bar), 0.5);
	adw_wrap_box_append(ADW_WRAP_BOX(bar), create_heading_button(editor));
	for (guint index = 0; index < count; index++) {
		if (!formats[index].icon)
			continue;
		if (!group || formats[index].group != formats[index - 1].group) {
			group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
			adw_wrap_box_append(ADW_WRAP_BOX(bar), group);
		}
		GtkWidget *button = gtk_button_new_from_icon_name(formats[index].icon);
		gtk_actionable_set_detailed_action_name(GTK_ACTIONABLE(button), formats[index].action);
		gtk_widget_set_tooltip_text(button, _(formats[index].label));
		gtk_widget_set_focus_on_click(button, FALSE);
		gtk_box_append(GTK_BOX(group), button);
	}
	adw_wrap_box_append(ADW_WRAP_BOX(bar), create_emoji_button(editor->field, &EMOJI_EVENTS, editor));
	gtk_widget_add_css_class(bar, "toolbar");
	gtk_widget_add_css_class(bar, "format-bar");
	gtk_widget_set_halign(bar, GTK_ALIGN_CENTER);
	gtk_revealer_set_child(GTK_REVEALER(revealer), bar);
	gtk_revealer_set_reveal_child(GTK_REVEALER(revealer), TRUE);
	return revealer;
}


/* Says what the message is, and which chat it goes to */
static GtkWidget *create_title(LongEditor *editor) {
	g_autoptr(CrimsonRoom) room = find_room(G_LIST_MODEL(editor->session->open_rooms), editor->room_id);
	const char *chat = room ? room->name : "";
	char *title = editor->is_edit ? g_strdup(TEXT_EDITING)
		: editor->target ? g_strdup_printf(TEXT_REPLYING_TO, editor->target->sender)
		: g_strdup(editor->thread_id ? TEXT_THREAD_HINT : TEXT_LONGER_MESSAGE);
	g_autofree char *whole = g_strdup_printf("%s - %s", title, chat);

	gtk_window_set_title(editor->window, chat[0] ? whole : title);
	editor->title_text = title;
	editor->title = ADW_WINDOW_TITLE(adw_window_title_new(title, chat));
	return GTK_WIDGET(editor->title);
}


/* Its two words take the same room, so the button keeps its size */
static GtkWidget *create_preview_button(LongEditor *editor) {
	editor->preview_button = gtk_button_new();
	editor->preview_label = gtk_stack_new();
	gtk_stack_add_named(GTK_STACK(editor->preview_label), gtk_label_new(TEXT_PREVIEW_MESSAGE), "preview");
	gtk_stack_add_named(GTK_STACK(editor->preview_label), gtk_label_new(TEXT_EDIT), "edit");
	gtk_button_set_child(GTK_BUTTON(editor->preview_button), editor->preview_label);
	gtk_widget_add_css_class(editor->preview_button, "text-button");
	gtk_widget_set_focus_on_click(editor->preview_button, FALSE);
	gtk_widget_set_valign(editor->preview_button, GTK_ALIGN_CENTER);
	g_signal_connect(editor->preview_button, "clicked", G_CALLBACK(switch_preview), editor);
	return editor->preview_button;
}


static GtkWidget *create_header(LongEditor *editor) {
	GtkWidget *header = adw_header_bar_new();
	GtkWidget *send = gtk_button_new_with_label(TEXT_SEND);

	gtk_actionable_set_action_name(GTK_ACTIONABLE(send), "composer.send");
	add_send_menu(editor->field, send);
	gtk_widget_add_css_class(send, "suggested-action");
	gtk_widget_set_valign(send, GTK_ALIGN_CENTER);
	adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), create_title(editor));
	adw_header_bar_pack_start(ADW_HEADER_BAR(header), send);
	adw_header_bar_pack_end(ADW_HEADER_BAR(header), create_preview_button(editor));
	return header;
}


static GtkWidget *create_text_page(LongEditor *editor) {
	const int SIDE = 24, TOP = 12, BOTTOM = 24;
	GtkWidget *scroller = gtk_scrolled_window_new();
	GtkTextView *view = GTK_TEXT_VIEW(get_writing_view(editor->field));

	gtk_text_view_set_left_margin(view, SIDE);
	gtk_text_view_set_right_margin(view, SIDE);
	gtk_text_view_set_top_margin(view, TOP);
	gtk_text_view_set_bottom_margin(view, BOTTOM);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), GTK_WIDGET(view));
	add_smooth_scrolling(GTK_SCROLLED_WINDOW(scroller));
	GtkWidget *page = cover_with_hint(editor->field, scroller);
	gtk_widget_add_css_class(page, "long-text");
	return page;
}


static GtkWidget *create_preview_page(LongEditor *editor) {
	GtkWidget *scroller = gtk_scrolled_window_new();
	GtkWidget *text;

	editor->preview = create_message_text(NULL, editor->media, NULL);
	text = get_text_widget(editor->preview);
	gtk_widget_add_css_class(text, "long-preview");
	gtk_widget_set_valign(text, GTK_ALIGN_START);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	set_scroll_child(GTK_SCROLLED_WINDOW(scroller), text);
	scroll_text_with_keyboard(scroller);
	add_smooth_scrolling(GTK_SCROLLED_WINDOW(scroller));
	return scroller;
}


/* The bar slides in over the line that the user writes */
static void follow_bar(LongEditor *editor) {
	show_cursor_soon(get_writing_view(editor->field));
}


static GtkWidget *create_length_bar(LongEditor *editor) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_widget_add_css_class(label, "length");
	editor->length = GTK_LABEL(label);
	return label;
}


static GtkWidget *create_content(LongEditor *editor) {
	GtkWidget *view = adw_toolbar_view_new(), *toasts = adw_toast_overlay_new();

	editor->pages = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(editor->pages), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_add_named(GTK_STACK(editor->pages), create_text_page(editor), "text");
	gtk_stack_add_named(GTK_STACK(editor->pages), create_preview_page(editor), "preview");
	editor->formats = create_format_bar(editor);
	editor->toasts = ADW_TOAST_OVERLAY(toasts);
	adw_toast_overlay_set_child(editor->toasts, editor->pages);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), create_header(editor));
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), editor->formats);
	editor->stranded = ADW_BANNER(adw_banner_new(TEXT_LEFT_CHAT));
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(editor->stranded));
	adw_toolbar_view_set_top_bar_style(ADW_TOOLBAR_VIEW(view), ADW_TOOLBAR_RAISED_BORDER);
	editor->bars = ADW_TOOLBAR_VIEW(view);
	adw_toolbar_view_add_bottom_bar(editor->bars, create_length_bar(editor));
	adw_toolbar_view_set_reveal_bottom_bars(editor->bars, FALSE);
	g_signal_connect_swapped(editor->bars, "notify::bottom-bar-height", G_CALLBACK(follow_bar), editor);
	adw_toolbar_view_set_content(editor->bars, toasts);
	return view;
}


/* The field takes the keys for its own text first, so Ctrl+Enter here is for the preview */
static void add_keys(LongEditor *editor) {
	GtkEventController *keys = gtk_shortcut_controller_new();

	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(
		gtk_shortcut_trigger_parse_string("<Control>Return|<Control>KP_Enter"), gtk_named_action_new("composer.send")));
	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(
		gtk_shortcut_trigger_parse_string("Escape"), gtk_named_action_new("window.close")));
	gtk_widget_add_controller(GTK_WIDGET(editor->window), keys);
}


static void free_editor(gpointer data) {
	LongEditor *editor = data;

	free_writing_field(editor->field);
	g_clear_weak_pointer(&editor->chat_window);
	g_object_unref(editor->actions);
	g_clear_object(&editor->target);
	g_free(editor->room_id);
	g_free(editor->thread_id);
	g_free(editor->title_text);
	g_free(editor);
}


/* The message is kept before the field that it came from is empty, so a crash loses nothing */
static void start_with(LongEditor *editor, const Draft *message) {
	GtkTextIter end;

	gtk_text_buffer_set_text(editor->buffer, message->text, -1);
	gtk_text_buffer_get_end_iter(editor->buffer, &end);
	gtk_text_buffer_place_cursor(editor->buffer, &end);
	show_choices(editor);
	keep_window_draft(editor->session, get_address(editor), message);
	send_pending_draft(editor->session);
	g_signal_connect_object(editor->buffer, "changed", G_CALLBACK(follow_text), editor->window, G_CONNECT_SWAPPED);
}


void open_long_editor(GtkWidget *widget, Session *session, MediaCache *media, ChatAddress address, const Draft *message,
	const LongEditorEvents *events, gpointer data) {
	static const WritingEvents WRITING_EVENTS = {press_key, take_pasted};
	static const GActionEntry ACTIONS[] = {
		{"send", send_message, NULL, NULL, NULL, {0}},
		{"tell-of-files", tell_of_files, NULL, NULL, NULL, {0}},
	};
	/* The names that messages use in the window of the chat */
	static const GActionEntry MESSAGE_ACTIONS[] = {
		{"show-toast", show_toast_action, "s", NULL, NULL, {0}},
		{"open-link", open_link_action, "s", NULL, NULL, {0}},
	};
	g_autoptr(GSimpleActionGroup) message_actions = g_simple_action_group_new();
	LongEditor *editor = g_new0(LongEditor, 1);

	editor->session = session;
	editor->media = media;
	editor->room_id = g_strdup(address.room_id);
	editor->thread_id = g_strdup(address.thread_id);
	g_set_object(&editor->target, message->target);
	editor->is_edit = message->is_edit;
	editor->events = events;
	editor->data = data;
	editor->window = GTK_WINDOW(adw_window_new());
	g_set_weak_pointer(&editor->chat_window, GTK_WINDOW(gtk_widget_get_root(widget)));
	editor->field = create_writing_field(session, media, editor->room_id, NULL, &WRITING_EVENTS, editor);
	editor->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(get_writing_view(editor->field)));
	editor->actions = g_simple_action_group_new();
	g_action_map_add_action_entries(G_ACTION_MAP(editor->actions), ACTIONS, G_N_ELEMENTS(ACTIONS), editor);
	add_writing_actions(editor->field, G_ACTION_MAP(editor->actions));
	gtk_widget_insert_action_group(GTK_WIDGET(editor->window), "composer", G_ACTION_GROUP(editor->actions));
	g_action_map_add_action_entries(G_ACTION_MAP(message_actions), MESSAGE_ACTIONS, G_N_ELEMENTS(MESSAGE_ACTIONS), editor);
	gtk_widget_insert_action_group(GTK_WIDGET(editor->window), "win", G_ACTION_GROUP(message_actions));
	adw_window_set_content(ADW_WINDOW(editor->window), create_content(editor));
	add_keys(editor);
	accept_files(GTK_WIDGET(editor->window), take_dropped, editor);
	tidy_focus_ring(editor->window);
	start_with(editor, message);
	g_object_set_data_full(G_OBJECT(editor->window), "long-editor", editor, free_editor);
	g_signal_connect(editor->window, "close-request", G_CALLBACK(close_editor), editor);
	g_signal_connect_object(session->message_preview, "items-changed", G_CALLBACK(show_preview), editor->window,
		G_CONNECT_SWAPPED);
	editors = g_slist_prepend(editors, editor);
	/* A window of the app like any other, which the chat can lie over and the taskbar lists */
	gtk_window_set_application(editor->window, gtk_window_get_application(editor->chat_window));
	apply_size(editor->window);
	gtk_window_set_focus(editor->window, get_writing_view(editor->field));
	gtk_window_present(editor->window);
}


gboolean present_long_editor(ChatAddress address) {
	for (GSList *item = editors; item; item = item->next) {
		LongEditor *editor = item->data;
		if (g_strcmp0(editor->room_id, address.room_id) != 0 || g_strcmp0(editor->thread_id, address.thread_id) != 0)
			continue;
		gtk_window_present(editor->window);
		return TRUE;
	}
	return FALSE;
}


void strand_long_editors(const char *room_id) {
	for (GSList *item = editors; item; item = item->next) {
		LongEditor *editor = item->data;
		if (g_strcmp0(editor->room_id, room_id) != 0)
			continue;
		editor->is_stranded = TRUE;
		adw_banner_set_revealed(editor->stranded, TRUE);
		show_choices(editor);
	}
}


void withdraw_long_editors(void) {
	for (GSList *item = editors; item; item = item->next) {
		LongEditor *editor = item->data;
		keep_size(editor->window);
		hide_closing_window(editor->window);
	}
}


void forget_long_editors(void) {
	while (editors) {
		LongEditor *editor = editors->data;
		editors = g_slist_remove(editors, editor);
		gtk_window_destroy(editor->window);
	}
}
