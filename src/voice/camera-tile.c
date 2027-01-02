#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "voice/camera-tile.h"
#include "voice/camera-view.h"
#include "widgets/css-class.h"

typedef struct {
	GtkWidget *wait, *avatar, *name, *muted;
	gboolean is_screen;
} CameraTile;


static CameraTile *read_tile(GtkWidget *tile) {
	return g_object_get_data(G_OBJECT(tile), "tile");
}


gboolean is_screen_tile(GtkWidget *tile) {
	return read_tile(tile)->is_screen;
}


const char *get_tile_person(GtkWidget *tile) {
	return gtk_label_get_text(GTK_LABEL(read_tile(tile)->name));
}


void show_camera_tile(GtkWidget *tile, const Talker *talker) {
	CameraTile *shown = read_tile(tile);

	show_room_avatar(ADW_AVATAR(shown->avatar), talker->person);
	gtk_label_set_text(GTK_LABEL(shown->name), talker->person->name);
	gtk_widget_set_visible(shown->muted, talker->is_muted && !shown->is_screen);
	set_css_class(tile, "lit", talker->is_talking && !talker->is_muted && !shown->is_screen);
}


static GtkWidget *create_labels(CameraTile *shown) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	shown->name = create_label("caption-heading");
	gtk_label_set_wrap(GTK_LABEL(shown->name), FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(shown->name), PANGO_ELLIPSIZE_END);
	shown->muted = gtk_image_new_from_icon_name("crimson-muted-symbolic");
	gtk_widget_set_tooltip_text(shown->muted, TEXT_MUTED);
	gtk_widget_add_css_class(box, "name");
	gtk_widget_set_halign(box, GTK_ALIGN_START);
	gtk_widget_set_valign(box, GTK_ALIGN_END);
	if (shown->is_screen)
		gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name("crimson-screen-symbolic"));
	gtk_box_append(GTK_BOX(box), shown->name);
	gtk_box_append(GTK_BOX(box), shown->muted);
	return box;
}


/* Newcomers wait a few seconds for the key to what the others send */
static GtkWidget *create_wait(CameraTile *shown) {
	/* All fit above the name in the smallest tile */
	const int AVATAR_SIZE = 36, SPINNER_SIZE = 48, NAME_HEIGHT = 24;
	GtkWidget *wait = gtk_overlay_new(), *spinner = create_loading_spinner();

	shown->wait = wait;
	shown->avatar = adw_avatar_new(AVATAR_SIZE, NULL, TRUE);
	gtk_widget_set_halign(shown->avatar, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(shown->avatar, GTK_ALIGN_CENTER);
	gtk_widget_set_size_request(spinner, SPINNER_SIZE, SPINNER_SIZE);
	gtk_widget_set_size_request(wait, SPINNER_SIZE, SPINNER_SIZE);
	gtk_widget_set_halign(wait, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(wait, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_bottom(wait, NAME_HEIGHT);
	gtk_overlay_set_child(GTK_OVERLAY(wait), shown->avatar);
	gtk_overlay_add_overlay(GTK_OVERLAY(wait), spinner);
	return wait;
}


static void follow_first_picture(GtkWidget *view, CameraTile *shown) {
	gtk_widget_set_visible(shown->wait, FALSE);
}


GtkWidget *create_camera_tile(Session *session, const Talker *talker, gboolean is_screen) {
	GtkWidget *tile = gtk_button_new(), *overlay = gtk_overlay_new();
	GtkWidget *view = create_camera_view(session, is_screen ? talker->screen : talker->camera, is_screen);
	CameraTile *shown = g_new0(CameraTile, 1);

	shown->is_screen = is_screen;
	g_signal_connect(view, "started", G_CALLBACK(follow_first_picture), shown);
	/* The others never make the tile larger, since only the first one is measured */
	gtk_overlay_set_child(GTK_OVERLAY(overlay), view);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), create_wait(shown));
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), create_labels(shown));
	gtk_button_set_child(GTK_BUTTON(tile), overlay);
	gtk_widget_add_css_class(tile, "camera-tile");
	g_object_set_data_full(G_OBJECT(tile), "tile", shown, g_free);
	show_camera_tile(tile, talker);
	return tile;
}
