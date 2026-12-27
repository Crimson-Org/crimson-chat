#include "app/preferences.h"
#include "conversation/message.h"
#include "conversation/shown-messages.h"

struct _ShownMessages {
	GObject parent;
	GListModel *messages;
	/* The first shown position in the chat, and the one after the last */
	guint start, end;
	/* How many messages the chat had at its last change */
	guint count;
	int opening_height;
};

static void set_up_list_model(GListModelInterface *interface);

G_DEFINE_FINAL_TYPE_WITH_CODE(ShownMessages, shown_messages, G_TYPE_OBJECT,
	G_IMPLEMENT_INTERFACE(G_TYPE_LIST_MODEL, set_up_list_model))


static GType get_shown_type(GListModel *model) {
	return g_list_model_get_item_type(CRIMSON_SHOWN_MESSAGES(model)->messages);
}


static guint count_shown(GListModel *model) {
	ShownMessages *shown = CRIMSON_SHOWN_MESSAGES(model);

	return shown->end - shown->start;
}


static gpointer get_shown_message(GListModel *model, guint position) {
	ShownMessages *shown = CRIMSON_SHOWN_MESSAGES(model);

	return position < shown->end - shown->start
		? g_list_model_get_item(shown->messages, shown->start + position) : NULL;
}


static void set_up_list_model(GListModelInterface *interface) {
	interface->get_item_type = get_shown_type;
	interface->get_n_items = count_shown;
	interface->get_item = get_shown_message;
}


/* The height that a message takes at least, however wide the window is */
static int guess_least_height(CrimsonMessage *message) {
	const int PADDING = 11, PICTURE_HEIGHT = 32, MOST_CHARACTERS_IN_LINE = 110;
	int size = get_preferences()->font_size;
	int lines = (int)g_utf8_strlen(message->text, -1) * size / (MOST_CHARACTERS_IN_LINE * FIRST_FONT_SIZE);

	return PADDING + size * 3 / 2 + lines * size + (message->media_kind != MEDIA_NONE ? PICTURE_HEIGHT : 0);
}


/* How many messages before the position, or from it on, fill the height, and a few more in case some have no height */
static guint count_filling(ShownMessages *shown, guint position, gboolean is_before, int height) {
	const guint SPARE_ROWS = 4;
	guint most = is_before ? position : shown->count - position, count = 0;

	for (; count < most && height > 0; count++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(shown->messages,
			is_before ? position - count - 1 : position + count);
		height -= guess_least_height(message);
	}
	return MIN(most, count + SPARE_ROWS);
}


/* What arrives above or below the shown messages waits for show_more_messages, except the newest under the newest */
static void follow_change(GListModel *messages, guint position, guint removed, guint added, ShownMessages *shown) {
	/* The day over the first message stays first, so older messages come in under it */
	const guint TOP_ROWS = 3;
	guint start = shown->start, end = shown->end, change_end = position + removed;
	gboolean had_newest = end == shown->count;
	guint most_added;

	shown->count = shown->count - removed + added;
	if (position <= start && change_end >= end) {
		/* Nothing that was shown is left, so the chat opens again */
		shown->end = shown->count;
		shown->start = shown->count - count_filling(shown, shown->count, TRUE, shown->opening_height);
		g_list_model_items_changed(G_LIST_MODEL(shown), 0, end - start, shown->end - shown->start);
	} else if (change_end <= start) {
		shown->start = start - removed + added;
		shown->end = end - removed + added;
	} else if (removed == 0 && position - start <= TOP_ROWS && position < end) {
		shown->start = position + added;
		shown->end = end + added;
		g_list_model_items_changed(G_LIST_MODEL(shown), 0, position - start, 0);
	} else if (position >= start && position < end
		&& added > (most_added = count_filling(shown, position, FALSE, shown->opening_height))) {
		/* Such as a long run of changes that opens, whose rows would all be made in one frame */
		shown->end = position + most_added;
		g_list_model_items_changed(G_LIST_MODEL(shown), position - start, end - position, most_added);
	} else if (position < end || (position == end && had_newest)) {
		guint first = MAX(position, start);
		guint hidden_above = first - position, shown_removed = MIN(change_end, end) - first;
		shown->start = start - hidden_above;
		shown->end = end - hidden_above - shown_removed + added;
		g_list_model_items_changed(G_LIST_MODEL(shown), first - start, shown_removed, added);
	}
}


void set_opening_height(ShownMessages *shown, int height) {
	shown->opening_height = height;
}


void show_messages_around(ShownMessages *shown, guint position, int height) {
	guint shown_before = shown->end - shown->start;

	shown->start = position - count_filling(shown, position, TRUE, height);
	shown->end = position + count_filling(shown, position, FALSE, height);
	g_list_model_items_changed(G_LIST_MODEL(shown), 0, shown_before, shown->end - shown->start);
}


gboolean show_more_messages(ShownMessages *shown, guint above, guint below) {
	above = MIN(above, shown->start);
	below = MIN(below, shown->count - shown->end);
	if (below > 0) {
		guint shown_before = shown->end - shown->start;
		shown->end += below;
		g_list_model_items_changed(G_LIST_MODEL(shown), shown_before, 0, below);
	}
	if (above > 0) {
		shown->start -= above;
		g_list_model_items_changed(G_LIST_MODEL(shown), 0, 0, above);
	}
	return above > 0 || below > 0;
}


guint get_first_shown(ShownMessages *shown) {
	return shown->start;
}


gboolean has_newest_shown(ShownMessages *shown) {
	return shown->end == shown->count;
}


static void finalize_shown_messages(GObject *object) {
	ShownMessages *shown = CRIMSON_SHOWN_MESSAGES(object);

	g_signal_handlers_disconnect_by_data(shown->messages, shown);
	g_clear_object(&shown->messages);
	G_OBJECT_CLASS(shown_messages_parent_class)->finalize(object);
}


static void shown_messages_class_init(ShownMessagesClass *class) {
	G_OBJECT_CLASS(class)->finalize = finalize_shown_messages;
}


static void shown_messages_init(ShownMessages *shown) {
}


ShownMessages *create_shown_messages(GListModel *messages) {
	ShownMessages *shown = g_object_new(CRIMSON_TYPE_SHOWN_MESSAGES, NULL);

	shown->messages = g_object_ref(messages);
	shown->end = shown->count = g_list_model_get_n_items(messages);
	g_signal_connect(messages, "items-changed", G_CALLBACK(follow_change), shown);
	return shown;
}
