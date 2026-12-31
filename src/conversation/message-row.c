#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "conversation/day-button.h"
#include "conversation/labels.h"
#include "conversation/link-card.h"
#include "conversation/message-menu.h"
#include "conversation/message-meta.h"
#include "conversation/message-people.h"
#include "conversation/message-row.h"
#include "conversation/shown-messages.h"
#include "conversation/message-text.h"
#include "conversation/place-card.h"
#include "conversation/seen-line.h"
#include "conversation/poll-row.h"
#include "conversation/sound-row.h"
#include "conversation/upload-ring.h"
#include "media/viewer.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "wall/tinted.h"
#include "widgets/css-class.h"
#include "widgets/hover-card.h"
#include "widgets/lift.h"
#include "widgets/marked-label.h"
#include "widgets/menu-popover.h"

/* A highlight takes half a second to fade in, and then stays for two */
#define HIGHLIGHT_MILLISECONDS 2500
#define TAIL_SIZE 10

typedef struct MessageRow MessageRow;

struct MessageRows {
	Session *session;
	ShownMessages *shown;
	MediaCache *media;
	const MessageRowEvents *events;
	gpointer data;
	gboolean names_senders;
	Player *player;
	/* The bound rows of messages and days, whose look follows the rows beside them */
	GHashTable *neighbour_rows;
	/* The ID of each message still being sent to the request of its picture, which changes once the server has it */
	GHashTable *sending_pictures;
	/* The ID of each message of a live place to its map, which moves to the row that shows the message */
	GHashTable *live_maps;
	GHashTable *text_states;
	/* The row of the line above the new messages, or NULL while it is out of view */
	MessageRow *marker_row;
	/* The row at the lower edge of the view, which keeps its sender's picture in sight, or NULL */
	MessageRow *held_row;
	/* The IDs of the messages that the user saw arrive, or closed the line over */
	GHashTable *watched;
	/* The ID of the first message under the line over the new messages when it last came in sight, or NULL. The line
	 * lights up for a moment then, and keeps its room, so nothing moves */
	char *line_over;
	gboolean is_line_lit;
	guint line_timer;
	/* The event ID of the message that glows, or NULL */
	char *glowing;
	guint glow_timer;
	/* The IDs of the messages the user selected, or NULL before the first */
	GHashTable *selected;
	/* The rows that the list view gave up. Making one takes longer than all else about it, so the next one is reused */
	GPtrArray *spare;
};

/* The widgets of one row, kept on the row so binding a message only sets texts and classes */
struct MessageRow {
	GtkWidget *box, *day, *change_frame, *change, *marker, *locked, *thread_head, *line, *avatar_place, *avatar, *tail, *bubble;
	GtkWidget *sender, *reply, *reply_sender, *reply_text, *reactions, *reactions_meta, *thread,
		*check, *line_frame, *seen, *picture_frame, *picture_room, *picture, *picture_button, *picture_failure, *picture_wait, *cover, *cover_text, *play, *file, *file_play, *file_icon, *file_name, *file_size;
	/* What lies over a picture while it is on its way: a veil with the size in its corner, and what stops it */
	GtkWidget *veil, *veil_size, *picture_ring, *file_ring;
	SoundRow *sound;
	PollRow *poll;
	LinkCard *link;
	PlaceCard *place;
	MessageText *text;
	/* Whether the message before or after this one belongs to the same run */
	gboolean continues, is_continued;
	/* NULL while the row is spare */
	GtkListItem *item;
	MessageRows *rows;
};

/* The reaction that a click toggles and that hovering tells about */
typedef struct {
	Session *session;
	char *event_id, *key;
} ReactionTarget;


/* A row that waits for its next message has none, and may still hear from what it showed */
static CrimsonMessage *get_message(MessageRow *row) {
	return row->item ? gtk_list_item_get_item(row->item) : NULL;
}


static void view_media(MessageRow *row) {
	CrimsonMessage *message = get_message(row);

	if (message && has_hidden_media(message))
		choose_picture(row->rows->session, message->event_id, TRUE);
	else if (message)
		view_message(row->box, row->rows->session, row->rows->media, message);
}


static void click_view(GtkButton *button, MessageRow *row) {
	view_media(row);
}


static void click_save_file(GtkButton *button, MessageRow *row) {
	CrimsonMessage *message = get_message(row);

	if (message)
		ask_where_to_save(GTK_WIDGET(button), row->rows->session, message->media_name, message->media_file);
}


/* One of unknown size keeps the same height once it is there, so nothing moves up or down */
static void size_picture(MessageRow *row, CrimsonMessage *message) {
	const int LARGEST_SIDE = 240, SMALLEST_SIDE = 32, UNKNOWN_HEIGHT = 160, WIDEST_UNKNOWN = 284;
	const int COVER_WIDTH = 120, COVER_HEIGHT = 80;
	GdkPaintable *shown = gtk_picture_get_paintable(GTK_PICTURE(row->picture));
	double shape = shown ? gdk_paintable_get_intrinsic_aspect_ratio(shown) : 0;
	int width = shape > 0 ? CLAMP((int)(UNKNOWN_HEIGHT * shape), SMALLEST_SIDE, WIDEST_UNKNOWN) : LARGEST_SIDE;
	int height = UNKNOWN_HEIGHT;

	if (message->media_width > 0 && message->media_height > 0) {
		double scale = MIN(1.0, (double)LARGEST_SIDE / MAX(message->media_width, message->media_height));
		width = MAX(SMALLEST_SIDE, (int)(message->media_width * scale));
		height = MAX(SMALLEST_SIDE, (int)(message->media_height * scale));
	}
	gtk_widget_set_size_request(row->picture_room, width, height);
	/* A small picture only has room for the sign */
	gtk_widget_set_visible(row->cover_text, width >= COVER_WIDTH && height >= COVER_HEIGHT);
}


/* The button to play a video takes the same place */
static void show_picture_wait(MessageRow *row, gboolean has_failed) {
	CrimsonMessage *message = get_message(row);
	gboolean is_there = gtk_picture_get_paintable(GTK_PICTURE(row->picture)) != NULL;

	gtk_widget_set_visible(row->picture_wait, message && message->media_preview[0] && message->media_kind == MEDIA_IMAGE
		&& !message->is_sending && !is_there && !has_failed);
}


static void hide_picture_failure(MessageRow *row) {
	gtk_widget_set_visible(row->picture_failure, FALSE);
	gtk_widget_set_tooltip_text(row->picture_button, NULL);
}


static void follow_picture(GtkPicture *picture, GParamSpec *spec, MessageRow *row) {
	CrimsonMessage *message = get_message(row);

	hide_picture_failure(row);
	show_picture_wait(row, FALSE);
	if (message)
		size_picture(row, message);
}


/* The button to play a video takes the same place, and says enough */
static void show_picture_failure(GtkWidget *picture, gpointer data) {
	MessageRow *row = data;

	gtk_widget_set_visible(row->picture_failure, !gtk_widget_get_visible(row->play));
	show_picture_wait(row, TRUE);
	gtk_widget_set_tooltip_text(row->picture_button, TEXT_CANNOT_SHOW);
}


static void click_stop_upload(GtkButton *button, MessageRow *row) {
	CrimsonMessage *message = get_message(row);

	if (!message || !message->is_sending)
		return;
	gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
	resolve_unsent(row->rows->session, row->rows->session->open_room_id, message->transaction, FALSE);
}


static GtkWidget *create_veil(MessageRow *row) {
	GtkWidget *veil = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	row->veil_size = gtk_label_new(NULL);
	gtk_widget_add_css_class(row->veil_size, "osd");
	gtk_widget_add_css_class(row->veil_size, "upload-size");
	gtk_widget_add_css_class(row->veil_size, "numeric");
	gtk_widget_set_halign(row->veil_size, GTK_ALIGN_START);
	gtk_widget_set_valign(row->veil_size, GTK_ALIGN_START);
	gtk_box_append(GTK_BOX(veil), row->veil_size);
	gtk_widget_add_css_class(veil, "upload-veil");
	gtk_widget_set_can_target(veil, FALSE);
	return veil;
}


