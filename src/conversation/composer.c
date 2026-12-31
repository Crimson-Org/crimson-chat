#include <adwaita.h>

#include "app/preferences.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "conversation/attachments.h"
#include "conversation/composer.h"
#include "conversation/formatting.h"
#include "conversation/labels.h"
#include "conversation/long-editor.h"
#include "conversation/place-picker.h"
#include "conversation/poll-editor.h"
#include "conversation/voice-bar.h"
#include "conversation/writing-field.h"
#include "lang/en.h"
#include "widgets/corner-button.h"
#include "widgets/marked-label.h"

#define COMPOSER_MOST_LINES_HEIGHT 160
/* The end of the box keeps room for the emoji button that lies over it */
#define EMOJI_BUTTON_ROOM 44

/* A message that is not in the box now: its text, which is NULL for none, and the message it answers or NULL */
typedef struct {
	char *text;
	CrimsonMessage *target;
} Written;

struct Composer {
	Session *session;
	MediaCache *media;
	void (*sent)(gpointer data);
	gpointer data;
	Attachments *attachments;
	WritingField *field;
	GtkTextBuffer *buffer;
	GSimpleActionGroup *actions;
	GtkWidget *box, *send_choice, *record;
	/* Holds the box to write in, or in its place the recording or the reason why the user cannot write */
	GtkWidget *modes, *closed_reason, *new_chat, *join, *joining, *confirm_device, *person_buttons;
	VoiceBar *voice;
	/* Runs out once the press that started a recording is a hold rather than a click */
	guint hold_timer;
	gboolean is_holding, is_over_bar;
	/* The bar above the box that names the message the next send answers or replaces */
	GtkWidget *target_bar, *target_title, *target_text;
	/* The message the next send answers, or replaces when is_editing, or NULL */
	CrimsonMessage *target;
	gboolean is_editing;
	/* What the box held when an edit took it over, which comes back after the edit */
	Written before_edit;
	/* What the user put aside, which changes places with the box */
	Written aside;
	GtkWidget *aside_revealer;
	GMenu *aside_menu;
	/* The box changes for a chat being opened rather than by the user, so no draft or typing notice follows */
	gboolean is_filling;
};


static void clear_written(Written *written) {
	g_clear_pointer(&written->text, g_free);
	g_clear_object(&written->target);
}


static gboolean is_written(const Written *written) {
	const char *SPACES = " \t\r\n";

	return written->target || (written->text && written->text[strspn(written->text, SPACES)]);
}


static void focus_text(Composer *composer) {
	gtk_widget_grab_focus(get_writing_view(composer->field));
}


static void write_composer_text(Composer *composer, const char *text) {
	GtkTextIter end;

	gtk_text_buffer_set_text(composer->buffer, text, -1);
	gtk_text_buffer_get_end_iter(composer->buffer, &end);
	gtk_text_buffer_place_cursor(composer->buffer, &end);
}


static void keep_composer_draft(Composer *composer) {
	if (composer->is_filling)
		return;
	g_autofree char *text = read_buffer_text(composer->buffer);
	/* What was in the box before an edit is not sent anywhere yet, while the message to edit stays as it was */
	gboolean is_covered = is_written(&composer->before_edit);
	Written kept = is_covered ? composer->before_edit : (Written){text, composer->target};
	keep_draft(composer->session, &(Draft){.text = kept.text ? kept.text : "", .target = kept.target,
		.is_edit = composer->is_editing && !is_covered});
}


/* Nothing changes places before both drafts are here, while the box holds a change of a sent message, or while a voice
 * message is recorded that answers the message over the box */
static void show_aside(Composer *composer) {
	Session *session = composer->session;
	GtkWidget *shown = gtk_stack_get_visible_child(GTK_STACK(composer->modes));
	GAction *swap = g_action_map_lookup_action(G_ACTION_MAP(composer->actions), "swap-aside");
	gboolean has_aside = is_written(&composer->aside) || has_attachments_aside(composer->attachments);
	g_autofree char *text = read_buffer_text(composer->buffer);
	gboolean has_message = is_written(&(Written){text, composer->target}) || has_attachments(composer->attachments);

	g_simple_action_set_enabled(G_SIMPLE_ACTION(swap), (has_aside || has_message) && session->has_draft
		&& !composer->is_editing && shown != get_voice_widget(composer->voice));
	gtk_revealer_set_reveal_child(GTK_REVEALER(composer->aside_revealer), has_aside && may_write(session));
	g_menu_remove_all(composer->aside_menu);
	g_menu_append(composer->aside_menu, has_aside ? TEXT_MENU_BRING_BACK : TEXT_MENU_PUT_ASIDE, "composer.swap-aside");
}


/* An empty box offers to record, and one with something to send to send that */
static void show_send_choice(Composer *composer) {
	gboolean has_text = gtk_text_buffer_get_char_count(composer->buffer) > 0;
	gboolean has_files = has_attachments(composer->attachments);
	g_autofree char *text = read_buffer_text(composer->buffer);
	GAction *send = g_action_map_lookup_action(G_ACTION_MAP(composer->actions), "send");

	g_simple_action_set_enabled(G_SIMPLE_ACTION(send), is_written(&(Written){text, NULL})
		|| (has_files && !composer->is_editing));
	gtk_stack_set_visible_child_name(GTK_STACK(composer->send_choice), has_text || has_files || composer->is_editing
		? "send" : "record");
	offer_action(composer->field, !has_files && !composer->is_editing);
	set_writing_hint(composer->field, has_files && !composer->is_editing ? TEXT_CAPTION_HINT
		: composer->session->open_thread_id ? TEXT_THREAD_HINT : TEXT_MESSAGE_HINT);
	show_aside(composer);
}


