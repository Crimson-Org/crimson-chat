#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "conversation/message-meta.h"
#include "conversation/message-text.h"
#include "lang/en.h"
#include "widgets/dialog-toasts.h"
#include "widgets/over-chat.h"
#include "widgets/text-scroll.h"
#include "window/browsed-view.h"
#include "window/message-edits.h"
#include "window/message-list.h"


static GtkWidget *create_version_row(gpointer item, gpointer media) {
	CrimsonMessage *version = item;
	GtkWidget *row = gtk_list_box_row_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_HAIRLINE);
	MessageText *text = create_message_text(NULL, media, NULL);
	g_autofree char *moment = describe_moment(version->time);
	g_autofree char *about = g_strdup_printf(version->is_edited ? TEXT_EDITED_AT : TEXT_SENT_AT, moment);
	GtkWidget *time = gtk_label_new(about);

	show_message_text(text, version);
	gtk_label_set_xalign(GTK_LABEL(time), 0);
	gtk_widget_add_css_class(time, "dim-label");
	gtk_widget_add_css_class(time, "caption");
	gtk_widget_add_css_class(box, "message-version");
	gtk_box_append(GTK_BOX(box), time);
	gtk_box_append(GTK_BOX(box), get_text_widget(text));
	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
	gtk_widget_set_focusable(row, FALSE);
	return row;
}


/* Another list may have taken its place while the dialog closed */
static void forget_edits(GtkWidget *dialog, Session *session) {
	if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(dialog), "browse-count")) == (int)session->browse_count)
		forget_browsed(session);
}


void present_edits(GtkWidget *parent, Session *session, MediaCache *media, const char *event_id) {
	const int WIDTH = 420, HEIGHT = 480;
	AdwDialog *dialog = adw_dialog_new();
	GtkWidget *view = adw_toolbar_view_new();
	GListModel *versions = G_LIST_MODEL(session->browsed);
	GtkWidget *scroller = create_message_list(versions, create_version_row, NULL, media);

	browse_edits(session, event_id);
	scroll_text_with_keyboard(scroller);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), create_browsed_view(session, versions, scroller, TEXT_NO_EDITS));
	g_object_set_data(G_OBJECT(dialog), "browse-count", GINT_TO_POINTER((int)session->browse_count));
	g_signal_connect(dialog, "destroy", G_CALLBACK(forget_edits), session);
	adw_dialog_set_title(dialog, TEXT_EDITS);
	adw_dialog_set_content_width(dialog, WIDTH);
	adw_dialog_set_content_height(dialog, HEIGHT);
	set_dialog_content(dialog, view);
	keep_over_chat(dialog);
	adw_dialog_present(dialog, parent);
}
