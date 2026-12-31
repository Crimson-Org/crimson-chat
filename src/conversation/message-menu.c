#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "conversation/delete-messages.h"
#include "conversation/message-menu.h"
#include "conversation/message-meta.h"
#include "conversation/message-people.h"
#include "conversation/pictured-label.h"
#include "emoji/emoji-panel.h"
#include "lang/en.h"
#include "media/viewer.h"
#include "widgets/menu-popover.h"

/* What every button of one open menu acts on */
typedef struct {
	GtkWidget *popover;
	CrimsonMessage *message;
	Session *session;
	ComposeAbout compose;
	gpointer data;
	/* What the popover holds, with the line at its end that says why most of it waits */
	GtkWidget *box, *hint;
	/* The request of the custom emoji that the menu opened on, or of the only one in the message, or NULL */
	char *emoji;
} MessageMenu;

typedef struct MenuItem MenuItem;

/* One button of the menu, where a reaction's label is also its key, and when the menu offers it, or always for NULL */
struct MenuItem {
	const char *label;
	void (*act)(MessageMenu *menu, const MenuItem *item);
	gboolean (*is_offered)(MessageMenu *menu);
};


static void free_menu(gpointer data) {
	MessageMenu *menu = data;
	g_object_unref(menu->message);
	g_free(menu->emoji);
	g_free(menu);
}


static void react(MessageMenu *menu, const MenuItem *item) {
	toggle_reaction(menu->session, menu->message->event_id, item->label);
}


static void reply(MessageMenu *menu, const MenuItem *item) {
	menu->compose(menu->message, FALSE, menu->data);
}


static void edit(MessageMenu *menu, const MenuItem *item) {
	menu->compose(menu->message, TRUE, menu->data);
}


static void copy_text(MessageMenu *menu, const MenuItem *item) {
	gdk_clipboard_set_text(gtk_widget_get_clipboard(menu->popover), menu->message->text);
}


static void copy_link(MessageMenu *menu, const MenuItem *item) {
	link_message(menu->session, menu->message->event_id);
}


static void open_thread(MessageMenu *menu, const MenuItem *item) {
	gtk_widget_activate_action(gtk_widget_get_parent(menu->popover), "win.open-thread", "s", menu->message->event_id);
}


static void forward(MessageMenu *menu, const MenuItem *item) {
	gtk_widget_activate_action(gtk_widget_get_parent(menu->popover), "win.forward", "^as",
		(const char *[]){menu->message->event_id, NULL});
}


static void pin(MessageMenu *menu, const MenuItem *item) {
	set_pinned(menu->session, menu->message->event_id, TRUE);
}


static void unpin(MessageMenu *menu, const MenuItem *item) {
	set_pinned(menu->session, menu->message->event_id, FALSE);
}


static void end_poll_of(MessageMenu *menu, const MenuItem *item) {
	end_poll(menu->session, menu->message->event_id);
}


static void send_again(MessageMenu *menu, const MenuItem *item) {
	resolve_unsent(menu->session, menu->session->open_room_id, menu->message->transaction, TRUE);
}


static void give_up(MessageMenu *menu, const MenuItem *item) {
	resolve_unsent(menu->session, menu->session->open_room_id, menu->message->transaction, FALSE);
}


static void report(MessageMenu *menu, const MenuItem *item) {
	gtk_widget_activate_action(gtk_widget_get_parent(menu->popover), "win.report-message", "s", menu->message->event_id);
}


static void save_file(MessageMenu *menu, const MenuItem *item) {
	ask_where_to_save(gtk_widget_get_parent(menu->popover), menu->session, menu->message->media_name,
		menu->message->media_file);
}


static void keep_sticker(MessageMenu *menu, const MenuItem *item) {
	add_sent_sticker(menu->session, menu->message->event_id);
}


static void keep_emoji(MessageMenu *menu, const MenuItem *item) {
	add_sent_emoji(menu->session, menu->message->event_id, menu->emoji);
}


static void show_pictures(MessageMenu *menu, const MenuItem *item) {
	choose_picture(menu->session, menu->message->event_id, TRUE);
}


static void hide_pictures(MessageMenu *menu, const MenuItem *item) {
	choose_picture(menu->session, menu->message->event_id, FALSE);
}


static gboolean has_hidden_video(MessageMenu *menu) {
	return has_hidden_media(menu->message) && menu->message->media_kind == MEDIA_VIDEO;
}


