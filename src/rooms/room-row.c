#include "media/avatars.h"
#include "rooms/room-row.h"


GtkWidget *create_picture_row(const char *name, const char *picture) {
	const int AVATAR_SIZE = 40;
	GtkWidget *row = adw_action_row_new();
	GtkWidget *avatar = adw_avatar_new(AVATAR_SIZE, NULL, TRUE);

	show_avatar(ADW_AVATAR(avatar), name, picture);
	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), name);
	adw_action_row_set_title_lines(ADW_ACTION_ROW(row), 1);
	adw_action_row_add_prefix(ADW_ACTION_ROW(row), avatar);
	return row;
}


/* A long ID breaks after its colon first, and never gets a hyphen, which would look like a part of it */
GtkWidget *create_person_row(CrimsonRoom *person) {
	GtkWidget *row = create_picture_row(person->name, person->avatar);
	g_auto(GStrv) parts = g_strsplit(person->id, ":", 2);
	g_autofree char *breakable = g_strjoinv(":\u200B", parts);
	g_autofree char *name = g_markup_escape_text(person->name, -1);
	g_autofree char *id = g_markup_printf_escaped("<span insert_hyphens=\"false\">%s</span>", breakable);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), name);
	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), TRUE);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), id);
	return row;
}


GtkWidget *create_room_row(gpointer item, gpointer data) {
	CrimsonRoom *room = item;
	GtkWidget *row = create_picture_row(room->name, room->avatar);
	/* The title over rooms to join already says what they are */
	g_autofree char *kind = room->is_public ? describe_members(room) : describe_find(room);

	if (room->is_space)
		gtk_widget_add_css_class(row, "space-row");
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), kind);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
	return row;
}