static void follow_attachments(gpointer data) {
	show_send_choice(data);
}


/* The message that what goes out now answers */
static const char *find_answered(Composer *composer) {
	return composer->target && !composer->is_editing ? composer->target->event_id : NULL;
}


static void set_target(Composer *composer, CrimsonMessage *message, gboolean is_edit) {
	g_set_object(&composer->target, message);
	composer->is_editing = message && is_edit;
	show_send_choice(composer);
	gtk_widget_set_visible(composer->target_bar, message != NULL);
	if (!message) {
		keep_composer_draft(composer);
		return;
	}
	g_autofree char *title = is_edit ? g_strdup(TEXT_EDITING) : g_strdup_printf(TEXT_REPLYING_TO, message->sender);
	gtk_label_set_text(GTK_LABEL(composer->target_title), title);
	show_covered_line(GTK_LABEL(composer->target_text), message->summary);
	keep_composer_draft(composer);
}


static void cancel_target(Composer *composer) {
	Written before = composer->before_edit;

	composer->before_edit = (Written){0};
	if (composer->is_editing)
		write_composer_text(composer, before.text ? before.text : "");
	set_target(composer, before.target, FALSE);
	clear_written(&before);
}


void compose_about(Composer *composer, CrimsonMessage *message, gboolean is_edit) {
	if (composer->is_editing)
		cancel_target(composer);
	if (is_edit) {
		composer->before_edit.text = read_buffer_text(composer->buffer);
		g_set_object(&composer->before_edit.target, composer->target);
	}
	set_target(composer, message, is_edit);
	if (is_edit)
		write_composer_text(composer, message->source);
	focus_text(composer);
}


static void send_composed(Composer *composer) {
	finish_formatting(composer->buffer);
	g_autofree char *text = g_strstrip(read_buffer_text(composer->buffer));
	gboolean has_files = has_attachments(composer->attachments);

	if (!text[0] && (composer->is_editing || !has_files))
		return;
	/* The box empties first, so words that come back at once find it as the user left it */
	g_autofree char *about = composer->target ? g_strdup(composer->target->event_id) : NULL;
	if (composer->is_editing) {
		cancel_target(composer);
		send_pending_draft(composer->session);
		edit_message(composer->session, get_open_address(composer->session), about, text);
		return;
	}
	write_composer_text(composer, "");
	set_target(composer, NULL, FALSE);
	send_pending_draft(composer->session);
	if (has_files)
		send_attachments(composer->attachments, text, about);
	else
		send_text(composer->session, get_open_address(composer->session), text, about);
	composer->sent(composer->data);
}


/* The user's newest message that they can still change */
static CrimsonMessage *find_last_own_message(Session *session) {
	GListModel *messages = G_LIST_MODEL(session->messages);

	for (guint index = g_list_model_get_n_items(messages); index > 0; index--) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index - 1);
		if (message->is_editable && message->event_id[0])
			return g_steal_pointer(&message);
	}
	return NULL;
}


/* Whether this Enter sends, by the user's choice, while Ctrl always sends and Shift never does */
static gboolean is_send_key(guint key, GdkModifierType state) {
	gboolean is_enter = key == GDK_KEY_Return || key == GDK_KEY_KP_Enter;

	return is_enter && !(state & GDK_SHIFT_MASK) && (get_preferences()->enter_sends || (state & GDK_CONTROL_MASK));
}


/* Up in the empty box changes the last message, and Escape drops a reply or an edit, as in Telegram, and then the files */
static gboolean press_composer_key(guint key, GdkModifierType state, gpointer data) {
	Composer *composer = data;

	if (key == GDK_KEY_Escape && composer->target) {
		cancel_target(composer);
		return GDK_EVENT_STOP;
	}
	if (key == GDK_KEY_Escape && has_attachments(composer->attachments)) {
		drop_attachments(composer->attachments);
		return GDK_EVENT_STOP;
	}
	if (key == GDK_KEY_Up && !composer->target
		&& gtk_text_buffer_get_char_count(composer->buffer) == 0) {
		g_autoptr(CrimsonMessage) last = find_last_own_message(composer->session);
		if (last)
			compose_about(composer, last, TRUE);
		return GDK_EVENT_STOP;
	}
	if (!is_send_key(key, state))
		return GDK_EVENT_PROPAGATE;
	send_composed(composer);
	return GDK_EVENT_STOP;
}


static void send_written(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Composer *composer = data;

	send_composed(composer);
	focus_text(composer);
}


static void follow_composer_text(GtkTextBuffer *buffer, Composer *composer) {
	gboolean has_text = gtk_text_buffer_get_char_count(buffer) > 0;

	show_send_choice(composer);
	if (composer->is_filling)
		return;
	offer_words(composer->field);
	set_typing(composer->session, composer->session->open_room_id, has_text);
	keep_composer_draft(composer);
}