/* Lies over the place of a picture that waits until the user asks for it */
static GtkWidget *create_cover(MessageRow *row) {
	GtkWidget *cover = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT);
	GtkWidget *icon = gtk_image_new_from_icon_name("view-conceal-symbolic");

	row->cover_text = gtk_label_new(NULL);
	gtk_image_set_icon_size(GTK_IMAGE(icon), GTK_ICON_SIZE_LARGE);
	gtk_box_append(GTK_BOX(cover), icon);
	gtk_box_append(GTK_BOX(cover), row->cover_text);
	gtk_widget_set_halign(cover, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(cover, GTK_ALIGN_CENTER);
	gtk_widget_set_can_target(cover, FALSE);
	return cover;
}


static GtkWidget *create_picture(MessageRow *row) {
	GtkWidget *picture = gtk_picture_new();

	gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_COVER);
	gtk_widget_set_overflow(picture, GTK_OVERFLOW_HIDDEN);
	gtk_widget_add_css_class(picture, "message-picture");
	follow_media_failure(picture, show_picture_failure, row);
	g_signal_connect(picture, "notify::paintable", G_CALLBACK(follow_picture), row);
	return picture;
}


/* The room gives the size, since the picture alone asks for all of its own pixels */
static GtkWidget *create_picture_room(MessageRow *row) {
	GtkWidget *room = gtk_overlay_new();

	gtk_overlay_add_overlay(GTK_OVERLAY(room), row->picture);
	return room;
}


static GtkWidget *create_picture_button(MessageRow *row) {
	GtkWidget *button = gtk_button_new();

	gtk_button_set_child(GTK_BUTTON(button), row->picture_room);
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_add_css_class(button, "message-picture-button");
	g_signal_connect(button, "clicked", G_CALLBACK(click_view), row);
	return button;
}


/* A file shows its kind, name and size, and saves where the user picks */
static GtkWidget *create_file_row(MessageRow *row) {
	/* As large as the button that plays a video, so nothing moves when one takes the place of another */
	const int SIGN_SIZE = 34;
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *save = gtk_button_new_from_icon_name("document-save-symbolic");
	gtk_widget_set_focus_on_click(save, FALSE);

	row->file_icon = gtk_image_new_from_icon_name("text-x-generic-symbolic");
	gtk_image_set_icon_size(GTK_IMAGE(row->file_icon), GTK_ICON_SIZE_LARGE);
	row->file_name = create_label("message-file-name");
	gtk_label_set_ellipsize(GTK_LABEL(row->file_name), PANGO_ELLIPSIZE_MIDDLE);
	gtk_label_set_wrap(GTK_LABEL(row->file_name), FALSE);
	row->file_size = create_label("message-file-size");
	gtk_widget_add_css_class(row->file_size, "numeric");
	gtk_box_append(GTK_BOX(texts), row->file_name);
	gtk_box_append(GTK_BOX(texts), row->file_size);
	gtk_widget_set_hexpand(texts, TRUE);
	gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
	gtk_widget_set_tooltip_text(save, TEXT_SAVE);
	gtk_widget_add_css_class(save, "flat");
	gtk_widget_add_css_class(save, "circular");
	gtk_widget_set_valign(save, GTK_ALIGN_CENTER);
	g_signal_connect(save, "clicked", G_CALLBACK(click_save_file), row);
	gtk_widget_set_size_request(row->file_icon, SIGN_SIZE, SIGN_SIZE);
	row->file_ring = create_upload_ring(SIGN_SIZE, G_CALLBACK(click_stop_upload), row);
	gtk_box_append(GTK_BOX(box), row->file_ring);
	gtk_box_append(GTK_BOX(box), row->file_icon);
	row->file_play = gtk_button_new_from_icon_name("media-playback-start-symbolic");
	gtk_widget_set_focus_on_click(row->file_play, FALSE);
	gtk_widget_set_tooltip_text(row->file_play, TEXT_PLAY);
	gtk_widget_add_css_class(row->file_play, "circular");
	gtk_widget_set_valign(row->file_play, GTK_ALIGN_CENTER);
	g_signal_connect(row->file_play, "clicked", G_CALLBACK(click_view), row);
	gtk_box_append(GTK_BOX(box), row->file_play);
	gtk_box_append(GTK_BOX(box), texts);
	gtk_box_append(GTK_BOX(box), save);
	gtk_widget_add_css_class(box, "message-file");
	gtk_widget_add_css_class(box, "upload-area");
	return box;
}


static gboolean is_selected(MessageRows *rows, CrimsonMessage *message) {
	return rows->selected && g_hash_table_contains(rows->selected, message->id);
}


static void open_row_menu(GtkWidget *box, double x, double y, gpointer data) {
	MessageRow *row = data;
	CrimsonMessage *message = get_message(row);

	if (!is_bubble(message))
		return;
	if (is_selected(row->rows, message))
		row->rows->events->open_selected_menu(row->box, x, y, row->rows->data);
	else
		show_message_menu(row->box, x, y, message, row->rows->session, row->rows->events->compose, row->rows->data);
}


static void click_reply(GtkGestureClick *gesture, int presses, double x, double y, MessageRow *row) {
	CrimsonMessage *message = get_message(row);

	if (message)
		row->rows->events->seek(message->reply_id, row->rows->data);
}


static void show_sender_page(MessageRow *row) {
	CrimsonMessage *message = get_message(row);

	if (message)
		gtk_widget_activate_action(row->box, "win.show-person", "(sss)", message->sender_id, message->sender,
			message->avatar);
}


static void click_sender(GtkGestureClick *gesture, int presses, double x, double y, MessageRow *row) {
	show_sender_page(row);
}


static void open_old_room(MessageRow *row) {
	gtk_widget_activate_action(row->box, "win.open-link", "s", get_message(row)->old_room);
}


/* A change names whoever it is about and may lead to the old room */
static gboolean follow_change_link(GtkLabel *label, const char *address, MessageRow *row) {
	if (g_str_equal(address, get_message(row)->old_room))
		open_old_room(row);
	else
		show_sender_page(row);
	return GDK_EVENT_STOP;
}


/* The sender's name and picture open their page */
static void open_sender_on_click(MessageRow *row, GtkWidget *widget) {
	GtkGesture *click = gtk_gesture_click_new();

	g_signal_connect(click, "released", G_CALLBACK(click_sender), row);
	gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(click));
	gtk_widget_set_cursor_from_name(widget, "pointer");
}


/* A folded run of changes shows as its first one, which says how many more it holds */
static char *describe_change(CrimsonMessage *message) {
	guint more = (guint)message->more_changes;

	return more > 0 ? g_strdup_printf(TEXT_MORE_CHANGES(more), message->markup, more) : g_strdup(message->markup);
}


static void show_change_row(MessageRow *row) {
	CrimsonMessage *message = get_message(row);
	g_autofree char *change = describe_change(message);
	g_autofree char *old_room = message->old_room[0]
		? g_markup_printf_escaped("\n<a href=\"%s\"><b><u>%s</u></b></a>", message->old_room, TEXT_OPEN_OLD_ROOM) : g_strdup("");
	g_autofree char *markup = g_strconcat(change, old_room, NULL);

	gtk_label_set_markup(GTK_LABEL(row->change), markup);
	gtk_widget_set_cursor_from_name(row->change_frame, message->is_in_run ? "pointer" : NULL);
}


static gboolean show_change_time(GtkWidget *change, int x, int y, gboolean is_keyboard, GtkTooltip *tooltip, MessageRow *row) {
	CrimsonMessage *message = get_message(row);
	g_autofree char *moment = describe_moment(message->time);

	gtk_tooltip_set_text(tooltip, moment);
	return TRUE;
}


static guint get_place_in_chat(MessageRow *row) {
	return get_first_shown(row->rows->shown) + gtk_list_item_get_position(row->item);
}


/* The line stays where it is while its run opens or closes, unless the run ends the chat */
static void toggle_run(MessageRow *row) {
	GListModel *messages = G_LIST_MODEL(row->rows->session->messages);
	CrimsonMessage *line = get_message(row);
	guint end = get_place_in_chat(row) + 1, count = g_list_model_get_n_items(messages);

	if (!line->is_in_run)
		return;
	for (gboolean is_run = TRUE; is_run && end < count; end += is_run) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, end);
		is_run = message->is_in_run;
	}
	row->rows->events->run_toggled(end == count, row->rows->data);
	toggle_change_run(row->rows->session, line->id);
}


