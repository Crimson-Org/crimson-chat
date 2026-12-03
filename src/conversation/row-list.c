#include "conversation/row-list.h"

#include "conversation/formatting.h"

/* One row: its message, where that sits among the room's messages and how many shown messages it stands for */
typedef struct {
	CrimsonMessage *message;
	guint position, count;
} Row;

struct _RowList {
	GObject parent;
	GListModel *messages;
	GArray *rows;
	gboolean shows_membership, has_read_line;
	gint64 read_line;
};

static void set_up_list_model(GListModelInterface *interface);

G_DEFINE_FINAL_TYPE_WITH_CODE(RowList, row_list, G_TYPE_OBJECT,
	G_IMPLEMENT_INTERFACE(G_TYPE_LIST_MODEL, set_up_list_model))


static void clear_row(gpointer data) {
	g_clear_object(&((Row *)data)->message);
}


static GArray *create_rows(void) {
	GArray *rows = g_array_new(FALSE, FALSE, sizeof(Row));
	g_array_set_clear_func(rows, clear_row);
	return rows;
}


static Row *get_row(GArray *rows, guint index) {
	return &g_array_index(rows, Row, index);
}


static gboolean is_shown(RowList *list, CrimsonMessage *message) {
	return !message->is_membership || list->shows_membership;
}


gboolean starts_unread_row(RowList *list, CrimsonMessage *message, CrimsonMessage *previous) {
	gint64 line = list->read_line;
	return list->has_read_line && previous && message->time > line && previous->time <= line;
}


static gboolean continues_run(RowList *list, CrimsonMessage *message, CrimsonMessage *previous) {
	return message->kind == MESSAGE_EVENT && previous && previous->kind == MESSAGE_EVENT
		&& !starts_unread_row(list, message, previous) && is_same_day(previous->time, message->time);
}


static GArray *gather_rows(RowList *list) {
	GArray *rows = create_rows();
	g_autoptr(CrimsonMessage) previous = NULL;
	guint count = g_list_model_get_n_items(list->messages);
	for (guint position = 0; position < count; position++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(list->messages, position);
		if (!is_shown(list, message))
			continue;
		if (continues_run(list, message, previous)) {
			get_row(rows, rows->len - 1)->count++;
		} else {
			Row row = {g_object_ref(message), position, 1};
			g_array_append_val(rows, row);
		}
		g_set_object(&previous, message);
	}
	return rows;
}


static guint count_same_start(GArray *old, GArray *new) {
	guint same = 0;
	while (same < old->len && same < new->len && get_row(old, same)->message == get_row(new, same)->message)
		same++;
	return same;
}


static guint count_same_end(GArray *old, GArray *new, guint start) {
	guint same = 0;
	while (same + start < old->len && same + start < new->len
		&& get_row(old, old->len - 1 - same)->message == get_row(new, new->len - 1 - same)->message)
		same++;
	return same;
}


/* A list view keeps the row of a message that stays through a change as it was, so such a row draws again when
 * its run grew or shrank, or when the rows beside it changed, since they decide its group and day line */
static void redraw_kept_rows(GArray *old, GArray *new, guint start, guint end) {
	g_autoptr(GHashTable) moved = g_hash_table_new(NULL, NULL);
	for (guint index = start; index < old->len - end; index++)
		g_hash_table_add(moved, get_row(old, index)->message);
	gboolean has_change = old->len != start + end || new->len != start + end;
	for (guint index = 0; index < new->len; index++) {
		Row *row = get_row(new, index);
		guint from_end = new->len - index;
		Row *same = index < start ? get_row(old, index) : from_end <= end ? get_row(old, old->len - from_end) : NULL;
		gboolean is_beside = has_change && (index + 1 == start || from_end == end);
		gboolean has_moved = !same && g_hash_table_contains(moved, row->message);
		if (is_beside || has_moved || (same && same->count != row->count))
			announce_message_change(row->message);
	}
}


/* The list hears only about the rows between those that stayed at its start and its end, so the chat keeps its
 * place and the rows it has */
static void refresh_rows(RowList *list) {
	g_autoptr(GArray) old = list->rows;
	/* Kept by its own reference, since a row that hears of the change may cause the next one */
	g_autoptr(GArray) new = gather_rows(list);
	list->rows = g_array_ref(new);
	guint start = count_same_start(old, new);
	guint end = count_same_end(old, new, start);
	guint removed = old->len - start - end, added = new->len - start - end;
	if (removed || added)
		g_list_model_items_changed(G_LIST_MODEL(list), start, removed, added);
	redraw_kept_rows(old, new, start, end);
}


static GType get_row_type(GListModel *model) {
	return CRIMSON_TYPE_MESSAGE;
}


static guint count_rows(GListModel *model) {
	return CRIMSON_ROW_LIST(model)->rows->len;
}


static gpointer get_row_message(GListModel *model, guint position) {
	GArray *rows = CRIMSON_ROW_LIST(model)->rows;
	return position < rows->len ? g_object_ref(get_row(rows, position)->message) : NULL;
}


static void set_up_list_model(GListModelInterface *interface) {
	interface->get_item_type = get_row_type;
	interface->get_n_items = count_rows;
	interface->get_item = get_row_message;
}


static void row_list_finalize(GObject *object) {
	RowList *list = CRIMSON_ROW_LIST(object);
	g_signal_handlers_disconnect_by_data(list->messages, list);
	g_clear_object(&list->messages);
	g_clear_pointer(&list->rows, g_array_unref);
	G_OBJECT_CLASS(row_list_parent_class)->finalize(object);
}


static void row_list_class_init(RowListClass *class) {
	G_OBJECT_CLASS(class)->finalize = row_list_finalize;
}


static void row_list_init(RowList *list) {
	list->rows = create_rows();
}


RowList *create_row_list(GListModel *messages, gboolean shows_membership) {
	RowList *list = g_object_new(CRIMSON_TYPE_ROW_LIST, NULL);
	list->messages = g_object_ref(messages);
	list->shows_membership = shows_membership;
	g_signal_connect_swapped(messages, "items-changed", G_CALLBACK(refresh_rows), list);
	refresh_rows(list);
	return list;
}


void show_row_list_membership(RowList *list, gboolean shows_membership) {
	if (list->shows_membership == shows_membership)
		return;
	list->shows_membership = shows_membership;
	refresh_rows(list);
}


/* The row after a moment shows the line and the row before it ends its group there, so both draw again */
static void redraw_around_moment(RowList *list, gint64 time) {
	g_autoptr(GArray) rows = g_array_ref(list->rows);
	guint after = rows->len;
	while (after > 0 && get_row(rows, after - 1)->message->time > time)
		after--;
	if (after < rows->len)
		announce_message_change(get_row(rows, after)->message);
	if (after > 0)
		announce_message_change(get_row(rows, after - 1)->message);
}


void set_row_list_read_line(RowList *list, gboolean has_line, gint64 time) {
	gboolean had_line = list->has_read_line;
	gint64 old_time = list->read_line;
	if (has_line == had_line && (!has_line || time == old_time))
		return;
	list->has_read_line = has_line;
	list->read_line = has_line ? time : 0;
	refresh_rows(list);
	if (had_line)
		redraw_around_moment(list, old_time);
	if (has_line)
		redraw_around_moment(list, time);
}


GPtrArray *list_row_events(RowList *list, guint position) {
	GPtrArray *events = g_ptr_array_new();
	Row *row = get_row(list->rows, position);
	for (guint index = row->position; events->len < row->count; index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(list->messages, index);
		if (is_shown(list, message))
			g_ptr_array_add(events, message);
	}
	return events;
}