static gboolean attach_from_clipboard(GtkTextView *view, gpointer data) {
	Composer *composer = data;

	return attach_pasted(composer->attachments, get_open_address(composer->session), view);
}


static gboolean attach_from_window(GtkTextView *view, ChatAddress address, gpointer data) {
	Composer *composer = data;

	return attach_pasted(composer->attachments, address, view);
}


static gboolean attach_dropped_on_window(GdkFileList *files, ChatAddress address, gpointer data) {
	Composer *composer = data;

	return attach_file_list(composer->attachments, address, files);
}


static void follow_sent_window(ChatAddress address, gpointer data) {
	Composer *composer = data;
	ChatAddress open = get_open_address(composer->session);

	if (g_strcmp0(open.room_id, address.room_id) == 0 && g_strcmp0(open.thread_id, address.thread_id) == 0)
		composer->sent(composer->data);
}


/* The message moves to the window, and the box is free for another one. While the chat already has a window, both stay */
static void open_window(GSimpleAction *action, GVariant *parameter, gpointer data) {
	static const LongEditorEvents EVENTS = {attach_from_window, attach_dropped_on_window, follow_sent_window};
	Composer *composer = data;
	ChatAddress address = get_open_address(composer->session);
	g_autofree char *text = read_buffer_text(composer->buffer);

	if (!address.room_id || present_long_editor(address))
		return;
	hide_offers(composer->field);
	open_long_editor(composer->box, composer->session, composer->media, address,
		&(Draft){.text = text, .target = composer->target, .is_edit = composer->is_editing}, &EVENTS, composer);
	if (composer->is_editing) {
		cancel_target(composer);
		return;
	}
	write_composer_text(composer, "");
	set_target(composer, NULL, FALSE);
}


static void choose_files(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Composer *composer = data;

	pick_attachments(composer->attachments);
}


static void write_poll(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Composer *composer = data;

	open_poll_editor(composer->box, composer->session, composer->sent, composer->data);
}


static void choose_place(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Composer *composer = data;

	open_place_picker(composer->box, composer->session, composer->media, composer->sent, composer->data);
}


/* Who turned maps off has none to pick a place on */
static void follow_attach_menu(GtkMenuButton *button, GParamSpec *property, Composer *composer) {
	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(composer->actions), "send-place");

	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), get_preferences()->shows_maps);
}


static GtkWidget *create_attach_button(Composer *composer) {
	GtkWidget *button = gtk_menu_button_new();
	g_autoptr(GMenu) menu = g_menu_new();
	g_autoptr(GMenuItem) place = g_menu_item_new(TEXT_SEND_PLACE, "composer.send-place");

	g_menu_append(menu, TEXT_SEND_FILES, "composer.send-files");
	g_menu_append(menu, TEXT_NEW_POLL, "composer.new-poll");
	g_menu_item_set_attribute(place, "hidden-when", "s", "action-disabled");
	g_menu_append_item(menu, place);
	g_menu_append(menu, TEXT_LONGER_MESSAGE, "composer.open-window");
	g_signal_connect(button, "notify::active", G_CALLBACK(follow_attach_menu), composer);
	gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), G_MENU_MODEL(menu));
	return_keyboard(composer->field, gtk_menu_button_get_popover(GTK_MENU_BUTTON(button)));
	gtk_menu_button_set_direction(GTK_MENU_BUTTON(button), GTK_ARROW_UP);
	gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "crimson-attach-symbolic");
	gtk_widget_set_tooltip_text(button, TEXT_ATTACH);
	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, "circular");
	gtk_widget_add_css_class(button, "composer-attach");
	gtk_widget_set_valign(button, GTK_ALIGN_END);
	return button;
}


static void click_cancel_target(GtkButton *button, Composer *composer) {
	cancel_target(composer);
	focus_text(composer);
}


static GtkWidget *create_target_bar(Composer *composer) {
	GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *cancel = gtk_button_new_from_icon_name("window-close-symbolic");

	composer->target_title = create_label("message-reply-sender");
	composer->target_text = create_label("message-reply-text");
	gtk_label_set_wrap(GTK_LABEL(composer->target_text), FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(composer->target_text), PANGO_ELLIPSIZE_END);
	gtk_box_append(GTK_BOX(texts), composer->target_title);
	gtk_box_append(GTK_BOX(texts), create_marked_label(composer->target_text));
	gtk_widget_set_hexpand(texts, TRUE);
	gtk_widget_add_css_class(texts, "message-reply");
	gtk_widget_set_tooltip_text(cancel, TEXT_CANCEL);
	gtk_widget_add_css_class(cancel, "flat");
	gtk_widget_add_css_class(cancel, "circular");
	gtk_widget_set_valign(cancel, GTK_ALIGN_CENTER);
	g_signal_connect(cancel, "clicked", G_CALLBACK(click_cancel_target), composer);
	gtk_box_append(GTK_BOX(bar), texts);
	gtk_box_append(GTK_BOX(bar), cancel);
	gtk_widget_add_css_class(bar, "composer-target");
	gtk_widget_set_visible(bar, FALSE);
	composer->target_bar = bar;
	return bar;
}


static void follow_sent(gpointer data) {
	Composer *composer = data;

	if (composer->target && !composer->is_editing)
		set_target(composer, NULL, FALSE);
	composer->sent(composer->data);
}


