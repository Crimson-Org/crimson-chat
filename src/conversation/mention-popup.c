#include <adwaita.h>

#include "conversation/mention-popup.h"
#include "media/avatars.h"


/* Two people of one name are told apart by their address, which mentions them too */
static gboolean is_name_shared(GListModel *people, CrimsonRoom *person) {
	guint count = g_list_model_get_n_items(people), same = 0;

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonRoom) other = g_list_model_get_item(people, index);
		same += g_str_equal(other->name, person->name);
	}
	return same > 1;
}


static GtkWidget *create_person(CrimsonRoom *person) {
	const int AVATAR_SIZE = 32, GAP = 10;
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, GAP);
	GtkWidget *avatar = adw_avatar_new(AVATAR_SIZE, NULL, TRUE);
	GtkWidget *name = gtk_label_new(person->name);
	GtkWidget *detail = gtk_label_new(person->preview);

	show_avatar(ADW_AVATAR(avatar), person->name, person->avatar);
	gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
	gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_END);
	gtk_widget_add_css_class(detail, "dim-label");
	gtk_box_append(GTK_BOX(box), avatar);
	gtk_box_append(GTK_BOX(box), name);
	gtk_box_append(GTK_BOX(box), detail);
	return box;
}


static void show_people(GListModel *people, guint position, guint removed, guint added, GtkWidget *popover) {
	WordPopup *popup = g_object_get_data(G_OBJECT(popover), "word-popup");
	Session *session = g_object_get_data(G_OBJECT(popover), "session");

	if (!get_typed_word(popup) || g_strcmp0(get_typed_word(popup), session->mention_text) != 0)
		return;
	clear_words(popup);
	for (guint index = 0; index < g_list_model_get_n_items(people); index++) {
		g_autoptr(CrimsonRoom) person = g_list_model_get_item(people, index);
		g_autofree char *mention = is_name_shared(people, person) ? g_strdup_printf("%s ", person->id)
			: g_strdup_printf("@%s ", person->name);
		add_word(popup, create_person(person), mention, FALSE);
	}
	show_words(popup);
}


static void find_people(WordPopup *popup, const char *typed, gpointer data) {
	Session *session = data;
	const char *room_id = g_object_get_data(G_OBJECT(get_word_popover(popup)), "room");

	if (!room_id)
		room_id = session->open_room_id;
	if (room_id)
		find_mentionable(session, room_id, typed);
}


WordPopup *create_mention_popup(Session *session, GtkTextView *field, const char *room_id) {
	static const WordKind KIND = {.mark = '@', .list = find_people};
	WordPopup *popup = create_word_popup(&KIND, field, session);
	GtkWidget *popover = get_word_popover(popup);

	g_object_set_data(G_OBJECT(popover), "word-popup", popup);
	g_object_set_data(G_OBJECT(popover), "session", session);
	g_object_set_data_full(G_OBJECT(popover), "room", g_strdup(room_id), g_free);
	g_signal_connect_object(session->mentionable, "items-changed", G_CALLBACK(show_people), popover, 0);
	return popup;
}