static void click_change(GtkGestureClick *click, int presses, double x, double y, gpointer data) {
	MessageRow *row = data;

	if (presses == 1 && !gtk_label_get_current_uri(GTK_LABEL(row->change)))
		toggle_run(row);
}


/* The time of a live place is up, which the row may no longer show */
static void refresh_live_text(gpointer data) {
	MessageRow *row = data;
	CrimsonMessage *message = get_message(row);

	if (!message || !message->is_live_place)
		return;
	describe_live_place(message);
	show_message_text(row->text, message);
	show_place_card(row->place, message);
}


static MessageRow *create_row(MessageRows *rows) {
	const int PICTURE_RING_SIZE = 48;
	MessageRow *row = g_new0(MessageRow, 1);
	GtkWidget *box = row->box = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));

	row->rows = rows;
	/* Enter on its row opens it too */
	row->day = create_day_button(rows->session);
	row->change = create_centered_label("message-change");
	/* A label with links resets its own mouse pointer, so the frame around it holds the hand */
	row->change_frame = adw_bin_new();
	gtk_widget_set_halign(row->change_frame, GTK_ALIGN_CENTER);
	adw_bin_set_child(ADW_BIN(row->change_frame), row->change);
	g_signal_connect(row->change, "activate-link", G_CALLBACK(follow_change_link), row);
	gtk_widget_set_has_tooltip(row->change, TRUE);
	g_signal_connect(row->change, "query-tooltip", G_CALLBACK(show_change_time), row);
	GtkGesture *click = gtk_gesture_click_new();
	g_signal_connect(click, "released", G_CALLBACK(click_change), row);
	gtk_widget_add_controller(row->change, GTK_EVENT_CONTROLLER(click));
	row->marker = gtk_button_new_with_label(TEXT_NEW_MESSAGES);
	gtk_widget_set_focus_on_click(row->marker, FALSE);
	gtk_widget_set_focusable(row->marker, FALSE);
	gtk_widget_add_css_class(row->marker, "message-marker");
	g_signal_connect_swapped(row->marker, "clicked", G_CALLBACK(close_new_line), rows);
	row->thread_head = create_centered_label("thread-head");
	/* A locked message opens the guide that unlocks it */
	row->locked = gtk_button_new_with_label(TEXT_LOCKED_MESSAGE);
	gtk_widget_set_focus_on_click(row->locked, FALSE);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(row->locked), "win.unlock-messages");
	gtk_widget_set_halign(row->locked, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(row->locked, "message-locked");
	row->sender = create_label("message-sender");
	gtk_widget_set_halign(row->sender, GTK_ALIGN_START);
	row->reply_sender = create_label("message-reply-sender");
	row->reply_text = create_label("message-reply-text");
	gtk_label_set_ellipsize(GTK_LABEL(row->reply_text), PANGO_ELLIPSIZE_END);
	gtk_label_set_lines(GTK_LABEL(row->reply_text), 2);
	row->reply = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_add_css_class(row->reply, "message-reply");
	gtk_box_append(GTK_BOX(row->reply), row->reply_sender);
	gtk_box_append(GTK_BOX(row->reply), create_marked_label(row->reply_text));
	GtkGesture *reply_click = gtk_gesture_click_new();
	g_signal_connect(reply_click, "released", G_CALLBACK(click_reply), row);
	gtk_widget_add_controller(row->reply, GTK_EVENT_CONTROLLER(reply_click));
	gtk_widget_set_cursor_from_name(row->reply, "pointer");
	row->picture = create_picture(row);
	row->picture_room = create_picture_room(row);
	row->picture_button = create_picture_button(row);
	row->picture_failure = gtk_image_new_from_icon_name("image-missing-symbolic");
	gtk_image_set_icon_size(GTK_IMAGE(row->picture_failure), GTK_ICON_SIZE_LARGE);
	gtk_widget_set_can_target(row->picture_failure, FALSE);
	row->picture_wait = create_loading_spinner();
	gtk_widget_set_can_target(row->picture_wait, FALSE);
	row->cover = create_cover(row);
	/* A video shows its first moment under a button to play it */
	row->play = gtk_button_new_from_icon_name("media-playback-start-symbolic");
	gtk_widget_set_focus_on_click(row->play, FALSE);
	gtk_widget_set_tooltip_text(row->play, TEXT_PLAY);
	gtk_widget_add_css_class(row->play, "osd");
	gtk_widget_add_css_class(row->play, "circular");
	gtk_widget_set_halign(row->play, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(row->play, GTK_ALIGN_CENTER);
	g_signal_connect(row->play, "clicked", G_CALLBACK(click_view), row);
	row->picture_frame = gtk_overlay_new();
	gtk_overlay_set_child(GTK_OVERLAY(row->picture_frame), row->picture_button);
	gtk_overlay_add_overlay(GTK_OVERLAY(row->picture_frame), row->picture_failure);
	gtk_overlay_add_overlay(GTK_OVERLAY(row->picture_frame), row->picture_wait);
	gtk_overlay_add_overlay(GTK_OVERLAY(row->picture_frame), row->cover);
	gtk_overlay_add_overlay(GTK_OVERLAY(row->picture_frame), row->play);
	row->veil = create_veil(row);
	row->picture_ring = create_upload_ring(PICTURE_RING_SIZE, G_CALLBACK(click_stop_upload), row);
	gtk_widget_add_css_class(row->picture_ring, "osd");
	gtk_overlay_add_overlay(GTK_OVERLAY(row->picture_frame), row->veil);
	gtk_overlay_add_overlay(GTK_OVERLAY(row->picture_frame), row->picture_ring);
	/* No wider than its picture, which the veil covers whole */
	gtk_widget_set_halign(row->picture_frame, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(row->picture_frame, "upload-area");
	row->place = create_place_card(rows->session, rows->media, rows->live_maps, refresh_live_text, row);
	row->sound = create_sound_row(rows->player, G_CALLBACK(click_stop_upload), row);
	row->file = create_file_row(row);
	row->poll = create_poll_row(rows->session);
	row->link = create_link_card(rows->session, rows->media);
	row->reactions = adw_wrap_box_new();
	adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(row->reactions), SPACING_HAIRLINE);
	adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(row->reactions), SPACING_HAIRLINE);
	gtk_widget_add_css_class(row->reactions, "message-reactions");
	/* The time takes what the last line of reactions leaves, which may not widen the bubble */
	row->reactions_meta = create_message_meta(rows->session);
	gtk_widget_set_margin_start(row->reactions_meta, SPACING_SNUG);
	gtk_widget_set_valign(row->reactions_meta, GTK_ALIGN_CENTER);
	gtk_widget_set_hexpand(row->reactions_meta, TRUE);
	gtk_widget_set_hexpand(row->reactions, FALSE);
	adw_wrap_box_append(ADW_WRAP_BOX(row->reactions), row->reactions_meta);
	/* The count of replies opens the thread */
	row->thread = gtk_button_new();
	gtk_widget_set_focus_on_click(row->thread, FALSE);
	gtk_widget_add_css_class(row->thread, "flat");
	gtk_widget_add_css_class(row->thread, "message-thread");
	gtk_widget_set_halign(row->thread, GTK_ALIGN_START);
	/* The action takes the message's id, so the button gets a target before its action, which GTK checks at once */
	gtk_actionable_set_action_target(GTK_ACTIONABLE(row->thread), "s", "");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(row->thread), "win.open-thread");
	row->text = create_message_text(rows->session, rows->media, rows->text_states);
	GtkWidget *parts[] = {row->sender, row->reply, row->picture_frame, get_place_widget(row->place),
		get_sound_widget(row->sound), row->file, get_poll_widget(row->poll), get_text_widget(row->text),
		get_link_widget(row->link), row->reactions, row->thread};
	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_HAIRLINE);
	for (guint index = 0; index < G_N_ELEMENTS(parts); index++)
		gtk_box_append(GTK_BOX(content), parts[index]);
	row->bubble = create_tinted(content, TINT_BEHIND);
	gtk_widget_add_css_class(row->bubble, "message-bubble");
	/* A click beside the bubble means its message too. The text of a bubble is selectable and has a menu of its own,
	 * which this one replaces */
	follow_menu_presses(box, open_row_menu, row);
	gtk_box_append(GTK_BOX(box), row->day);
	gtk_box_append(GTK_BOX(box), row->change_frame);
	gtk_box_append(GTK_BOX(box), row->marker);
	gtk_box_append(GTK_BOX(box), row->locked);
	/* In a group, the sender's picture sits by the last bubble of their run, as in Telegram */
	row->avatar = adw_avatar_new(MESSAGE_AVATAR_SIZE, NULL, TRUE);
	row->avatar_place = crimson_lift_new(row->avatar);
	gtk_widget_set_valign(row->avatar_place, GTK_ALIGN_END);
	gtk_widget_add_css_class(row->avatar_place, "message-avatar");
	open_sender_on_click(row, row->avatar);
	open_sender_on_click(row, row->sender);
	row->line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	/* The last bubble of a run points at its sender */
	GtkWidget *tail = gtk_image_new_from_icon_name("crimson-tail-symbolic");
	gtk_image_set_pixel_size(GTK_IMAGE(tail), TAIL_SIZE);
	row->tail = create_tinted(tail, TINT_IN_SHAPE);
	gtk_widget_set_valign(row->tail, GTK_ALIGN_END);
	gtk_widget_add_css_class(row->tail, "message-tail");
	/* The bubble's shadow falls under what comes after it, so the tail flows out of the bubble */
	gtk_box_append(GTK_BOX(row->line), row->bubble);
	gtk_box_append(GTK_BOX(row->line), row->tail);
	gtk_box_append(GTK_BOX(row->line), row->avatar_place);
	gtk_widget_set_halign(row->line, GTK_ALIGN_END);
	/* While messages are selected, a check shows at the end of each, over room that is always free or that the user's own
	 * bubbles move out of, so no text wraps anew */
	row->check = gtk_check_button_new();
	gtk_widget_add_css_class(row->check, "selection-mode");
	gtk_widget_set_can_target(row->check, FALSE);
	/* A check button says that it took the keyboard even when it cannot, and Tab would end there */
	gtk_widget_set_can_focus(row->check, FALSE);
	gtk_widget_set_valign(row->check, GTK_ALIGN_END);
	gtk_widget_set_halign(row->check, GTK_ALIGN_END);
	gtk_widget_add_css_class(row->check, "message-check");
	gtk_widget_add_css_class(row->line, "message-line");
	row->line_frame = gtk_overlay_new();
	gtk_overlay_set_child(GTK_OVERLAY(row->line_frame), row->line);
	gtk_overlay_add_overlay(GTK_OVERLAY(row->line_frame), row->check);
	gtk_box_append(GTK_BOX(box), row->line_frame);
	row->seen = crimson_seen_line_new(rows->session);
	/* It ends where the user's own bubbles do */
	gtk_widget_set_margin_end(row->seen, TAIL_SIZE);
	gtk_box_append(GTK_BOX(box), row->seen);
	gtk_box_append(GTK_BOX(box), row->thread_head);
	return row;
}