static void insert_emoji(GtkWidget *panel, const char *emoji, gpointer data) {
	Composer *composer = data;

	write_at_cursor(composer->field, emoji);
}


static void send_picked_sticker(const char *code, gpointer data) {
	Composer *composer = data;

	send_sticker(composer->session, code, find_answered(composer));
	follow_sent(composer);
}


static void send_picked_gif(const char *code, gpointer data) {
	Composer *composer = data;

	send_gif(composer->session, code, find_answered(composer));
	follow_sent(composer);
}


static void click_record(GtkButton *button, Composer *composer) {
	gtk_stack_set_visible_child_name(GTK_STACK(composer->modes), "record");
	start_voice(composer->voice);
}


static gboolean hold_record(gpointer data) {
	Composer *composer = data;

	composer->hold_timer = 0;
	composer->is_holding = TRUE;
	hold_voice(composer->voice, composer->is_over_bar);
	return G_SOURCE_REMOVE;
}


/* The box follows the press, since the button gives way to the recording at once */
static void press_record(GtkGestureDrag *press, double x, double y, Composer *composer) {
	GtkWidget *pressed = gtk_widget_pick(composer->modes, x, y, GTK_PICK_DEFAULT);
	guint hold_time;

	if (!pressed || (pressed != composer->record && !gtk_widget_is_ancestor(pressed, composer->record))) {
		gtk_gesture_set_state(GTK_GESTURE(press), GTK_EVENT_SEQUENCE_DENIED);
		return;
	}
	gtk_gesture_set_state(GTK_GESTURE(press), GTK_EVENT_SEQUENCE_CLAIMED);
	/* The second click of a double-click on the button that sends a recording lands here while this one fades in */
	if (gtk_stack_get_transition_running(GTK_STACK(composer->modes)))
		return;
	g_object_get(gtk_widget_get_settings(composer->modes), "gtk-long-press-time", &hold_time, NULL);
	composer->is_over_bar = TRUE;
	/* A microphone that takes long to open must not make a click look like a hold */
	click_record(NULL, composer);
	composer->hold_timer = g_timeout_add(hold_time, hold_record, composer);
}


static void move_record(GtkGestureDrag *press, double right, double down, Composer *composer) {
	double x = 0, y = 0;

	gtk_gesture_drag_get_start_point(press, &x, &y);
	composer->is_over_bar = gtk_widget_contains(composer->modes, x + right, y + down);
	if (composer->is_holding)
		hold_voice(composer->voice, composer->is_over_bar);
}


static gboolean end_hold(Composer *composer) {
	gboolean was_holding = composer->is_holding;

	g_clear_handle_id(&composer->hold_timer, g_source_remove);
	composer->is_holding = FALSE;
	return was_holding;
}


static void release_record(GtkGestureDrag *press, double right, double down, Composer *composer) {
	if (end_hold(composer))
		let_go_of_voice(composer->voice);
}


/* A press that GTK takes away leaves the recording going, as after a click */
static void lose_record(GtkGesture *press, GdkEventSequence *sequence, Composer *composer) {
	if (end_hold(composer))
		hold_voice(composer->voice, FALSE);
}


static void follow_record_press(Composer *composer) {
	GtkGesture *press = gtk_gesture_drag_new();

	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press), GTK_PHASE_CAPTURE);
	g_signal_connect(press, "drag-begin", G_CALLBACK(press_record), composer);
	g_signal_connect(press, "drag-update", G_CALLBACK(move_record), composer);
	g_signal_connect(press, "drag-end", G_CALLBACK(release_record), composer);
	g_signal_connect(press, "cancel", G_CALLBACK(lose_record), composer);
	gtk_widget_add_controller(composer->modes, GTK_EVENT_CONTROLLER(press));
}


static void send_voice(const Sound *recording, gpointer data) {
	Composer *composer = data;

	/* The chat may have closed while the recording ended */
	if (!composer->session->open_room_id)
		return;
	send_recording(composer->attachments, recording, find_answered(composer));
	follow_sent(composer);
}


static void end_voice(const char *problem, gpointer data) {
	Composer *composer = data;

	gtk_stack_set_visible_child_name(GTK_STACK(composer->modes), "write");
	focus_text(composer);
	if (problem)
		send_notice(composer->session, problem);
}


/* The box grows a moment after its text, so GTK scrolls to a new line that fits, and never back */
static void keep_text_in_place(GtkAdjustment *scroll) {
	if (gtk_adjustment_get_upper(scroll) <= COMPOSER_MOST_LINES_HEIGHT && gtk_adjustment_get_value(scroll) > 0)
		gtk_adjustment_set_value(scroll, 0);
}


static GtkWidget *create_emoji_end(Composer *composer) {
	static const EmojiPanelEvents EVENTS = {insert_emoji, send_picked_sticker, send_picked_gif};
	GtkWidget *button = create_emoji_button(composer->field, &EVENTS, composer);

	gtk_menu_button_set_direction(GTK_MENU_BUTTON(button), GTK_ARROW_UP);
	gtk_widget_add_css_class(button, "circular");
	gtk_widget_add_css_class(button, "composer-emoji");
	gtk_widget_set_halign(button, GTK_ALIGN_END);
	gtk_widget_set_valign(button, GTK_ALIGN_END);
	return button;
}


