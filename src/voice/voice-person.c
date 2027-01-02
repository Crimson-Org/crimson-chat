#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "voice/talk-key.h"
#include "voice/voice-person.h"
#include "widgets/css-class.h"
#include "widgets/setting-rows.h"
#include "widgets/wrapped-label.h"

typedef struct {
	Session *session;
	char *user;
	GtkWidget *avatar, *muted, *volume;
	GtkWidget *face, *face_avatar, *face_sign, *face_name;
} VoicePerson;


static void free_person(gpointer data) {
	VoicePerson *shown = data;

	g_free(shown->user);
	g_free(shown);
}


static void follow_volume(GtkRange *slider, VoicePerson *shown) {
	set_person_volume(shown->session, shown->user, (int)gtk_range_get_value(slider));
}


static GtkWidget *create_volume(VoicePerson *shown) {
	GtkWidget *slider = create_slider(TEXT_VOLUME, 0, MOST_PERSON_VOLUME, get_person_volume(shown->user));

	show_percent(slider);
	gtk_scale_add_mark(GTK_SCALE(slider), USUAL_PERSON_VOLUME, GTK_POS_BOTTOM, NULL);
	gtk_widget_set_hexpand(slider, TRUE);
	g_signal_connect(slider, "value-changed", G_CALLBACK(follow_volume), shown);
	return slider;
}


static GtkWidget *put_beside_speaker(GtkWidget *volume) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

	gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name("audio-volume-high-symbolic"));
	gtk_box_append(GTK_BOX(box), volume);
	return box;
}


static GtkWidget *create_volume_row(VoicePerson *shown) {
	GtkWidget *row = gtk_list_box_row_new(), *box;

	shown->volume = create_volume(shown);
	box = put_beside_speaker(shown->volume);
	gtk_widget_set_margin_start(box, SPACING_NORMAL);
	gtk_widget_set_margin_end(box, SPACING_NORMAL);
	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
	return row;
}


static char *describe_own(const Session *session) {
	g_autofree char *key = describe_talk_key(session);

	return key ? g_strdup_printf("%s\n%s", TEXT_YOU, key) : g_strdup(TEXT_YOU);
}


static char *describe_talker(const Session *session, const Talker *talker) {
	if (talker->is_own)
		return describe_own(session);
	return g_strdup(talker->reach == REACH_CONNECTING ? TEXT_CONNECTING
		: talker->reach == REACH_LOST ? TEXT_CANNOT_BE_HEARD : "");
}


static void show_face(VoicePerson *shown, const Talker *talker, const char *detail) {
	gboolean is_lost = talker->reach == REACH_LOST;

	show_room_avatar(ADW_AVATAR(shown->face_avatar), talker->person);
	set_css_class(shown->face, "talking", talker->is_talking && !talker->is_muted);
	gtk_label_set_text(GTK_LABEL(shown->face_name), talker->is_own ? TEXT_YOU : talker->person->name);
	gtk_image_set_from_icon_name(GTK_IMAGE(shown->face_sign), is_lost ? "dialog-warning-symbolic" : "crimson-muted-symbolic");
	gtk_widget_set_tooltip_text(shown->face_sign, is_lost ? detail : TEXT_MUTED);
	gtk_widget_set_visible(shown->face_sign, is_lost || talker->is_muted);
}


void show_voice_person(GtkWidget *row, const Talker *talker) {
	VoicePerson *shown = g_object_get_data(G_OBJECT(row), "person");
	g_autofree char *detail = describe_talker(shown->session, talker);

	show_room_avatar(ADW_AVATAR(shown->avatar), talker->person);
	set_css_class(shown->avatar, "talking", talker->is_talking && !talker->is_muted);
	gtk_widget_set_visible(shown->muted, talker->is_muted);
	g_object_set(row, "title", talker->person->name, "subtitle", detail, NULL);
	/* The face may have changed it */
	if (shown->volume && (int)gtk_range_get_value(GTK_RANGE(shown->volume)) != get_person_volume(shown->user))
		gtk_range_set_value(GTK_RANGE(shown->volume), get_person_volume(shown->user));
	show_face(shown, talker, detail);
}