static void free_row(gpointer data) {
	MessageRow *row = data;

	g_object_unref(row->box);
	g_free(row);
}


static void set_up_row(GtkSignalListItemFactory *factory, GtkListItem *item, MessageRows *rows) {
	GPtrArray *spare = rows->spare;
	MessageRow *row = spare->len > 0 ? g_ptr_array_steal_index_fast(spare, spare->len - 1) : create_row(rows);

	row->item = item;
	g_object_set_data(G_OBJECT(row->box), "item", item);
	g_object_set_data(G_OBJECT(item), "row", row);
	gtk_list_item_set_child(item, row->box);
	gtk_list_item_set_activatable(item, FALSE);
	gtk_list_item_set_selectable(item, FALSE);
}


static void put_row_away(GtkSignalListItemFactory *factory, GtkListItem *item, MessageRows *rows) {
	MessageRow *row = g_object_steal_data(G_OBJECT(item), "row");

	gtk_list_item_set_child(item, NULL);
	row->item = NULL;
	g_ptr_array_add(rows->spare, row);
}


static void free_reaction_target(gpointer data, GClosure *closure) {
	ReactionTarget *target = data;
	g_free(target->event_id);
	g_free(target->key);
	g_free(target);
}


static void toggle_clicked_reaction(GtkButton *button, ReactionTarget *target) {
	toggle_reaction(target->session, target->event_id, target->key);
}


static void ask_reactors(GtkWidget *button, gpointer data) {
	ReactionTarget *target = data;
	find_reactors(target->session, target->event_id);
}


static GtkWidget *create_card(GtkWidget *button, gpointer data) {
	ReactionTarget *target = data;
	return create_reactors_card(target->session, target->event_id, target->key);
}


/* A reaction holds any text its sender likes, and some apps send a picture */
static GtkWidget *create_reaction_button(MessageRows *rows, const char *event_id, GVariant *reaction) {
	static const HoverCardEvents CARD = {ask_reactors, create_card};
	const int REACTION_SIZE = 20, MOST_CHARACTERS = 16;
	g_auto(GVariantDict) fields = G_VARIANT_DICT_INIT(reaction);
	const char *key = "", *picture_request = "";
	gint64 count = 0;
	gboolean is_own = FALSE;

	g_variant_dict_lookup(&fields, "key", "&s", &key);
	g_variant_dict_lookup(&fields, "picture", "&s", &picture_request);
	g_variant_dict_lookup(&fields, "count", "x", &count);
	g_variant_dict_lookup(&fields, "is-own", "b", &is_own);
	g_autofree char *number = g_strdup_printf("%" G_GINT64_FORMAT, count);
	GtkWidget *button = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_TIGHT);
	/* One that has to wait has no request */
	gboolean is_picture = g_str_has_prefix(key, "mxc://");
	GtkWidget *face = is_picture ? gtk_image_new_from_icon_name("image-x-generic-symbolic") : gtk_label_new(key);
	if (is_picture) {
		gtk_image_set_pixel_size(GTK_IMAGE(face), REACTION_SIZE);
		if (picture_request[0])
			show_cached_media(rows->media, face, picture_request);
	} else {
		gtk_label_set_ellipsize(GTK_LABEL(face), PANGO_ELLIPSIZE_END);
		gtk_label_set_max_width_chars(GTK_LABEL(face), MOST_CHARACTERS);
	}
	gtk_box_append(GTK_BOX(box), face);
	gtk_box_append(GTK_BOX(box), gtk_label_new(number));
	gtk_button_set_child(GTK_BUTTON(button), box);
	ReactionTarget *target = g_new(ReactionTarget, 1);
	*target = (ReactionTarget){rows->session, g_strdup(event_id), g_strdup(key)};
	g_signal_connect_data(button, "clicked", G_CALLBACK(toggle_clicked_reaction), target, free_reaction_target, 0);
	add_hover_card(button, &CARD, G_LIST_MODEL(rows->session->reactors), target);
	gtk_widget_add_css_class(button, "message-reaction");
	/* The keyboard stays in the message being written */
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_set_can_target(button, !rows->session->previewed_room);
	gtk_widget_set_focusable(button, !rows->session->previewed_room);
	if (is_own)
		gtk_widget_add_css_class(button, "own");
	gtk_accessible_update_state(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_STATE_PRESSED,
		is_own ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
	return button;
}


static void show_reactions(MessageRow *row, CrimsonMessage *message) {
	gsize count = g_variant_n_children(message->reactions);

	for (GtkWidget *child; (child = gtk_widget_get_first_child(row->reactions)) != row->reactions_meta;)
		adw_wrap_box_remove(ADW_WRAP_BOX(row->reactions), child);
	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(message->reactions, index);
		g_autoptr(GVariant) reaction = g_variant_get_variant(boxed);
		adw_wrap_box_insert_child_after(ADW_WRAP_BOX(row->reactions),
			create_reaction_button(row->rows, message->event_id, reaction),
			gtk_widget_get_prev_sibling(row->reactions_meta));
	}
	show_message_meta(row->reactions_meta, row->rows->session, message);
	gtk_widget_set_visible(row->reactions_meta, !is_bare_emoji(message));
	gtk_widget_set_visible(row->reactions, has_line_below_text(message));
}


