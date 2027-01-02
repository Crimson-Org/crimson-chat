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
	GtkWidget *wait, *avatar, *name_box, *name, *muted, *rate;
	gboolean is_screen, is_own, shows_rate;
} CameraTile;


static CameraTile *read_tile(GtkWidget *tile) {
	return g_object_get_data(G_OBJECT(tile), "tile");
}


gboolean is_others_screen(GtkWidget *tile) {
	const CameraTile *shown = read_tile(tile);

	return shown->is_screen && !shown->is_own;
}


/* Nothing is measured in the first second */
static void show_rate(CameraTile *shown) {
	gtk_widget_set_visible(shown->rate, shown->shows_rate && gtk_label_get_text(GTK_LABEL(shown->rate))[0]);
}


static void follow_rate(GtkWidget *view, guint rate, CameraTile *shown) {
	g_autofree char *text = g_strdup_printf(TEXT_PICTURES_PER_SECOND, rate);

	gtk_label_set_text(GTK_LABEL(shown->rate), text);
	show_rate(shown);
}


void set_tile_labels(GtkWidget *tile, gboolean shows_name, gboolean shows_rate) {
	CameraTile *shown = read_tile(tile);

	gtk_widget_set_visible(shown->name_box, shows_name);
	shown->shows_rate = shows_rate;
	show_rate(shown);
}


void show_camera_tile(GtkWidget *tile, const Talker *talker) {
	CameraTile *shown = read_tile(tile);

	show_room_avatar(ADW_AVATAR(shown->avatar), talker->person);
	gtk_label_set_text(GTK_LABEL(shown->name), talker->is_own ? TEXT_YOU : talker->person->name);
	gtk_widget_set_visible(shown->muted, talker->is_muted && !shown->is_screen);
	set_css_class(tile, "lit", talker->is_talking && !talker->is_muted && !shown->is_screen);
}


static GtkWidget *create_name(CameraTile *shown) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	shown->name_box = box;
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


static GtkWidget *create_rate(CameraTile *shown) {
	shown->rate = create_label("caption");
	gtk_widget_add_css_class(shown->rate, "numeric");
	gtk_widget_add_css_class(shown->rate, "rate");
	gtk_widget_set_halign(shown->rate, GTK_ALIGN_START);
	gtk_widget_set_valign(shown->rate, GTK_ALIGN_START);
	gtk_widget_set_visible(shown->rate, FALSE);
	return shown->rate;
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
	shown->is_own = talker->is_own;
	g_signal_connect(view, "started", G_CALLBACK(follow_first_picture), shown);
	g_signal_connect(view, "measured", G_CALLBACK(follow_rate), shown);
	/* The others never make the tile larger, since only the first one is measured */
	gtk_overlay_set_child(GTK_OVERLAY(overlay), view);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), create_wait(shown));
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), create_name(shown));
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), create_rate(shown));
	gtk_button_set_child(GTK_BUTTON(tile), overlay);
	gtk_widget_add_css_class(tile, "camera-tile");
	g_object_set_data_full(G_OBJECT(tile), "tile", shown, g_free);
	show_camera_tile(tile, talker);
	return tile;
}