static gboolean links_to_picture(MessageMenu *menu) {
	const LinkPreview *page = menu->message->link[0] ? get_link_preview(menu->session, menu->message->link) : NULL;

	return page && !page->is_loading && page->picture[0];
}


static gboolean has_hidden_picture(MessageMenu *menu) {
	return (menu->message->is_hidden && !has_hidden_video(menu))
		|| (menu->message->hides_pictures && links_to_picture(menu));
}


static gboolean has_shown_video(MessageMenu *menu) {
	return menu->message->media_kind == MEDIA_VIDEO && menu->message->media_preview[0];
}


static gboolean has_shown_picture(MessageMenu *menu) {
	return !menu->message->is_hidden && !menu->message->hides_pictures && !has_shown_video(menu)
		&& (menu->message->has_pictures || links_to_picture(menu));
}


static gboolean has_sticker(MessageMenu *menu) {
	return menu->message->is_sticker && !has_hidden_media(menu->message);
}


static gboolean has_emoji(MessageMenu *menu) {
	return menu->emoji != NULL;
}


static void show_edits(MessageMenu *menu, const MenuItem *item) {
	gtk_widget_activate_action(gtk_widget_get_parent(menu->popover), "win.show-edits", "s", menu->message->event_id);
}


static void show_reactors(MessageMenu *menu, const MenuItem *item) {
	present_reactors(gtk_widget_get_parent(menu->popover), menu->session, menu->message->event_id, NULL);
}


/* A preview shows the chat to someone who is not in it */
static gboolean is_member(MessageMenu *menu) {
	return !menu->session->previewed_room;
}


/* A live place belongs to the chat that its sender shares it with */
static gboolean can_forward(MessageMenu *menu) {
	return is_member(menu) && !menu->message->is_live_place;
}


static gboolean has_edits(MessageMenu *menu) {
	return is_member(menu) && menu->message->is_edited;
}


static gboolean has_reactions(MessageMenu *menu) {
	return is_member(menu) && g_variant_n_children(menu->message->reactions) > 0;
}


static gboolean has_file(MessageMenu *menu) {
	return menu->message->media_kind != MEDIA_NONE && !has_hidden_media(menu->message);
}


static gboolean is_from_other(MessageMenu *menu) {
	return is_member(menu) && !menu->message->is_own;
}


static gboolean has_text(MessageMenu *menu) {
	return menu->message->text[0] != '\0';
}


static gboolean can_write(MessageMenu *menu) {
	return may_write(menu->session);
}


/* A thread does not hear when a live place that heads it stops */
static gboolean can_open_thread(MessageMenu *menu) {
	return !menu->session->open_thread_id && !menu->message->is_live_place
		&& (can_write(menu) || menu->message->thread_replies > 0);
}


static gboolean can_end_poll(MessageMenu *menu) {
	gboolean has_ended = TRUE;

	if (menu->message->poll)
		g_variant_lookup(menu->message->poll, "has-ended", "b", &has_ended);
	return !has_ended && menu->message->is_own && can_write(menu);
}


static gboolean can_pin(MessageMenu *menu) {
	return menu->session->can_pin && !is_pinned(menu->session, menu->message->event_id);
}


static gboolean can_unpin(MessageMenu *menu) {
	return menu->session->can_pin && is_pinned(menu->session, menu->message->event_id);
}


static gboolean can_edit(MessageMenu *menu) {
	return menu->message->is_editable && can_write(menu);
}


static gboolean can_delete(MessageMenu *menu) {
	return can_delete_message(menu->session, menu->message);
}


static gboolean is_sent(MessageMenu *menu) {
	return menu->message->event_id[0] != '\0';
}


static void ask_delete(MessageMenu *menu, const MenuItem *item) {
	g_autoptr(GPtrArray) messages = g_ptr_array_new_with_free_func(g_object_unref);

	if (!is_sent(menu)) {
		give_up(menu, item);
		return;
	}
	g_ptr_array_add(messages, g_object_ref(menu->message));
	ask_to_delete(gtk_widget_get_parent(menu->popover), menu->session, messages, NULL, NULL);
}


static void start_selecting(MessageMenu *menu, const MenuItem *item) {
	gtk_widget_activate_action(gtk_widget_get_parent(menu->popover), "selection.select", "s", menu->message->id);
}