static void open_face(GtkMenuButton *button, gpointer data) {
	const int WIDTH = 260;
	VoicePerson *shown = data;
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_SMALL), *popover = gtk_popover_new();
	GtkWidget *name = create_wrapped_label(gtk_label_get_text(GTK_LABEL(shown->face_name)));

	gtk_widget_add_css_class(name, "heading");
	gtk_box_append(GTK_BOX(box), name);
	gtk_box_append(GTK_BOX(box), put_beside_speaker(create_volume(shown)));
	gtk_widget_set_size_request(box, WIDTH, -1);
	gtk_popover_set_child(GTK_POPOVER(popover), box);
	gtk_menu_button_set_popover(button, popover);
}


static GtkWidget *create_face_picture(VoicePerson *shown) {
	const int AVATAR_SIZE = 40;
	GtkWidget *picture = gtk_overlay_new();

	shown->face_avatar = adw_avatar_new(AVATAR_SIZE, NULL, TRUE);
	shown->face_sign = gtk_image_new();
	gtk_widget_add_css_class(shown->face_sign, "sign");
	gtk_widget_add_css_class(shown->face_sign, "error");
	gtk_widget_set_halign(shown->face_sign, GTK_ALIGN_END);
	gtk_widget_set_valign(shown->face_sign, GTK_ALIGN_END);
	gtk_widget_set_halign(picture, GTK_ALIGN_CENTER);
	gtk_overlay_set_child(GTK_OVERLAY(picture), shown->face_avatar);
	gtk_overlay_add_overlay(GTK_OVERLAY(picture), shown->face_sign);
	return picture;
}


static void create_face(VoicePerson *shown, gboolean is_own) {
	const int NAME_LETTERS = 8;
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT);

	shown->face_name = gtk_label_new(NULL);
	gtk_label_set_ellipsize(GTK_LABEL(shown->face_name), PANGO_ELLIPSIZE_END);
	gtk_label_set_width_chars(GTK_LABEL(shown->face_name), NAME_LETTERS);
	gtk_label_set_max_width_chars(GTK_LABEL(shown->face_name), NAME_LETTERS);
	gtk_widget_add_css_class(shown->face_name, "caption");
	gtk_box_append(GTK_BOX(box), create_face_picture(shown));
	gtk_box_append(GTK_BOX(box), shown->face_name);
	shown->face = is_own ? adw_bin_new() : gtk_menu_button_new();
	if (is_own) {
		adw_bin_set_child(ADW_BIN(shown->face), box);
	} else {
		gtk_menu_button_set_child(GTK_MENU_BUTTON(shown->face), box);
		gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(shown->face), FALSE);
		/* Mute and the other buttons are below it */
		gtk_menu_button_set_direction(GTK_MENU_BUTTON(shown->face), GTK_ARROW_UP);
		gtk_menu_button_set_create_popup_func(GTK_MENU_BUTTON(shown->face), open_face, shown, NULL);
	}
	gtk_widget_add_css_class(shown->face, "voice-face");
}


GtkWidget *find_voice_face(GtkWidget *row) {
	VoicePerson *shown = g_object_get_data(G_OBJECT(row), "person");

	return shown->face;
}


GtkWidget *create_voice_person(Session *session, const Talker *talker) {
	/* The arrow of the others, with the space before it */
	const int AVATAR_SIZE = 40, ARROW_WIDTH = 22;
	GtkWidget *row = talker->is_own ? adw_action_row_new() : adw_expander_row_new();
	VoicePerson *shown = g_new0(VoicePerson, 1);

	shown->session = session;
	shown->user = g_strdup(talker->person->id);
	shown->avatar = adw_avatar_new(AVATAR_SIZE, NULL, TRUE);
	shown->muted = gtk_image_new_from_icon_name("crimson-muted-symbolic");
	gtk_widget_set_tooltip_text(shown->muted, TEXT_MUTED);
	gtk_widget_add_css_class(shown->muted, "error");
	g_object_set_data_full(G_OBJECT(row), "person", shown, free_person);
	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	if (talker->is_own) {
		gtk_widget_set_margin_end(shown->muted, ARROW_WIDTH);
		adw_action_row_add_prefix(ADW_ACTION_ROW(row), shown->avatar);
		adw_action_row_add_suffix(ADW_ACTION_ROW(row), shown->muted);
	} else {
		adw_expander_row_add_prefix(ADW_EXPANDER_ROW(row), shown->avatar);
		adw_expander_row_add_suffix(ADW_EXPANDER_ROW(row), shown->muted);
		adw_expander_row_add_row(ADW_EXPANDER_ROW(row), create_volume_row(shown));
	}
	create_face(shown, talker->is_own);
	show_voice_person(row, talker);
	return row;
}