static void show_thread(MessageRow *row, CrimsonMessage *message) {
	guint count = (guint)message->thread_replies;
	g_autofree char *replies = g_strdup_printf(TEXT_THREAD_REPLIES(count), count);

	/* Inside its own thread, the first message leads nowhere new */
	gboolean is_open_thread = g_strcmp0(message->event_id, row->rows->session->open_thread_id) == 0;

	gtk_button_set_label(GTK_BUTTON(row->thread), replies);
	gtk_label_set_text(GTK_LABEL(row->thread_head), replies);
	gtk_actionable_set_action_target(GTK_ACTIONABLE(row->thread), "s", message->event_id);
	gtk_widget_set_visible(row->thread, message->thread_replies > 0 && message->event_id[0] && !is_open_thread);
}


/* A picture keeps its shape inside the largest square, so the bubble has its final size before the bytes arrive.
 * The square fits a bubble in the narrowest window */
static void show_media(MessageRow *row, CrimsonMessage *message) {
	gboolean is_hidden = has_hidden_media(message), has_picture = message->media_preview[0] || is_hidden;
	gboolean is_video = message->media_kind == MEDIA_VIDEO, is_sound = message->media_kind == MEDIA_AUDIO;
	gboolean has_file_row = message->media_kind == MEDIA_FILE || (is_video && !has_picture);

	gtk_widget_set_visible(row->picture_frame, has_picture);
	gtk_widget_set_visible(row->play, is_video && !is_hidden);
	gtk_widget_set_visible(row->cover, is_hidden);
	set_css_class(row->picture_frame, "covered", is_hidden);
	gtk_label_set_text(GTK_LABEL(row->cover_text), is_video ? TEXT_SHOW_VIDEO : TEXT_SHOW_PICTURE);
	gtk_widget_set_visible(get_sound_widget(row->sound), is_sound);
	if (is_sound)
		show_sound(row->sound, message);
	hide_picture_failure(row);
	gtk_accessible_update_property(GTK_ACCESSIBLE(row->picture_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
		is_hidden ? gtk_label_get_text(GTK_LABEL(row->cover_text)) : message->media_name, -1);
	gtk_widget_set_tooltip_text(row->picture_button, is_hidden ? gtk_label_get_text(GTK_LABEL(row->cover_text)) : NULL);
	const char *sent_as = g_hash_table_lookup(row->rows->sending_pictures, message->id);
	show_picture_wait(row, FALSE);
	show_media_over(row->rows->media, row->picture, message->media_preview, sent_as && !is_hidden ? sent_as : "");
	if (has_picture && !message->event_id[0])
		g_hash_table_replace(row->rows->sending_pictures, g_strdup(message->id), g_strdup(message->media_preview));
	if (has_picture)
		size_picture(row, message);
	gtk_widget_set_visible(row->file, has_file_row);
	if (!has_file_row)
		return;
	g_autofree char *size = message->media_size > 0 ? g_format_size(message->media_size) : g_strdup("");
	gtk_widget_set_visible(row->file_icon, !is_video);
	gtk_widget_set_visible(row->file_play, is_video);
	gtk_label_set_text(GTK_LABEL(row->file_name), message->media_name);
	gtk_label_set_text(GTK_LABEL(row->file_size), size);
	gtk_widget_set_visible(row->file_size, size[0] != '\0');
}


static void show_upload_progress(MessageRow *row, CrimsonMessage *message) {
	double progress = (double)message->upload_sent / (double)message->upload_total;
	g_autofree char *sent = describe_upload(message);

	set_upload_progress(row->picture_ring, progress);
	set_upload_progress(row->file_ring, progress);
	gtk_label_set_text(GTK_LABEL(row->veil_size), sent);
	if (message->media_kind == MEDIA_AUDIO)
		show_sound_upload(row->sound, TRUE);
	else
		gtk_label_set_text(GTK_LABEL(row->file_size), sent);
}


static void show_upload_signs(MessageRow *row, gboolean is_shown) {
	gtk_widget_set_visible(row->veil, is_shown);
	gtk_widget_set_visible(row->picture_ring, is_shown);
	gtk_widget_set_visible(row->file_ring, is_shown);
	gtk_widget_set_sensitive(row->picture_ring, TRUE);
	gtk_widget_set_sensitive(row->file_ring, TRUE);
	if (!is_shown)
		return;
	gtk_widget_set_visible(row->play, FALSE);
	gtk_widget_set_visible(row->file_icon, FALSE);
	gtk_widget_set_visible(row->file_play, FALSE);
}


/* Shows from the first frame, since a file that looks sent invites a click, which would then hit the cross */
static void show_upload_state(MessageRow *row, CrimsonMessage *message) {
	gboolean is_uploading = message->is_sending && message->upload_total > 0;

	show_upload_signs(row, is_uploading);
	if (message->media_kind == MEDIA_AUDIO)
		show_sound_upload(row->sound, is_uploading);
	if (is_uploading)
		show_upload_progress(row, message);
}


void refresh_upload(MessageRows *rows, CrimsonMessage *message) {
	GHashTableIter iter;
	gpointer key;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		MessageRow *row = key;
		if (get_message(row) == message)
			show_upload_progress(row, message);
	}
}


void refresh_readers(MessageRows *rows, GtkWidget *view, gboolean is_first) {
	g_autoptr(GHashTable) places = is_first ? NULL : g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	GHashTableIter iter;
	gpointer key;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (places && g_hash_table_iter_next(&iter, &key, NULL))
		crimson_seen_line_note(CRIMSON_SEEN_LINE(((MessageRow *)key)->seen), view, places);
	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		MessageRow *row = key;
		CrimsonMessage *message = get_message(row);
		if (is_bubble(message))
			crimson_seen_line_show(CRIMSON_SEEN_LINE(row->seen), message, view, places);
	}
}


gboolean is_bubble(CrimsonMessage *message) {
	return message && message->kind == MESSAGE_TEXT && !message->is_encrypted_failure;
}


/* A sender's messages this close together read as one run, with the name once */
static gboolean is_same_run(CrimsonMessage *message, CrimsonMessage *other) {
	const gint64 RUN_GAP_MS = 10 * 60 * 1000;

	return is_bubble(message) && is_bubble(other) && g_str_equal(message->sender_id, other->sender_id)
		&& ABS(message->time - other->time) < RUN_GAP_MS;
}


/* The name of whoever runs the chat has their role beside it, in a look that no name can take */
static void show_sender_name(MessageRow *row) {
	CrimsonMessage *message = get_message(row);
	const char *role = g_hash_table_lookup(row->rows->session->roles, message->sender_id);
	g_autofree char *name = g_markup_escape_text(message->sender, -1);
	g_autofree char *label = role ? g_markup_printf_escaped("  <span weight='normal' alpha='75%%'>%s</span>", role) : NULL;
	g_autofree char *markup = g_strconcat(name, label, NULL);

	gtk_label_set_markup(GTK_LABEL(row->sender), markup);
}


/* The other bubbles of the run keep the picture's room, so the run lines up */
static void show_sender_picture(MessageRow *row) {
	CrimsonMessage *message = get_message(row);
	gboolean is_shown = !row->is_continued || row->rows->held_row == row;

	gtk_widget_set_opacity(row->avatar_place, is_shown ? 1 : 0);
	gtk_widget_set_can_target(row->avatar_place, is_shown);
	if (is_shown && gtk_widget_get_visible(row->avatar_place))
		show_avatar(ADW_AVATAR(row->avatar), message->sender_id, message->sender, message->avatar);
}


/* Only what someone else wrote while the user was away is new, not the user's own messages or a change */
static guint find_new_after(MessageRows *rows, guint marker) {
	GListModel *messages = G_LIST_MODEL(rows->session->messages);
	guint count = g_list_model_get_n_items(messages);

	for (guint index = marker + 1; index < count; index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index);
		if (g_hash_table_contains(rows->watched, message->id))
			break;
		if (message->kind == MESSAGE_TEXT && !message->is_own)
			return index;
	}
	return GTK_INVALID_LIST_POSITION;
}


