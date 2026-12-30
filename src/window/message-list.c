#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "rooms/room.h"
#include "widgets/marked-label.h"
#include "window/message-list.h"

typedef struct {
	GListModel *messages;
	MessagePicked picked;
	gpointer data;
} MessageList;


static void pick_row(GtkListBox *box, GtkListBoxRow *row, MessageList *list) {
	g_autoptr(CrimsonMessage) message = g_list_model_get_item(list->messages, gtk_list_box_row_get_index(row));

	if (message)
		list->picked(message, list->data);
}


static char *describe_state(CrimsonMessage *message) {
	guint replies = (guint)message->thread_replies;

	return replies > 0 ? g_strdup_printf(TEXT_THREAD_REPLIES(replies), replies) : describe_time(message->time);
}


static GtkWidget *create_lines(const char *css_class, int count) {
	GtkWidget *label = create_label(css_class);

	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_label_set_lines(GTK_LABEL(label), count);
	return label;
}


/* Laid out as an AdwActionRow, in which no cover can lie over the words */
GtkWidget *create_summary_row(gpointer item, gpointer data) {
	const int LINES = 2, AVATAR_SIZE = 40;
	CrimsonMessage *message = item;
	GtkWidget *row = gtk_list_box_row_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL);
	GtkWidget *avatar = adw_avatar_new(AVATAR_SIZE, NULL, TRUE), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_FINE);
	GtkWidget *sender = create_lines("title", 1), *text = create_lines("subtitle", LINES);
	g_autofree char *state = describe_state(message);
	GtkWidget *time = gtk_label_new(state);

	show_avatar(ADW_AVATAR(avatar), message->sender_id, message->sender, message->avatar);
	gtk_label_set_text(GTK_LABEL(sender), message->sender);
	show_covered_line(GTK_LABEL(text), message->text);
	gtk_widget_add_css_class(time, "dim-label");
	gtk_widget_set_hexpand(texts, TRUE);
	gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(texts), sender);
	gtk_box_append(GTK_BOX(texts), create_marked_label(text));
	gtk_box_append(GTK_BOX(box), avatar);
	gtk_box_append(GTK_BOX(box), texts);
	gtk_box_append(GTK_BOX(box), time);
	gtk_widget_add_css_class(box, "summary-row");
	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
	return row;
}


static void free_list(gpointer data) {
	MessageList *list = data;

	g_object_unref(list->messages);
	g_free(list);
}


GtkWidget *create_message_list(GListModel *messages, GtkListBoxCreateWidgetFunc create_row, MessagePicked picked,
	gpointer data) {
	GtkWidget *scroller = gtk_scrolled_window_new();
	GtkWidget *box = gtk_list_box_new();
	MessageList *list = g_new(MessageList, 1);

	*list = (MessageList){g_object_ref(messages), picked, data};
	g_object_set_data_full(G_OBJECT(box), "message-list", list, free_list);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(box), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(box, "boxed-list");
	gtk_widget_set_valign(box, GTK_ALIGN_START);
	gtk_widget_set_margin_top(box, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(box, SPACING_NORMAL);
	gtk_widget_set_margin_start(box, SPACING_NORMAL);
	gtk_widget_set_margin_end(box, SPACING_NORMAL);
	gtk_list_box_bind_model(GTK_LIST_BOX(box), messages, create_row, data, NULL);
	g_signal_connect(box, "row-activated", G_CALLBACK(pick_row), list);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), box);
	return scroller;
}