static WritingField *create_field(Composer *composer) {
	static const WritingEvents EVENTS = {press_composer_key, attach_from_clipboard};
	g_autoptr(GMenu) items = g_menu_new();

	composer->aside_menu = g_menu_new();
	g_menu_append(items, TEXT_LONGER_MESSAGE, "composer.open-window");
	g_menu_append_section(items, NULL, G_MENU_MODEL(composer->aside_menu));
	return create_writing_field(composer->session, composer->media, NULL, G_MENU_MODEL(items), &EVENTS, composer);
}


static GtkWidget *create_box(Composer *composer) {
	GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkWidget *scroller = gtk_scrolled_window_new();
	GtkWidget *view, *send = gtk_button_new_from_icon_name("crimson-send-symbolic");

	composer->field = create_field(composer);
	view = get_writing_view(composer->field);
	composer->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
	gtk_widget_add_css_class(view, "composer");
	gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view), COMPOSER_TEXT_MARGIN);
	gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(view), COMPOSER_TEXT_MARGIN);
	gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), SPACING_ROOMY);
	gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view), EMOJI_BUTTON_ROOM);
	g_signal_connect(composer->buffer, "changed",
		G_CALLBACK(follow_composer_text), composer);
	/* A scrollbar would make the box as tall as its smallest slider, while a long draft still scrolls */
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), TRUE);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroller), COMPOSER_MOST_LINES_HEIGHT);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), view);
	g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)), "value-changed",
		G_CALLBACK(keep_text_in_place), NULL);
	gtk_widget_set_hexpand(scroller, TRUE);
	gtk_widget_set_valign(scroller, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(scroller, "composer-frame");

	GtkWidget *field = cover_with_hint(composer->field, scroller);
	gtk_overlay_add_overlay(GTK_OVERLAY(field), create_emoji_end(composer));
	gtk_widget_set_hexpand(field, TRUE);
	gtk_widget_set_valign(field, GTK_ALIGN_CENTER);

	gtk_widget_set_tooltip_text(send, TEXT_SEND);
	gtk_widget_add_css_class(send, "circular");
	gtk_widget_add_css_class(send, "suggested-action");
	gtk_widget_set_halign(send, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(send, GTK_ALIGN_CENTER);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(send), "composer.send");
	add_send_menu(composer->field, send);
	composer->record = gtk_button_new_from_icon_name("audio-input-microphone-symbolic");
	gtk_widget_set_tooltip_text(composer->record, TEXT_RECORD);
	gtk_widget_add_css_class(composer->record, "flat");
	gtk_widget_add_css_class(composer->record, "circular");
	gtk_widget_add_css_class(composer->record, "composer-record");
	g_signal_connect(composer->record, "clicked", G_CALLBACK(click_record), composer);
	composer->send_choice = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(composer->send_choice), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_add_named(GTK_STACK(composer->send_choice), composer->record, "record");
	gtk_stack_add_named(GTK_STACK(composer->send_choice), send, "send");
	gtk_widget_set_valign(composer->send_choice, GTK_ALIGN_END);
	gtk_widget_set_margin_start(composer->send_choice, SPACING_SMALL);

	gtk_box_append(GTK_BOX(bar), create_attach_button(composer));
	gtk_box_append(GTK_BOX(bar), field);
	gtk_box_append(GTK_BOX(bar), composer->send_choice);
	gtk_widget_add_css_class(bar, "composer-bar");
	return bar;
}


static void click_confirm_person(GtkButton *button, Composer *composer) {
	confirm_person(composer->session, composer->session->changed_id, composer->session->changed_name);
}


static void click_accept_person(GtkButton *button, Composer *composer) {
	change_person(composer->session, composer->session->open_room_id, composer->session->changed_id, "accept", NULL);
}


/* The buttons for a chat where the keys of this device or of a person need the user */
static void add_key_buttons(Composer *composer, AdwWrapBox *bar) {
	GtkWidget *accept = gtk_button_new_with_label(TEXT_WRITE_ANYWAY);
	GtkWidget *confirm = gtk_button_new_with_label(TEXT_CONFIRM_AGAIN);

	composer->confirm_device = gtk_button_new_with_label(TEXT_CONFIRM_THIS_DEVICE);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(composer->confirm_device), "win.unlock-messages");
	gtk_widget_add_css_class(composer->confirm_device, "suggested-action");
	g_signal_connect(accept, "clicked", G_CALLBACK(click_accept_person), composer);
	gtk_widget_add_css_class(confirm, "suggested-action");
	g_signal_connect(confirm, "clicked", G_CALLBACK(click_confirm_person), composer);
	/* The two answers to one question stay on one line */
	composer->person_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_ROOMY);
	gtk_box_append(GTK_BOX(composer->person_buttons), accept);
	gtk_box_append(GTK_BOX(composer->person_buttons), confirm);
	adw_wrap_box_append(bar, composer->confirm_device);
	adw_wrap_box_append(bar, composer->person_buttons);
}


