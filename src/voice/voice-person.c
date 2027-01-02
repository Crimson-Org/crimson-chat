#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "voice/person-volume.h"
#include "voice/talk-key.h"
#include "voice/talking-avatar.h"
#include "voice/voice-face.h"
#include "voice/voice-person.h"

typedef struct {
	Session *session;
	/* The volume is NULL for the user's own */
	GtkWidget *avatar, *muted, *volume, *face;
} VoicePerson;


static GtkWidget *create_volume_row(GtkWidget *volume) {
	GtkWidget *row = gtk_list_box_row_new();

	gtk_widget_set_margin_start(volume, SPACING_NORMAL);
	gtk_widget_set_margin_end(volume, SPACING_NORMAL);
	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), volume);
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
	return row;
}


static char *describe_person(const Session *session, const Talker *talker) {
	g_autofree char *key = talker->is_own ? describe_talk_key(session) : NULL;

	if (key)
		return g_strdup_printf("%s\n%s", TEXT_YOU, key);
	return g_strdup(talker->is_own ? TEXT_YOU : describe_reach(talker));
}


void show_voice_person(GtkWidget *row, const Talker *talker) {
	VoicePerson *shown = g_object_get_data(G_OBJECT(row), "person");
	g_autofree char *detail = describe_person(shown->session, talker);

	crimson_talking_avatar_show(CRIMSON_TALKING_AVATAR(shown->avatar), talker);
	gtk_widget_set_visible(shown->muted, talker->is_muted);
	g_object_set(row, "title", talker->person->name, "subtitle", detail ? detail : "", NULL);
	if (shown->volume)
		show_person_volume(shown->volume);
	show_voice_face(shown->face, talker);
}


GtkWidget *find_voice_face(GtkWidget *row) {
	VoicePerson *shown = g_object_get_data(G_OBJECT(row), "person");

	return shown->face;
}


GtkWidget *create_voice_person(Session *session, const Talker *talker) {
	/* The arrow of the others, with the space before it */
	const int AVATAR_SIZE = 52, ARROW_WIDTH = 22;
	const char *user = talker->is_own ? NULL : talker->person->id;
	GtkWidget *row = talker->is_own ? adw_action_row_new() : adw_expander_row_new();
	VoicePerson *shown = g_new0(VoicePerson, 1);

	shown->session = session;
	shown->avatar = crimson_talking_avatar_new(session, user, AVATAR_SIZE);
	shown->muted = gtk_image_new_from_icon_name("crimson-muted-symbolic");
	shown->face = create_voice_face(session, user, FALSE);
	gtk_widget_set_tooltip_text(shown->muted, TEXT_MUTED);
	gtk_widget_add_css_class(shown->muted, "error");
	gtk_widget_add_css_class(row, "voice-person");
	g_object_set_data_full(G_OBJECT(row), "person", shown, g_free);
	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	if (talker->is_own) {
		gtk_widget_set_margin_end(shown->muted, ARROW_WIDTH);
		adw_action_row_add_prefix(ADW_ACTION_ROW(row), shown->avatar);
		adw_action_row_add_suffix(ADW_ACTION_ROW(row), shown->muted);
	} else {
		shown->volume = create_person_volume(session, user);
		adw_expander_row_add_prefix(ADW_EXPANDER_ROW(row), shown->avatar);
		adw_expander_row_add_suffix(ADW_EXPANDER_ROW(row), shown->muted);
		adw_expander_row_add_row(ADW_EXPANDER_ROW(row), create_volume_row(shown->volume));
	}
	show_voice_person(row, talker);
	return row;
}