static gboolean has_new_after(MessageRows *rows, guint marker) {
	return find_new_after(rows, marker) != GTK_INVALID_LIST_POSITION;
}


guint find_first_new(MessageRows *rows) {
	GListModel *messages = G_LIST_MODEL(rows->session->messages);
	guint count = g_list_model_get_n_items(messages);

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index);
		if (message->kind == MESSAGE_READ_MARKER)
			return find_new_after(rows, index);
	}
	return GTK_INVALID_LIST_POSITION;
}


/* The line over new messages takes no room while there are none, so the message behind it is the neighbour then */
static CrimsonMessage *get_neighbour(MessageRow *row, int step) {
	GListModel *messages = G_LIST_MODEL(row->rows->session->messages);
	guint position = get_place_in_chat(row) + (guint)step;
	CrimsonMessage *neighbour = g_list_model_get_item(messages, position);

	if (!neighbour || neighbour->kind != MESSAGE_READ_MARKER || has_new_after(row->rows, position))
		return neighbour;
	g_object_unref(neighbour);
	return g_list_model_get_item(messages, position + (guint)step);
}


/* A run of one sender's messages names them once and sits close together, so a conversation reads by turns */
static void show_run(MessageRow *row) {
	CrimsonMessage *message = get_message(row);
	g_autoptr(CrimsonMessage) before = get_neighbour(row, -1);
	g_autoptr(CrimsonMessage) after = get_neighbour(row, 1);
	gboolean continues = row->continues = is_same_run(message, before);
	gboolean is_continued = row->is_continued = is_same_run(message, after);
	gboolean has_avatar = !message->is_own && row->rows->names_senders;

	set_css_class(row->box, "continues", continues);
	/* The first message of an open thread heads it, over the count of replies that parts it from them */
	gboolean is_head = g_strcmp0(message->event_id, row->rows->session->open_thread_id) == 0;

	set_css_class(row->box, "thread-root", is_head);
	gtk_widget_set_visible(row->thread_head, is_head && message->thread_replies > 0);
	crimson_seen_line_set_last(CRIMSON_SEEN_LINE(row->seen), !after && !is_head);
	set_css_class(row->bubble, "continues", continues);
	set_css_class(row->bubble, "continued", is_continued);
	/* The other bubbles of the run keep the tail's room, so their sides line up */
	gtk_widget_set_opacity(row->tail, is_continued || is_bare(message) ? 0 : 1);
	set_css_class(row->tail, "own", message->is_own);
	gtk_widget_set_visible(row->sender, has_avatar && !continues);
	gtk_widget_set_visible(row->avatar_place, has_avatar);
	show_sender_picture(row);
}


/* The day over the first message of an open thread, which heads the thread itself, stays away */
static void show_day_row(MessageRow *row) {
	MessageRows *rows = row->rows;
	CrimsonMessage *message = get_message(row);
	g_autoptr(CrimsonMessage) next = g_list_model_get_item(G_LIST_MODEL(rows->session->messages),
		get_place_in_chat(row) + 1);

	show_day(row->day, message->time);
	gtk_widget_set_visible(gtk_widget_get_parent(row->day),
		!next || !rows->session->open_thread_id || !g_str_equal(next->event_id, rows->session->open_thread_id));
}


static void show_neighbour_look(MessageRow *row) {
	CrimsonMessage *message = get_message(row);

	if (message->kind == MESSAGE_DAY)
		show_day_row(row);
	else
		show_run(row);
}


/* A list view binds a row again only when its own item changes, while a row's look also follows its neighbours, which
 * the line over new messages may part from it */
static void show_neighbours_beside(MessageRows *rows, guint position, guint added) {
	const guint REACH = 2;
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL)) {
		guint row_position = get_place_in_chat(row);
		if (row_position + REACH >= position && row_position < position + added + REACH)
			show_neighbour_look(row);
	}
}


static void show_marker(MessageRow *row) {
	gboolean is_marker = get_message(row)->kind == MESSAGE_READ_MARKER;
	gboolean has_new = is_marker && has_new_after(row->rows, get_place_in_chat(row));

	gtk_widget_set_visible(row->marker, has_new);
	set_css_class(row->marker, "lit", row->rows->is_line_lit);
	/* The row takes no room without the line */
	gtk_widget_set_visible(row->box, has_new || !is_marker);
}


static void show_selected_row(MessageRow *row) {
	CrimsonMessage *message = get_message(row);

	gboolean is_picked = is_selected(row->rows, message);

	set_css_class(row->box, "selected", is_picked);
	/* The color of the selection takes the place of the user's own */
	show_tint(CRIMSON_TINTED(row->bubble), message->is_own && !is_bare(message) && !is_picked);
	show_tint(CRIMSON_TINTED(row->tail), message->is_own && !is_picked);
	gtk_check_button_set_active(GTK_CHECK_BUTTON(row->check), is_picked);
}


static char *describe_row(CrimsonMessage *message) {
	if (message->kind == MESSAGE_DAY)
		return describe_day(message->time);
	if (message->kind == MESSAGE_READ_MARKER)
		return g_strdup(TEXT_NEW_MESSAGES);
	if (message->kind == MESSAGE_CHANGE)
		return describe_change(message);
	return g_strdup_printf("%s: %s", message->sender, is_bubble(message) ? message->summary : TEXT_LOCKED_MESSAGE);
}


/* A screen reader reads this for the row that has the keyboard */
static void name_row(MessageRow *row) {
	CrimsonMessage *message = get_message(row);
	gboolean has_moment = message->kind == MESSAGE_TEXT || message->kind == MESSAGE_CHANGE;
	g_autofree char *moment = has_moment ? describe_moment(message->time) : NULL;
	g_autofree char *spoken = describe_row(message);

	gtk_list_item_set_accessible_label(row->item, spoken);
	gtk_list_item_set_accessible_description(row->item, moment ? moment : "");
}


static void show_seen(MessageRow *row, CrimsonMessage *message) {
	show_reactions(row, message);
	crimson_seen_line_show(CRIMSON_SEEN_LINE(row->seen), message, NULL, NULL);
}


void refresh_seen_sign(MessageRows *rows) {
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL)) {
		CrimsonMessage *message = get_message(row);
		if (!is_bubble(message))
			continue;
		show_message_text(((MessageRow *)row)->text, message);
		show_seen(row, message);
	}
}


static void bind_row(GtkSignalListItemFactory *factory, GtkListItem *item, MessageRows *rows) {
	MessageRow *row = g_object_get_data(G_OBJECT(item), "row");
	CrimsonMessage *message = gtk_list_item_get_item(item);
	gboolean is_locked = message->kind == MESSAGE_TEXT && message->is_encrypted_failure;
	gboolean is_text = is_bubble(message);
	gboolean is_change = message->kind == MESSAGE_CHANGE;

	/* A row that showed a message before keeps nothing of its look */
	gtk_widget_set_css_classes(row->box, (const char *[]){"message-row", NULL});
	name_row(row);
	gtk_widget_set_visible(row->day, message->kind == MESSAGE_DAY);
	gtk_widget_set_visible(row->change, is_change);
	if (message->kind == MESSAGE_READ_MARKER)
		rows->marker_row = row;
	show_marker(row);
	gtk_widget_set_visible(row->locked, is_locked);
	gtk_widget_set_visible(row->thread_head, FALSE);
	gtk_widget_set_visible(row->line_frame, is_text);
	gtk_widget_set_visible(row->seen, is_text);
	if (message->kind == MESSAGE_DAY) {
		g_hash_table_add(rows->neighbour_rows, row);
		show_day_row(row);
	}
	if (is_change)
		show_change_row(row);
	if (!is_text && message->kind != MESSAGE_DAY)
		g_hash_table_remove(rows->neighbour_rows, row);
	if (!is_text)
		return;
	g_hash_table_add(rows->neighbour_rows, row);
	show_sender_name(row);
	color_by_id(row->sender, message->sender_id);
	color_by_id(row->reply_sender, message->reply_sender_id);
	show_run(row);
	gtk_label_set_text(GTK_LABEL(row->reply_sender), message->reply_sender);
	show_covered_line(GTK_LABEL(row->reply_text), message->reply_text);
	gtk_widget_set_visible(row->reply, *message->reply_text != '\0');
	show_message_text(row->text, message);
	set_css_class(row->box, "reached", g_strcmp0(message->event_id, rows->glowing) == 0);
	show_selected_row(row);
	set_css_class(row->line, "bare", is_bare(message));
	show_media(row, message);
	show_upload_state(row, message);
	show_place_card(row->place, message);
	show_poll(row->poll, message);
	show_link_card(row->link, message);
	show_seen(row, message);
	show_thread(row, message);
	GtkTextDirection side = message->is_own ? GTK_TEXT_DIR_LTR : GTK_TEXT_DIR_RTL;
	gtk_widget_set_direction(row->line, side);
	/* An emoji alone and its reactions keep to the edge that the bubbles have, whichever of them is wider */
	gtk_widget_set_direction(get_text_widget(row->text), side);
	gtk_widget_set_halign(get_text_widget(row->text), is_bare_emoji(message) ? GTK_ALIGN_END : GTK_ALIGN_FILL);
	adw_wrap_box_set_align(ADW_WRAP_BOX(row->reactions), is_bare_emoji(message) && message->is_own ? 1 : 0);
	set_css_class(row->line, "own", message->is_own);
	set_css_class(row->bubble, "own", message->is_own);
}


