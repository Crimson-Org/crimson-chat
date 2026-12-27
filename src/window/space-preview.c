#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "rooms/room-row.h"
#include "window/space-preview.h"

typedef struct {
	Session *session;
	GtkWidget *title, *list, *spinner, *cut_short;
	ChatChosen chosen;
	gpointer data;
} SpacePreview;


static void choose_row(GtkListBox *list, GtkListBoxRow *row, SpacePreview *preview) {
	g_autoptr(CrimsonRoom) room = g_list_model_get_item(G_LIST_MODEL(preview->session->space_preview),
		(guint)gtk_list_box_row_get_index(row));

	preview->chosen(room, preview->data);
}


static void follow_preview(SpacePreview *preview) {
	gboolean has_rooms = g_list_model_get_n_items(G_LIST_MODEL(preview->session->space_preview)) > 0;

	gtk_widget_set_visible(preview->title, has_rooms);
	gtk_widget_set_visible(preview->list, has_rooms);
	gtk_widget_set_visible(preview->spinner, preview->session->is_previewing);
	gtk_widget_set_visible(preview->cut_short, preview->session->is_preview_cut_short);
}


GtkWidget *create_space_preview(Session *session, ChatChosen chosen, gpointer data) {
	SpacePreview *preview = g_new(SpacePreview, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_NORMAL);

	*preview = (SpacePreview){session, gtk_label_new(TEXT_ROOMS), gtk_list_box_new(), create_loading_spinner(),
		gtk_label_new(TEXT_ROOMS_CUT_SHORT), chosen, data};
	gtk_widget_add_css_class(preview->cut_short, "dim-label");
	gtk_label_set_xalign(GTK_LABEL(preview->title), 0);
	gtk_widget_add_css_class(preview->title, "heading");
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(preview->list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(preview->list, "boxed-list");
	gtk_list_box_bind_model(GTK_LIST_BOX(preview->list), G_LIST_MODEL(session->space_preview), create_room_row, NULL, NULL);
	g_signal_connect(preview->list, "row-activated", G_CALLBACK(choose_row), preview);
	g_signal_connect_swapped(session->space_preview, "items-changed", G_CALLBACK(follow_preview), preview);
	gtk_box_append(GTK_BOX(box), preview->title);
	gtk_box_append(GTK_BOX(box), preview->list);
	gtk_box_append(GTK_BOX(box), preview->spinner);
	gtk_box_append(GTK_BOX(box), preview->cut_short);
	follow_preview(preview);
	return box;
}
