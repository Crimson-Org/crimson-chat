#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "conversation/pinned-bar.h"
#include "lang/en.h"
#include "widgets/covered-label.h"

typedef struct {
	Session *session;
	PinnedChosen chosen;
	gpointer data;
	GtkWidget *revealer, *title, *text;
	/* The event ID of the message to show, so opening its thread and coming back keeps the place. The newest shows
	 * without it */
	char *shown_id;
	gulong pinned_handler;
} PinnedBar;


static guint find_shown(PinnedBar *bar) {
	GListModel *pinned = G_LIST_MODEL(bar->session->pinned);

	for (guint index = 0; index < g_list_model_get_n_items(pinned); index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(pinned, index);
		if (g_strcmp0(message->event_id, bar->shown_id) == 0)
			return index;
	}
	return 0;
}


/* A thread has no pins of its own */
static void show_pinned(PinnedBar *bar) {
	GListModel *pinned = G_LIST_MODEL(bar->session->pinned);
	guint count = bar->session->open_thread_id ? 0 : g_list_model_get_n_items(pinned);
	guint shown = find_shown(bar);
	g_autoptr(CrimsonMessage) message = count > 0 ? g_list_model_get_item(pinned, shown) : NULL;

	/* The bar keeps its last message while it slides away */
	gtk_revealer_set_reveal_child(GTK_REVEALER(bar->revealer), message != NULL);
	if (!message)
		return;
	g_autofree char *title = count == 1 ? g_strdup(TEXT_PINNED_MESSAGE)
		: g_strdup_printf(TEXT_PINNED_MESSAGES, shown + 1, count);
	g_autofree char *line = g_strdup_printf("%s: %s", message->sender, message->text);
	gtk_label_set_text(GTK_LABEL(bar->title), title);
	show_covered_line(GTK_LABEL(bar->text), g_strdelimit(line, "\n\r", ' '));
}


static void click_bar(GtkButton *button, PinnedBar *bar) {
	GListModel *pinned = G_LIST_MODEL(bar->session->pinned);
	guint shown = find_shown(bar);
	g_autoptr(CrimsonMessage) message = g_list_model_get_item(pinned, shown);

	if (!message)
		return;
	g_autoptr(CrimsonMessage) next = g_list_model_get_item(pinned, (shown + 1) % g_list_model_get_n_items(pinned));
	g_free(bar->shown_id);
	bar->shown_id = g_strdup(next->event_id);
	show_pinned(bar);
	bar->chosen(message, bar->data);
}


static void follow_pinned(GListModel *pinned, guint position, guint removed, guint added, PinnedBar *bar) {
	show_pinned(bar);
}


static void free_bar(gpointer data) {
	PinnedBar *bar = data;

	g_signal_handler_disconnect(bar->session->pinned, bar->pinned_handler);
	g_free(bar->shown_id);
	g_free(bar);
}


GtkWidget *create_pinned_bar(Session *session, PinnedChosen chosen, gpointer data) {
	PinnedBar *bar = g_new0(PinnedBar, 1);
	GtkWidget *button = gtk_button_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL);
	GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	*bar = (PinnedBar){.session = session, .chosen = chosen, .data = data};
	bar->title = create_label("message-reply-sender");
	bar->text = create_label("message-reply-text");
	gtk_label_set_wrap(GTK_LABEL(bar->text), FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(bar->text), PANGO_ELLIPSIZE_END);
	gtk_box_append(GTK_BOX(texts), bar->title);
	gtk_box_append(GTK_BOX(texts), create_covered_label(bar->text));
	gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name("view-pin-symbolic"));
	gtk_box_append(GTK_BOX(box), texts);
	gtk_button_set_child(GTK_BUTTON(button), box);
	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, "pinned-bar");
	g_signal_connect(button, "clicked", G_CALLBACK(click_bar), bar);
	bar->revealer = gtk_revealer_new();
	gtk_revealer_set_child(GTK_REVEALER(bar->revealer), button);
	bar->pinned_handler = g_signal_connect(session->pinned, "items-changed", G_CALLBACK(follow_pinned), bar);
	g_object_set_data_full(G_OBJECT(bar->revealer), "pinned-bar", bar, free_bar);
	return bar->revealer;
}