static void unbind_row(GtkSignalListItemFactory *factory, GtkListItem *item, MessageRows *rows) {
	MessageRow *row = g_object_get_data(G_OBJECT(item), "row");

	g_hash_table_remove(rows->neighbour_rows, row);
	if (rows->marker_row == row)
		rows->marker_row = NULL;
	if (rows->held_row == row) {
		rows->held_row = NULL;
		crimson_lift_raise(CRIMSON_LIFT(row->avatar_place), 0);
	}
}


/* How far the sender's picture in this row goes up to stay in sight, or 0 when the row is not at the lower edge. The
 * first row of a run takes the picture along, also while it slides in, and any other lets it lie over the one before it */
static double measure_lift(MessageRow *row, GtkWidget *view, double distance) {
	const double GAP = SPACING_NORMAL;
	graphene_rect_t box, whole, line;

	if (!gtk_widget_compute_bounds(view, view, &box))
		return 0;
	/* The rows show in the strip below the view's own height too, where the newest message never rests. On the way to
	 * that message, the picture waits where it comes to rest */
	double edge = distance > 0 ? gtk_widget_get_height(view) : box.origin.y + box.size.height - GAP;
	if (!gtk_widget_get_mapped(row->avatar_place) || !gtk_widget_compute_bounds(row->box, view, &whole)
		|| !gtk_widget_compute_bounds(row->line, view, &line) || whole.origin.y >= edge + 1
		|| line.origin.y + line.size.height <= edge)
		return 0;
	double lift = line.origin.y + line.size.height - edge;
	return row->continues ? lift
		: MIN(lift - distance, line.size.height - gtk_widget_get_height(row->avatar_place));
}


void hold_sender_in_sight(MessageRows *rows, GtkWidget *view, double distance) {
	MessageRow *passed = rows->held_row;
	double lift = 0;
	GHashTableIter iter;
	gpointer row;

	rows->held_row = NULL;
	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (!rows->held_row && g_hash_table_iter_next(&iter, &row, NULL)) {
		lift = measure_lift(row, view, distance);
		if (lift > 0)
			rows->held_row = row;
	}
	if (rows->held_row != passed) {
		if (passed) {
			crimson_lift_raise(CRIMSON_LIFT(passed->avatar_place), 0);
			show_sender_picture(passed);
		}
		if (rows->held_row)
			show_sender_picture(rows->held_row);
	}
	if (rows->held_row)
		crimson_lift_raise(CRIMSON_LIFT(rows->held_row->avatar_place), lift);
}


void mark_watched_message(MessageRows *rows, const char *id) {
	g_hash_table_add(rows->watched, g_strdup(id));
}


static void follow_marker(MessageRows *rows) {
	if (!rows->marker_row)
		return;
	gboolean had_new = gtk_widget_get_visible(rows->marker_row->marker);
	show_marker(rows->marker_row);
	if (gtk_widget_get_visible(rows->marker_row->marker) != had_new)
		show_neighbours_beside(rows, get_place_in_chat(rows->marker_row), 1);
}


void follow_message_change(MessageRows *rows, guint position, guint added) {
	show_neighbours_beside(rows, position, added);
	follow_marker(rows);
}


void close_new_line(MessageRows *rows) {
	g_autoptr(CrimsonMessage) first = g_list_model_get_item(G_LIST_MODEL(rows->session->messages), find_first_new(rows));

	if (first)
		mark_watched_message(rows, first->id);
	follow_marker(rows);
	move_new_line(rows->session);
}


void name_senders(MessageRows *rows, gboolean names_senders) {
	GHashTableIter iter;
	gpointer row;

	if (rows->names_senders == names_senders)
		return;
	rows->names_senders = names_senders;
	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL))
		show_neighbour_look(row);
}


static void light_line(MessageRows *rows, gboolean is_lit) {
	rows->is_line_lit = is_lit;
	if (rows->marker_row)
		set_css_class(rows->marker_row->marker, "lit", is_lit);
}


static void end_line(gpointer data) {
	MessageRows *rows = data;

	rows->line_timer = 0;
	light_line(rows, FALSE);
}


void follow_new_line(MessageRows *rows, GtkWidget *view) {
	MessageRow *row = rows->marker_row;
	graphene_rect_t line;

	if (!row || !gtk_widget_get_mapped(row->marker) || !gtk_widget_compute_bounds(row->marker, view, &line)
		|| line.origin.y < 0 || line.origin.y + line.size.height > gtk_widget_get_height(view))
		return;
	g_autoptr(CrimsonMessage) first = g_list_model_get_item(G_LIST_MODEL(rows->session->messages),
		find_new_after(rows, get_place_in_chat(row)));
	if (!first || g_strcmp0(rows->line_over, first->id) == 0)
		return;
	g_clear_handle_id(&rows->line_timer, g_source_remove);
	g_free(rows->line_over);
	rows->line_over = g_strdup(first->id);
	light_line(rows, TRUE);
	rows->line_timer = g_timeout_add_once(HIGHLIGHT_MILLISECONDS, end_line, rows);
}


/* Only the rows of messages are marked, and those that show later mark themselves */
static void show_glow(MessageRows *rows) {
	GHashTableIter iter;
	gpointer data;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &data, NULL)) {
		MessageRow *row = data;
		CrimsonMessage *message = get_message(row);
		set_css_class(row->box, "reached", rows->glowing && g_str_equal(message->event_id, rows->glowing));
	}
}


static void end_glow(gpointer data) {
	MessageRows *rows = data;

	rows->glow_timer = 0;
	g_clear_pointer(&rows->glowing, g_free);
	show_glow(rows);
}


void glow_message(MessageRows *rows, const char *event_id) {
	g_clear_handle_id(&rows->glow_timer, g_source_remove);
	g_free(rows->glowing);
	rows->glowing = g_strdup(event_id);
	rows->glow_timer = g_timeout_add_once(HIGHLIGHT_MILLISECONDS, end_glow, rows);
	show_glow(rows);
}


void mark_selected_messages(MessageRows *rows, GHashTable *selected) {
	GHashTableIter iter;
	gpointer row;

	rows->selected = selected;
	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL))
		show_selected_row(row);
}


/* The message of a row that the list has placed, with the top and bottom of the row, or NULL */
static CrimsonMessage *measure_row(MessageRow *row, GtkWidget *view, double *top, double *bottom) {
	CrimsonMessage *message = get_message(row);
	graphene_rect_t bounds;

	if (!message->event_id[0] || !gtk_widget_get_mapped(row->box) || !gtk_widget_compute_bounds(row->box, view, &bounds))
		return NULL;
	*top = bounds.origin.y;
	*bottom = bounds.origin.y + bounds.size.height;
	return message;
}


