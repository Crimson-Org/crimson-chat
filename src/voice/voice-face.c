#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "voice/person-volume.h"
#include "voice/talk-key.h"
#include "voice/talking-avatar.h"
#include "voice/voice-face.h"
#include "widgets/css-class.h"
#include "widgets/wrapped-label.h"

typedef struct {
	Session *session;
	/* NULL for the user's own */
	char *user;
	GtkWidget *avatar, *sign, *name;
	/* NULL for a small one */
	GtkWidget *detail;
} VoiceFace;


static void free_face(gpointer data) {
	VoiceFace *shown = data;

	g_free(shown->user);
	g_free(shown);
}


static void open_volume(GtkMenuButton *button, gpointer data) {
	const int WIDTH = 260;
	VoiceFace *shown = data;
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_SMALL), *popover = gtk_popover_new();
	GtkWidget *name = create_wrapped_label(gtk_label_get_text(GTK_LABEL(shown->name)));

	gtk_widget_add_css_class(name, "heading");
	gtk_box_append(GTK_BOX(box), name);
	gtk_box_append(GTK_BOX(box), create_person_volume(shown->session, shown->user));
	gtk_widget_set_size_request(box, WIDTH, -1);
	gtk_popover_set_child(GTK_POPOVER(popover), box);
	gtk_menu_button_set_popover(button, popover);
}


static GtkWidget *create_picture(VoiceFace *shown, int size) {
	GtkWidget *picture = gtk_overlay_new();

	shown->avatar = crimson_talking_avatar_new(shown->session, shown->user, size);
	shown->sign = gtk_image_new();
	gtk_widget_add_css_class(shown->sign, "sign");
	gtk_widget_set_halign(shown->sign, GTK_ALIGN_END);
	gtk_widget_set_valign(shown->sign, GTK_ALIGN_END);
	gtk_widget_set_halign(picture, GTK_ALIGN_CENTER);
	gtk_overlay_set_child(GTK_OVERLAY(picture), shown->avatar);
	gtk_overlay_add_overlay(GTK_OVERLAY(picture), shown->sign);
	return picture;
}


static GtkWidget *create_name(gboolean is_large) {
	const int NAME_LETTERS = 8;
	GtkWidget *name = gtk_label_new(NULL);

	gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
	if (!is_large) {
		gtk_label_set_width_chars(GTK_LABEL(name), NAME_LETTERS);
		gtk_label_set_max_width_chars(GTK_LABEL(name), NAME_LETTERS);
	}
	return name;
}


GtkWidget *create_voice_face(Session *session, const char *user, gboolean is_large) {
	const int SMALL = 40, LARGE_OWN = 64, LARGE = 128;
	int size = !is_large ? SMALL : user ? LARGE : LARGE_OWN;
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT), *face;
	VoiceFace *shown = g_new0(VoiceFace, 1);

	shown->session = session;
	shown->user = g_strdup(user);
	gtk_box_append(GTK_BOX(box), create_picture(shown, size));
	shown->name = create_name(is_large);
	gtk_widget_add_css_class(shown->name, !is_large ? "caption" : user ? "title-2" : "heading");
	gtk_box_append(GTK_BOX(box), shown->name);
	if (is_large) {
		/* The ring of a loud voice ends above the name */
		gtk_widget_set_margin_bottom(gtk_widget_get_first_child(box), size / CRIMSON_TALKING_AVATAR_GROWTH);
		shown->detail = create_wrapped_label(NULL);
		gtk_widget_add_css_class(shown->detail, "dim-label");
		gtk_box_append(GTK_BOX(box), shown->detail);
	}
	face = user ? gtk_menu_button_new() : adw_bin_new();
	if (user) {
		gtk_menu_button_set_child(GTK_MENU_BUTTON(face), box);
		gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(face), FALSE);
		/* Mute and the other buttons are below it */
		gtk_menu_button_set_direction(GTK_MENU_BUTTON(face), GTK_ARROW_UP);
		gtk_menu_button_set_create_popup_func(GTK_MENU_BUTTON(face), open_volume, shown, NULL);
	} else {
		adw_bin_set_child(ADW_BIN(face), box);
	}
	gtk_widget_add_css_class(face, "voice-face");
	set_css_class(face, "large", is_large);
	g_object_set_data_full(G_OBJECT(face), "face", shown, free_face);
	return face;
}


void show_voice_face(GtkWidget *face, const Talker *talker) {
	VoiceFace *shown = g_object_get_data(G_OBJECT(face), "face");
	const char *trouble = describe_reach(talker);
	gboolean is_there = talker->reach == REACH_HEARD || talker->reach == REACH_LOST;
	gboolean is_troubled = is_there && trouble, is_lost = talker->reach == REACH_LOST;

	crimson_talking_avatar_show(CRIMSON_TALKING_AVATAR(shown->avatar), talker);
	set_css_class(face, "away", !is_there);
	gtk_label_set_text(GTK_LABEL(shown->name), talker->is_own ? TEXT_YOU : talker->person->name);
	gtk_image_set_from_icon_name(GTK_IMAGE(shown->sign), is_troubled ? "dialog-warning-symbolic" : "crimson-muted-symbolic");
	set_css_class(shown->sign, "warning", is_troubled && !is_lost);
	set_css_class(shown->sign, "error", !is_troubled || is_lost);
	gtk_widget_set_tooltip_text(shown->sign, is_troubled ? trouble : TEXT_MUTED);
	gtk_widget_set_visible(shown->sign, is_troubled || talker->is_muted);
	if (shown->detail) {
		g_autofree char *key = talker->is_own ? describe_talk_key(shown->session) : NULL;
		gtk_label_set_text(GTK_LABEL(shown->detail), key ? key : trouble ? trouble : "");
		/* Trouble comes and goes, so its place stays */
		gtk_widget_set_visible(shown->detail, !talker->is_own || key);
	}
}