/* A join waits for the server while its button rests */
static GtkWidget *create_joining(Composer *composer) {
	GtkWidget *joining = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_ROOMY);
	GtkWidget *spinner = create_loading_spinner();

	composer->join = gtk_button_new();
	gtk_actionable_set_action_name(GTK_ACTIONABLE(composer->join), "win.join-chat");
	gtk_widget_add_css_class(composer->join, "suggested-action");
	g_object_bind_property(composer->join, "sensitive", spinner, "visible",
		G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN);
	gtk_box_append(GTK_BOX(joining), composer->join);
	gtk_box_append(GTK_BOX(joining), spinner);
	gtk_widget_set_margin_start(joining, SPACING_ROOMY);
	gtk_widget_set_valign(joining, GTK_ALIGN_CENTER);
	/* It takes all the room beside the words, so its button stands right next to them */
	gtk_widget_set_hexpand(joining, TRUE);
	return joining;
}


/* A chat that moved leads to the new one, and a preview to the chat itself */
static GtkWidget *create_closed_bar(Composer *composer) {
	GtkWidget *bar = gtk_center_box_new();
	GtkWidget *words = adw_wrap_box_new();

	composer->closed_reason = gtk_label_new(NULL);
	gtk_label_set_wrap(GTK_LABEL(composer->closed_reason), TRUE);
	gtk_label_set_natural_wrap_mode(GTK_LABEL(composer->closed_reason), GTK_NATURAL_WRAP_NONE);
	gtk_label_set_justify(GTK_LABEL(composer->closed_reason), GTK_JUSTIFY_CENTER);
	composer->new_chat = gtk_button_new_with_label(TEXT_OPEN_NEW_ROOM);
	/* The action takes a link, so the button gets a target before its action, which GTK checks at once */
	gtk_actionable_set_action_target(GTK_ACTIONABLE(composer->new_chat), "s", "");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(composer->new_chat), "win.open-link");
	gtk_widget_add_css_class(composer->new_chat, "suggested-action");
	adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(words), SPACING_ROOMY);
	adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(words), SPACING_SMALL);
	adw_wrap_box_set_align(ADW_WRAP_BOX(words), 0.5);
	adw_wrap_box_append(ADW_WRAP_BOX(words), composer->closed_reason);
	adw_wrap_box_append(ADW_WRAP_BOX(words), composer->new_chat);
	add_key_buttons(composer, ADW_WRAP_BOX(words));
	/* The words are as high as the message box they replace, so the chat above never moves, while the buttons keep their
	 * own height */
	gtk_widget_add_css_class(composer->closed_reason, "closed-reason");
	for (GtkWidget *part = gtk_widget_get_first_child(words); part; part = gtk_widget_get_next_sibling(part))
		gtk_widget_set_valign(part, GTK_ALIGN_CENTER);
	composer->joining = create_joining(composer);
	gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar), words);
	gtk_center_box_set_end_widget(GTK_CENTER_BOX(bar), composer->joining);
	gtk_widget_add_css_class(bar, "composer-bar");
	return bar;
}


static void explain_closed_bar(Composer *composer) {
	Session *session = composer->session;
	const char *new_chat = session->new_chat;
	CrimsonRoom *previewed = session->previewed_room;
	gboolean needs_keys = session->can_write && !new_chat && !previewed;
	gboolean needs_device = needs_keys && must_confirm_device(session);
	gboolean needs_person = needs_keys && !needs_device && has_changed_person(session);
	g_autofree char *changed = g_strdup_printf(TEXT_KEYS_CHANGED, session->changed_name ? session->changed_name : "");

	gtk_label_set_text(GTK_LABEL(composer->closed_reason), new_chat ? TEXT_ROOM_MOVED : previewed ? TEXT_JOIN_TO_WRITE
		: needs_device ? TEXT_DEVICE_NOT_CONFIRMED : needs_person ? changed : TEXT_CANNOT_WRITE);
	gtk_widget_set_visible(composer->confirm_device, needs_device);
	gtk_widget_set_visible(composer->person_buttons, needs_person);
	gtk_actionable_set_action_target(GTK_ACTIONABLE(composer->new_chat), "s", new_chat ? new_chat : "");
	gtk_widget_set_visible(composer->new_chat, new_chat != NULL);
	gtk_button_set_label(GTK_BUTTON(composer->join), previewed && previewed->takes_requests ? TEXT_ASK_TO_JOIN : TEXT_JOIN);
	gtk_widget_set_visible(composer->joining, previewed != NULL);
}


void show_writing_right(Composer *composer) {
	gboolean can_write = may_write(composer->session);
	gboolean could_write = !g_str_equal(gtk_stack_get_visible_child_name(GTK_STACK(composer->modes)), "closed");

	explain_closed_bar(composer);
	if (can_write == could_write)
		return;
	drop_voice(composer->voice);
	gtk_widget_set_visible(composer->target_bar, can_write && composer->target);
	show_attachments(composer->attachments, can_write);
	gtk_stack_set_visible_child_full(GTK_STACK(composer->modes), can_write ? "write" : "closed",
		GTK_STACK_TRANSITION_TYPE_NONE);
	if (can_write)
		focus_text(composer);
}


static gboolean drop_files(GtkDropTarget *target, const GValue *files, double x, double y, gpointer data) {
	Composer *composer = data;

	if (!gtk_widget_get_mapped(get_writing_view(composer->field))
		|| !attach_file_list(composer->attachments, get_open_address(composer->session), g_value_get_boxed(files)))
		return FALSE;
	focus_text(composer);
	return TRUE;
}