/* The message may have changed while the menu was open, such as one that got its event ID once it was sent */
static void read_message_again(MessageMenu *menu) {
	CrimsonMessage *message;

	for (guint index = 0; (message = g_list_model_get_item(G_LIST_MODEL(menu->session->messages), index)); index++) {
		if (g_str_equal(message->id, menu->message->id))
			g_set_object(&menu->message, message);
		g_object_unref(message);
	}
}


/* The server has to know a message before anyone can answer or change it, so most of the menu waits for that */
static void show_sending(MessageMenu *menu) {
	gboolean is_ready = is_sent(menu);

	for (GtkWidget *child = gtk_widget_get_first_child(menu->box); child; child = gtk_widget_get_next_sibling(child)) {
		const MenuItem *item = g_object_get_data(G_OBJECT(child), "item");
		gboolean is_delete = item && item->act == ask_delete;
		gtk_widget_set_sensitive(child, is_ready || is_delete || child == menu->hint || (item && item->act == copy_text));
		if (is_delete)
			gtk_button_set_label(GTK_BUTTON(child), is_ready ? item->label : TEXT_CANCEL_SENDING);
	}
	gtk_widget_set_visible(menu->hint, !is_ready);
	if (is_ready)
		return;
	g_autofree char *reason = describe_unsent(menu->session, menu->message);
	gtk_label_set_text(GTK_LABEL(menu->hint), reason);
}


static void follow_sending(GListModel *messages, guint position, guint removed, guint added, GtkWidget *popover) {
	MessageMenu *menu = g_object_get_data(G_OBJECT(popover), "menu");

	read_message_again(menu);
	if (menu->message->failed)
		gtk_popover_popdown(GTK_POPOVER(popover));
	else
		show_sending(menu);
}


/* Closing the menu unparents it, so it holds a reference until the action is done with the menu */
static void click_menu_button(GtkButton *button, MessageMenu *menu) {
	const MenuItem *item = g_object_get_data(G_OBJECT(button), "item");
	g_autoptr(GtkWidget) popover = g_object_ref(menu->popover);

	read_message_again(menu);
	/* The keyboard returns to where it was, which the action may then move on */
	gtk_popover_popdown(GTK_POPOVER(popover));
	item->act(menu, item);
}


static void add_menu_buttons(GtkWidget *box, MessageMenu *menu, const MenuItem *items, guint count,
	const char *css_class) {
	for (guint index = 0; index < count; index++) {
		if (items[index].is_offered && !items[index].is_offered(menu))
			continue;
		GtkWidget *button = gtk_button_new_with_label(items[index].label);
		gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(button))), 0);
		g_object_set_data_full(G_OBJECT(button), "item", g_memdup2(&items[index], sizeof(MenuItem)), g_free);
		g_signal_connect(button, "clicked", G_CALLBACK(click_menu_button), menu);
		gtk_widget_add_css_class(button, "flat");
		gtk_widget_add_css_class(button, css_class);
		gtk_box_append(GTK_BOX(box), button);
	}
}


/* The panel takes the menu's place, and its emoji reacts as a quick reaction does */
static void pick_reaction(GtkWidget *panel, const char *emoji, gpointer data) {
	MessageMenu *menu = data;

	read_message_again(menu);
	toggle_reaction(menu->session, menu->message->event_id, emoji);
	gtk_popover_popdown(GTK_POPOVER(panel));
}


static void click_more_emoji(GtkButton *button, MessageMenu *menu) {
	static const EmojiPanelEvents EVENTS = {pick_reaction, NULL, NULL};
	GtkWidget *row = gtk_widget_get_parent(menu->popover);
	MessageMenu *kept = g_new(MessageMenu, 1);
	GdkRectangle place;

	*kept = *menu;
	g_object_ref(kept->message);
	kept->emoji = NULL;
	GtkWidget *panel = create_emoji_panel(menu->session, NULL, NULL, NULL, &EVENTS, kept);
	g_object_set_data_full(G_OBJECT(panel), "menu", kept, free_menu);
	gtk_popover_get_pointing_to(GTK_POPOVER(menu->popover), &place);
	gtk_popover_popdown(GTK_POPOVER(menu->popover));
	place_emoji_panel(panel, row, &place);
	open_popover_at(panel, row, place.x, place.y);
}


