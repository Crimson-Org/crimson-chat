#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "rooms/more-rooms.h"

typedef struct {
	GtkWidget *bar, *arrow, *revealer, *list;
	MoreRoomsFolded folded;
	gpointer data;
} MoreRooms;


static void show_folded(MoreRooms *more, gboolean is_folded) {
	gtk_revealer_set_reveal_child(GTK_REVEALER(more->revealer), !is_folded);
	gtk_image_set_from_icon_name(GTK_IMAGE(more->arrow), is_folded ? "pan-up-symbolic" : "pan-down-symbolic");
	gtk_accessible_update_state(GTK_ACCESSIBLE(more->bar), GTK_ACCESSIBLE_STATE_EXPANDED, !is_folded, -1);
}


static void click_bar(GtkButton *bar, MoreRooms *more) {
	const guint SLIDE_MILLISECONDS = 250;
	gboolean is_folded = gtk_revealer_get_reveal_child(GTK_REVEALER(more->revealer));

	gtk_revealer_set_transition_duration(GTK_REVEALER(more->revealer), SLIDE_MILLISECONDS);
	show_folded(more, is_folded);
	more->folded(is_folded, more->data);
}


static GtkWidget *create_bar(MoreRooms *more) {
	GtkWidget *bar = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkWidget *title = gtk_label_new(TEXT_MORE_IN_SPACE);

	more->arrow = gtk_image_new();
	gtk_label_set_xalign(GTK_LABEL(title), 0);
	gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
	gtk_widget_set_hexpand(title, TRUE);
	gtk_box_append(GTK_BOX(box), title);
	gtk_box_append(GTK_BOX(box), more->arrow);
	gtk_button_set_child(GTK_BUTTON(bar), box);
	gtk_widget_add_css_class(bar, "flat");
	g_signal_connect(bar, "clicked", G_CALLBACK(click_bar), more);
	return bar;
}


GtkWidget *create_more_rooms_bar(Session *session, GListModel *rooms, ChatChosen chosen, MoreRoomsFolded folded,
	gpointer data) {
	MoreRooms *more = g_new(MoreRooms, 1);
	GtkWidget *widget = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	more->folded = folded;
	more->data = data;
	more->bar = create_bar(more);
	/* None of them has a menu, since the user is in none */
	more->list = create_chat_list(session, chosen, NULL, data);
	set_chat_list_compact(more->list);
	add_chat_section(more->list, rooms, NULL, FALSE);
	more->revealer = gtk_revealer_new();
	gtk_revealer_set_transition_type(GTK_REVEALER(more->revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
	gtk_revealer_set_child(GTK_REVEALER(more->revealer), more->list);
	show_folded(more, TRUE);
	gtk_box_append(GTK_BOX(widget), more->bar);
	gtk_box_append(GTK_BOX(widget), more->revealer);
	gtk_widget_add_css_class(widget, "more-rooms");
	gtk_widget_set_visible(widget, FALSE);
	g_object_set_data_full(G_OBJECT(widget), "more-rooms", more, g_free);
	return widget;
}


void show_more_rooms_bar(GtkWidget *bar, gboolean is_shown, gboolean is_folded) {
	MoreRooms *more = g_object_get_data(G_OBJECT(bar), "more-rooms");

	gtk_widget_set_visible(bar, is_shown);
	/* A slide that the user started goes on */
	if (gtk_revealer_get_reveal_child(GTK_REVEALER(more->revealer)) == !is_folded)
		return;
	gtk_revealer_set_transition_duration(GTK_REVEALER(more->revealer), 0);
	show_folded(more, is_folded);
}


void select_more_room(GtkWidget *bar, const char *room_id) {
	MoreRooms *more = g_object_get_data(G_OBJECT(bar), "more-rooms");

	select_listed_chat(more->list, room_id);
}