void accept_dropped_files(Composer *composer, GtkWidget *widget) {
	accept_files(widget, drop_files, composer);
}


void reset_composer(Composer *composer) {
	/* What another chat has aside is there at once, while the user's own keys and clicks fade it in and out */
	gtk_revealer_set_transition_duration(GTK_REVEALER(composer->aside_revealer), 0);
	drop_voice(composer->voice);
	show_writing_right(composer);
	show_attachments(composer->attachments, may_write(composer->session));
	hide_offers(composer->field);
	clear_written(&composer->before_edit);
	clear_written(&composer->aside);
	composer->is_filling = TRUE;
	set_target(composer, NULL, FALSE);
	write_composer_text(composer, "");
	composer->is_filling = FALSE;
	focus_composer(composer);
}


void close_composer_offers(Composer *composer) {
	hide_offers(composer->field);
}


/* A hidden box would take the keyboard too, and then Escape would no longer go back or drop a recording */
gboolean focus_composer(Composer *composer) {
	GtkWidget *voice = get_voice_widget(composer->voice);
	gboolean is_recording = gtk_stack_get_visible_child(GTK_STACK(composer->modes)) == voice;

	return may_write(composer->session)
		&& gtk_widget_grab_focus(is_recording ? voice : get_writing_view(composer->field));
}


Attachments *get_attachments(Composer *composer) {
	return composer->attachments;
}


static char *join_words(const char *words, const char *text) {
	const char *after = text ? text : "";

	return g_strconcat(words, words[0] && after[0] ? "\n" : "", after, NULL);
}


/* A change of a sent message takes the box only when nothing else is there */
void take_words_back(Composer *composer, const Draft *returned) {
	Written *place = returned->is_aside ? &composer->aside : composer->is_editing ? &composer->before_edit : NULL;
	g_autofree char *text = place ? g_steal_pointer(&place->text) : read_buffer_text(composer->buffer);
	gboolean is_free = !place && !text[0] && !composer->target;
	g_autofree char *joined = join_words(returned->text, text);

	if (place) {
		place->text = g_steal_pointer(&joined);
		if (!place->target && !returned->is_edit)
			g_set_object(&place->target, returned->target);
		keep_composer_draft(composer);
		show_aside(composer);
		return;
	}
	write_composer_text(composer, joined);
	if (returned->target && !composer->target && (is_free || !returned->is_edit))
		set_target(composer, returned->target, returned->is_edit);
}


static gboolean is_about(CrimsonMessage *target, CrimsonMessage *message) {
	return target && g_str_equal(target->event_id, message->event_id);
}


static void show_late_target(Composer *composer, CrimsonMessage *message) {
	if (is_about(composer->aside.target, message))
		g_set_object(&composer->aside.target, message);
	if (is_about(composer->before_edit.target, message))
		g_set_object(&composer->before_edit.target, message);
	if (!is_about(composer->target, message))
		return;
	composer->is_filling = TRUE;
	set_target(composer, message, composer->is_editing);
	composer->is_filling = FALSE;
}


void show_composer_draft(Composer *composer, const Draft *draft) {
	if (draft->is_late) {
		show_late_target(composer, draft->target);
		return;
	}
	if (draft->is_aside) {
		clear_written(&composer->aside);
		composer->aside.text = g_strdup(draft->text);
		g_set_object(&composer->aside.target, draft->target);
	}
	show_aside(composer);
	if (draft->is_aside)
		return;
	/* The user already writes, so the draft goes in front */
	if (gtk_text_buffer_get_char_count(composer->buffer) > 0 || composer->target) {
		if (draft->text[0] || draft->target)
			take_words_back(composer, draft);
		return;
	}
	composer->is_filling = TRUE;
	set_target(composer, draft->target, draft->is_edit);
	write_composer_text(composer, draft->text);
	composer->is_filling = FALSE;
}


static gboolean press_elsewhere(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	Composer *composer) {
	gboolean is_shortcut = (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) != 0;
	GtkWidget *view = get_writing_view(composer->field);

	if (is_shortcut || !g_unichar_isprint(gdk_keyval_to_unicode(key)) || gtk_widget_has_focus(view)
		|| !gtk_widget_get_mapped(view))
		return GDK_EVENT_PROPAGATE;
	gtk_widget_grab_focus(view);
	return gtk_event_controller_key_forward(controller, view);
}


void take_typing(Composer *composer, GtkWidget *widget) {
	GtkEventController *keys = gtk_event_controller_key_new();

	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_elsewhere), composer);
	gtk_widget_add_controller(widget, keys);
}


GtkWidget *get_composer_widget(Composer *composer) {
	return composer->box;
}


static void swap_aside(GSimpleAction *action, GVariant *parameter, gpointer data) {
	const guint FADE_MILLISECONDS = 200;
	Composer *composer = data;
	Written aside = composer->aside;

	gtk_revealer_set_transition_duration(GTK_REVEALER(composer->aside_revealer), FADE_MILLISECONDS);
	finish_formatting(composer->buffer);
	composer->aside = (Written){read_buffer_text(composer->buffer), NULL};
	g_set_object(&composer->aside.target, composer->target);
	swap_attachments(composer->attachments);
	write_composer_text(composer, aside.text ? aside.text : "");
	set_target(composer, aside.target, FALSE);
	keep_aside(composer->session, &(Draft){.text = composer->aside.text, .target = composer->aside.target});
	clear_written(&aside);
	focus_composer(composer);
}