static MessageRow *find_lowest_row(MessageRows *rows, GtkWidget *view, double *bottom) {
	int height = gtk_widget_get_height(view);
	MessageRow *lowest = NULL;
	GHashTableIter iter;
	gpointer row;

	*bottom = 0;
	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL)) {
		double top, end;
		if (measure_row(row, view, &top, &end) && top < height && end > *bottom) {
			lowest = row;
			*bottom = end;
		}
	}
	return lowest;
}


CrimsonMessage *find_lowest_message(MessageRows *rows, GtkWidget *view, double *bottom) {
	MessageRow *lowest = find_lowest_row(rows, view, bottom);

	return lowest ? get_message(lowest) : NULL;
}


guint find_lowest_position(MessageRows *rows, GtkWidget *view) {
	double bottom;
	MessageRow *lowest = find_lowest_row(rows, view, &bottom);

	return lowest ? get_place_in_chat(lowest) : GTK_INVALID_LIST_POSITION;
}


gboolean focus_lowest_row(GtkWidget *view) {
	GtkWidget *lowest = NULL;
	double bottom = 0;

	for (GtkWidget *shown = gtk_widget_get_first_child(view); shown; shown = gtk_widget_get_next_sibling(shown)) {
		GtkWidget *content = gtk_widget_get_first_child(shown);
		graphene_rect_t bounds;
		if (!content || !gtk_widget_get_mapped(content) || !gtk_widget_compute_bounds(shown, view, &bounds)
			|| bounds.origin.y >= gtk_widget_get_height(view) || bounds.origin.y + bounds.size.height <= bottom)
			continue;
		lowest = shown;
		bottom = bounds.origin.y + bounds.size.height;
	}
	return lowest && gtk_widget_grab_focus(lowest);
}


/* The row that has the keyboard, also in something in it, or NULL */
static MessageRow *find_focused_row(GtkWidget *view) {
	GtkWidget *shown = gtk_widget_get_focus_child(view);
	GtkListItem *item = shown ? g_object_get_data(G_OBJECT(gtk_widget_get_first_child(shown)), "item") : NULL;

	return item ? g_object_get_data(G_OBJECT(item), "row") : NULL;
}


guint find_focused_position(GtkWidget *view) {
	MessageRow *row = find_focused_row(view);

	return row ? gtk_list_item_get_position(row->item) : GTK_INVALID_LIST_POSITION;
}


gboolean open_focused_row(GtkWidget *view) {
	MessageRow *row = find_focused_row(view);
	graphene_rect_t bubble, box, seen;

	if (!row || !gtk_widget_has_focus(gtk_widget_get_parent(row->box)))
		return FALSE;
	if (gtk_widget_get_visible(row->locked))
		return gtk_widget_activate(row->locked);
	if (gtk_widget_get_visible(row->marker))
		return gtk_widget_activate(row->marker);
	if (get_message(row)->kind == MESSAGE_CHANGE && get_message(row)->old_room[0])
		open_old_room(row);
	else if (get_message(row)->kind == MESSAGE_CHANGE)
		toggle_run(row);
	else if (get_message(row)->kind == MESSAGE_DAY && gtk_widget_get_can_target(row->day))
		open_calendar(row->day);
	else if (gtk_widget_compute_bounds(row->bubble, row->box, &bubble) && gtk_widget_compute_bounds(view, row->box, &box)
		&& graphene_rect_intersection(&bubble, &box, &seen))
		open_row_menu(row->box, seen.origin.x + seen.size.width / 2, seen.origin.y + seen.size.height / 2, row);
	else
		gtk_list_view_scroll_to(GTK_LIST_VIEW(view), gtk_list_item_get_position(row->item), GTK_LIST_SCROLL_NONE, NULL);
	return TRUE;
}


CrimsonMessage *find_drawn_message(MessageRows *rows, GtkWidget *view, const char *event_id, double *top,
	double *bottom) {
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL)) {
		CrimsonMessage *message = measure_row(row, view, top, bottom);
		if (message && g_str_equal(message->event_id, event_id))
			return message;
	}
	return NULL;
}


CrimsonMessage *find_message_at(GtkWidget *view, double y) {
	GtkWidget *widget = gtk_widget_pick(view, gtk_widget_get_width(view) / 2.0, y, GTK_PICK_DEFAULT);

	for (; widget && widget != view; widget = gtk_widget_get_parent(widget)) {
		GtkListItem *item = g_object_get_data(G_OBJECT(widget), "item");
		if (item)
			return gtk_list_item_get_item(item);
	}
	return NULL;
}


void refresh_links(MessageRows *rows, const char *link) {
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL))
		refresh_link_card(((MessageRow *)row)->link, link);
}


void load_lost_links(MessageRows *rows) {
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL)) {
		CrimsonMessage *message = gtk_list_item_get_item(((MessageRow *)row)->item);
		if (is_bubble(message))
			show_link_card(((MessageRow *)row)->link, message);
	}
}


void refresh_rights(MessageRows *rows) {
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL)) {
		if (is_bubble(get_message(row))) {
			show_sender_name(row);
			show_poll(((MessageRow *)row)->poll, get_message(row));
		}
	}
}


void refresh_message_days(MessageRows *rows) {
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL)) {
		CrimsonMessage *message = get_message(row);
		if (message->kind == MESSAGE_DAY) {
			show_day_row(row);
			name_row(row);
		}
	}
}


void reset_message_rows(MessageRows *rows) {
	stop_playing(rows->player);
	g_hash_table_remove_all(rows->sending_pictures);
	g_hash_table_remove_all(rows->live_maps);
	g_hash_table_remove_all(rows->text_states);
	g_hash_table_remove_all(rows->watched);
	g_clear_handle_id(&rows->line_timer, g_source_remove);
	g_clear_pointer(&rows->line_over, g_free);
	light_line(rows, FALSE);
}


GtkListItemFactory *create_message_row_factory(MessageRows *rows) {
	GtkListItemFactory *factory = gtk_signal_list_item_factory_new();

	g_signal_connect(factory, "setup", G_CALLBACK(set_up_row), rows);
	g_signal_connect(factory, "bind", G_CALLBACK(bind_row), rows);
	g_signal_connect(factory, "unbind", G_CALLBACK(unbind_row), rows);
	g_signal_connect(factory, "teardown", G_CALLBACK(put_row_away), rows);
	return factory;
}


static void refresh_sounds(gpointer data) {
	MessageRows *rows = data;
	GHashTableIter iter;
	gpointer row;

	g_hash_table_iter_init(&iter, rows->neighbour_rows);
	while (g_hash_table_iter_next(&iter, &row, NULL)) {
		CrimsonMessage *message = get_message(row);
		if (is_bubble(message) && message->media_kind == MEDIA_AUDIO)
			refresh_sound(((MessageRow *) row)->sound);
	}
}


MessageRows *create_message_rows(Session *session, ShownMessages *shown, MediaCache *media,
	const MessageRowEvents *events, gpointer data) {
	MessageRows *rows = g_new0(MessageRows, 1);

	rows->session = session;
	rows->shown = shown;
	rows->media = media;
	rows->events = events;
	rows->data = data;
	rows->player = create_player(session, media, refresh_sounds, rows);
	rows->neighbour_rows = g_hash_table_new(NULL, NULL);
	rows->watched = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	rows->sending_pictures = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	rows->live_maps = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
	rows->text_states = create_text_states();
	rows->spare = g_ptr_array_new_with_free_func(free_row);
	return rows;
}


void free_message_rows(MessageRows *rows) {
	g_ptr_array_unref(rows->spare);
	free_player(rows->player);
	g_clear_handle_id(&rows->glow_timer, g_source_remove);
	g_free(rows->glowing);
	g_clear_handle_id(&rows->line_timer, g_source_remove);
	g_free(rows->line_over);
	g_hash_table_destroy(rows->watched);
	g_hash_table_destroy(rows->sending_pictures);
	g_hash_table_destroy(rows->live_maps);
	g_hash_table_unref(rows->text_states);
	g_hash_table_destroy(rows->neighbour_rows);
	g_free(rows);
}