static GtkWidget *create_reactions(MessageMenu *menu) {
	static const MenuItem REACTIONS[] = {{"👍", react, NULL}, {"❤️", react, NULL}, {"😂", react, NULL},
		{"😮", react, NULL}, {"😢", react, NULL}, {"🙏", react, NULL}};
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *more = gtk_button_new_from_icon_name("list-add-symbolic");

	add_menu_buttons(box, menu, REACTIONS, G_N_ELEMENTS(REACTIONS), "message-menu-reaction");
	gtk_widget_set_tooltip_text(more, TEXT_MORE_EMOJI);
	gtk_widget_add_css_class(more, "flat");
	gtk_widget_add_css_class(more, "circular");
	gtk_widget_set_valign(more, GTK_ALIGN_CENTER);
	g_signal_connect(more, "clicked", G_CALLBACK(click_more_emoji), menu);
	gtk_box_append(GTK_BOX(box), more);
	return box;
}


void show_message_menu(GtkWidget *row, double x, double y, CrimsonMessage *message, Session *session, ComposeAbout compose,
	gpointer data) {
	const int HINT_WIDTH = 24;
	const MenuItem ACTIONS[] = {
		{TEXT_REPLY, reply, can_write},
		{TEXT_REPLY_IN_THREAD, open_thread, can_open_thread},
		{TEXT_REACTIONS, show_reactors, has_reactions},
		{TEXT_SHOW_EDITS, show_edits, has_edits},
		{TEXT_FORWARD, forward, can_forward},
		{TEXT_PIN, pin, can_pin},
		{TEXT_UNPIN, unpin, can_unpin},
		{TEXT_COPY_TEXT, copy_text, has_text},
		{TEXT_COPY_LINK, copy_link, NULL},
		{TEXT_KEEP_STICKER, keep_sticker, has_sticker},
		{TEXT_KEEP_EMOJI, keep_emoji, has_emoji},
		{TEXT_SAVE, save_file, has_file},
		{TEXT_SHOW_PICTURE, show_pictures, has_hidden_picture},
		{TEXT_SHOW_VIDEO, show_pictures, has_hidden_video},
		{TEXT_HIDE_PICTURE, hide_pictures, has_shown_picture},
		{TEXT_HIDE_VIDEO, hide_pictures, has_shown_video},
		{TEXT_EDIT, edit, can_edit},
		{TEXT_END_POLL, end_poll_of, can_end_poll},
		{TEXT_REPORT, report, is_from_other},
		{TEXT_DELETE, ask_delete, can_delete},
		{TEXT_SELECT, start_selecting, NULL},
	};
	const MenuItem UNSENT_ACTIONS[] = {{TEXT_SEND_AGAIN, send_again, NULL}, {TEXT_COPY_TEXT, copy_text, has_text},
		{TEXT_DELETE, give_up, NULL}, {TEXT_SELECT, start_selecting, NULL}};
	MessageMenu *menu = g_new(MessageMenu, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_HAIRLINE);

	*menu = (MessageMenu){gtk_popover_new(), g_object_ref(message), session, compose, data, box, NULL, NULL};
	const char *under_pointer = find_picture_at(row, x, y);
	menu->emoji = under_pointer ? g_strdup(under_pointer) : find_only_emoji(message);
	g_object_set_data_full(G_OBJECT(menu->popover), "menu", menu, free_menu);
	if (message->failed) {
		add_menu_buttons(box, menu, UNSENT_ACTIONS, G_N_ELEMENTS(UNSENT_ACTIONS), "message-menu-item");
	} else {
		if (can_write(menu)) {
			gtk_box_append(GTK_BOX(box), create_reactions(menu));
			gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
		}
		add_menu_buttons(box, menu, ACTIONS, G_N_ELEMENTS(ACTIONS), "message-menu-item");
		menu->hint = gtk_label_new(NULL);
		gtk_label_set_wrap(GTK_LABEL(menu->hint), TRUE);
		gtk_label_set_max_width_chars(GTK_LABEL(menu->hint), HINT_WIDTH);
		gtk_label_set_xalign(GTK_LABEL(menu->hint), 0);
		gtk_widget_add_css_class(menu->hint, "message-menu-hint");
		gtk_box_append(GTK_BOX(box), menu->hint);
		show_sending(menu);
	}
	if (message->is_sending)
		g_signal_connect_object(session->messages, "items-changed", G_CALLBACK(follow_sending), menu->popover, 0);
	gtk_popover_set_child(GTK_POPOVER(menu->popover), box);
	gtk_popover_set_has_arrow(GTK_POPOVER(menu->popover), FALSE);
	gtk_widget_add_css_class(menu->popover, "message-menu");
	open_popover_at(menu->popover, row, x, y);
}