static void add_keys(GtkWidget *field) {
	GtkEventController *keys = gtk_shortcut_controller_new();

	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(
		gtk_shortcut_trigger_parse_string(ASIDE_KEY), gtk_named_action_new("composer.swap-aside")));
	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(
		gtk_shortcut_trigger_parse_string(LONG_EDITOR_KEY), gtk_named_action_new("composer.open-window")));
	gtk_widget_add_controller(field, keys);
}


/* The words tell which message it is, and what becomes of the one in the box */
static gboolean describe_aside(GtkWidget *button, int x, int y, gboolean is_keyboard, GtkTooltip *tooltip,
	Composer *composer) {
	const glong MOST_LETTERS = 40;
	gboolean has_text = gtk_text_buffer_get_char_count(composer->buffer) > 0;
	g_autofree char *words = g_strdelimit(g_strstrip(g_strdup(composer->aside.text ? composer->aside.text : "")), "\n", ' ');

	if (!words[0])
		return GDK_EVENT_PROPAGATE;
	gboolean is_long = g_utf8_strlen(words, -1) > MOST_LETTERS;
	g_autofree char *start = is_long ? g_utf8_substring(words, 0, MOST_LETTERS) : g_strdup(words);
	g_autofree char *shown = g_strconcat(start, is_long ? "..." : "", NULL);
	g_autofree char *told = g_strdup_printf(has_text ? TEXT_SWAP_WORDS : TEXT_BRING_BACK_WORDS, shown);
	gtk_tooltip_set_text(tooltip, told);
	return GDK_EVENT_STOP;
}


/* It stands over the messages, outside the box that has the action */
static void create_aside_button(Composer *composer) {
	GtkWidget *button = create_corner_button("crimson-aside-symbolic", TEXT_BRING_BACK);

	gtk_widget_insert_action_group(button, "composer", G_ACTION_GROUP(composer->actions));
	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "composer.swap-aside");
	g_signal_connect(button, "query-tooltip", G_CALLBACK(describe_aside), composer);
	composer->aside_revealer = create_corner_revealer(button);
}


GtkWidget *get_aside_button(Composer *composer) {
	return composer->aside_revealer;
}


static void add_actions(Composer *composer) {
	static const GActionEntry ACTIONS[] = {
		{"send-files", choose_files, NULL, NULL, NULL, {0}},
		{"new-poll", write_poll, NULL, NULL, NULL, {0}},
		{"send-place", choose_place, NULL, NULL, NULL, {0}},
		{"open-window", open_window, NULL, NULL, NULL, {0}},
		{"send", send_written, NULL, NULL, NULL, {0}},
		{"swap-aside", swap_aside, NULL, NULL, NULL, {0}},
	};

	composer->actions = g_simple_action_group_new();
	g_action_map_add_action_entries(G_ACTION_MAP(composer->actions), ACTIONS, G_N_ELEMENTS(ACTIONS), composer);
	add_writing_actions(composer->field, G_ACTION_MAP(composer->actions));
	gtk_widget_insert_action_group(composer->box, "composer", G_ACTION_GROUP(composer->actions));
	add_keys(get_writing_view(composer->field));
}


void forget_unsent(Composer *composer) {
	forget_attachments(composer->attachments);
	forget_long_editors();
}


Composer *create_composer(Session *session, MediaCache *media, void (*sent)(gpointer data), gpointer data) {
	static const VoiceEvents VOICE_EVENTS = {send_voice, end_voice};
	Composer *composer = g_new0(Composer, 1);

	composer->session = session;
	composer->media = media;
	composer->sent = sent;
	composer->data = data;
	composer->attachments = create_attachments(session, media, follow_attachments, composer);
	composer->voice = create_voice_bar(session, media, &VOICE_EVENTS, composer);
	composer->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_add_css_class(composer->box, "composer-area");
	gtk_box_append(GTK_BOX(composer->box), create_target_bar(composer));
	gtk_box_append(GTK_BOX(composer->box), get_attachments_widget(composer->attachments));
	composer->modes = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(composer->modes), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_add_named(GTK_STACK(composer->modes), create_box(composer), "write");
	gtk_stack_add_named(GTK_STACK(composer->modes), get_voice_widget(composer->voice), "record");
	gtk_stack_add_named(GTK_STACK(composer->modes), create_closed_bar(composer), "closed");
	gtk_stack_set_vhomogeneous(GTK_STACK(composer->modes), FALSE);
	gtk_box_append(GTK_BOX(composer->box), composer->modes);
	follow_record_press(composer);
	add_actions(composer);
	create_aside_button(composer);
	g_signal_connect_swapped(composer->modes, "notify::visible-child", G_CALLBACK(show_aside), composer);
	return composer;
}


void free_composer(Composer *composer) {
	g_clear_handle_id(&composer->hold_timer, g_source_remove);
	forget_long_editors();
	g_clear_object(&composer->target);
	clear_written(&composer->before_edit);
	clear_written(&composer->aside);
	free_writing_field(composer->field);
	free_voice_bar(composer->voice);
	free_attachments(composer->attachments);
	g_object_unref(composer->actions);
	g_object_unref(composer->aside_menu);
	g_free(composer);
}
