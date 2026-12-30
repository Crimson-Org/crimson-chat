#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "conversation/place-view.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "widgets/dialog-toasts.h"

#define CLOSE_UP 16

typedef struct {
	CrimsonMapView *map;
	Session *session;
	/* The newest of the message that was opened */
	CrimsonMessage *message;
	AdwWindowTitle *title;
	GtkLinkButton *browser;
	/* The ID of each message of a live place to the marker of its sender */
	GHashTable *faces;
	guint ending;
} PlaceView;


static void free_view(gpointer data) {
	PlaceView *view = data;

	g_clear_handle_id(&view->ending, g_source_remove);
	g_hash_table_unref(view->faces);
	g_object_unref(view->message);
	g_free(view);
}


GtkWidget *create_place_pin(void) {
	const int PIN_SIZE = 40;
	GtkWidget *pin = gtk_image_new_from_icon_name("crimson-place");

	gtk_image_set_pixel_size(GTK_IMAGE(pin), PIN_SIZE);
	gtk_widget_set_valign(pin, GTK_ALIGN_END);
	gtk_widget_add_css_class(pin, "place-pin");
	return pin;
}


GtkWidget *create_place_face(void) {
	const int FACE_SIZE = 40;
	GtkWidget *face = adw_avatar_new(FACE_SIZE, NULL, TRUE);

	gtk_widget_add_css_class(face, "place-face");
	return face;
}


void show_place_face(GtkWidget *face, CrimsonMessage *message) {
	show_avatar(ADW_AVATAR(face), message->sender_id, message->sender, message->avatar);
}


static void click_closer(GtkButton *button, CrimsonMapView *map) {
	crimson_map_view_zoom(map, 1);
}


static void click_farther(GtkButton *button, CrimsonMapView *map) {
	crimson_map_view_zoom(map, -1);
}


static void click_back(GtkButton *button, PlaceView *view) {
	crimson_map_view_show_place(view->map, view->message->latitude, view->message->longitude, CLOSE_UP);
}


static GtkWidget *create_button(const char *icon, const char *tooltip, GCallback clicked, gpointer data) {
	GtkWidget *button = gtk_button_new_from_icon_name(icon);

	gtk_widget_set_tooltip_text(button, tooltip);
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_add_css_class(button, "circular");
	gtk_widget_add_css_class(button, "osd");
	g_signal_connect(button, "clicked", clicked, data);
	return button;
}


GtkWidget *create_zoom_buttons(CrimsonMapView *map) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_SMALL);

	gtk_box_append(GTK_BOX(box), create_button("list-add-symbolic", TEXT_CLOSER, G_CALLBACK(click_closer), map));
	gtk_box_append(GTK_BOX(box), create_button("list-remove-symbolic", TEXT_FARTHER, G_CALLBACK(click_farther), map));
	gtk_widget_set_halign(box, GTK_ALIGN_START);
	gtk_widget_set_valign(box, GTK_ALIGN_END);
	gtk_widget_set_margin_start(box, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(box, SPACING_NORMAL);
	return box;
}


static GtkWidget *create_buttons(PlaceView *view) {
	GtkWidget *box = create_zoom_buttons(view->map);
	GtkWidget *back = create_button("mark-location-symbolic", TEXT_BACK_TO_PLACE, G_CALLBACK(click_back), view);

	gtk_widget_set_margin_bottom(back, SPACING_NORMAL);
	gtk_box_prepend(GTK_BOX(box), back);
	return box;
}


static GtkWidget *create_header(PlaceView *view) {
	GtkWidget *header = adw_header_bar_new(), *browser = gtk_link_button_new(view->message->place_link);

	gtk_button_set_icon_name(GTK_BUTTON(browser), "adw-external-link-symbolic");
	gtk_widget_remove_css_class(browser, "link");
	gtk_widget_set_tooltip_text(browser, TEXT_OPEN_IN_BROWSER);
	adw_header_bar_pack_start(ADW_HEADER_BAR(header), browser);
	view->browser = GTK_LINK_BUTTON(browser);
	view->title = ADW_WINDOW_TITLE(adw_window_title_new("", ""));
	adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), GTK_WIDGET(view->title));
	return header;
}


static void show_title(PlaceView *view) {
	CrimsonMessage *message = view->message;
	const char *words = message->text[0] ? message->text : TEXT_LOCATION;

	adw_window_title_set_title(view->title, message->is_live_place ? message->sender : words);
	adw_window_title_set_subtitle(view->title, message->is_live_place ? words : message->sender);
	gtk_link_button_set_uri(view->browser, message->place_link);
}


/* Someone who stopped sharing goes, unless the user opened their place */
static void show_live_place(PlaceView *view, CrimsonMessage *message) {
	GtkWidget *face = g_hash_table_lookup(view->faces, message->id);
	gboolean is_opened = g_str_equal(message->id, view->message->id);
	gboolean is_shown = message->place_link[0] && (is_opened || is_live(message));

	if (is_opened)
		g_set_object(&view->message, message);
	if (face)
		gtk_widget_set_visible(face, is_shown);
	if (!is_shown)
		return;
	if (!face) {
		face = create_place_face();
		gtk_widget_set_tooltip_text(face, message->sender);
		g_hash_table_insert(view->faces, g_strdup(message->id), face);
	}
	show_place_face(face, message);
	crimson_map_view_slide_marker(view->map, face, message->latitude, message->longitude);
}


static gboolean refresh_live_places(gpointer data);


static void show_live_places(PlaceView *view) {
	GListModel *messages = G_LIST_MODEL(view->session->messages);
	guint count = g_list_model_get_n_items(messages);
	gint64 now = g_get_real_time() / 1000, end = G_MAXINT64;

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index);
		if (!message->is_live_place)
			continue;
		show_live_place(view, message);
		if (message->live_until > now)
			end = MIN(end, message->live_until);
	}
	describe_live_place(view->message);
	show_title(view);
	g_clear_handle_id(&view->ending, g_source_remove);
	if (end < G_MAXINT64)
		view->ending = g_timeout_add((guint)MIN(end - now + 1, G_MAXUINT), refresh_live_places, view);
}


static gboolean refresh_live_places(gpointer data) {
	PlaceView *view = data;

	view->ending = 0;
	show_live_places(view);
	return G_SOURCE_REMOVE;
}


static void follow_messages(GListModel *messages, guint position, guint removed, guint added, AdwDialog *dialog) {
	if (added > 0)
		show_live_places(g_object_get_data(G_OBJECT(dialog), "place-view"));
}


void view_place(GtkWidget *parent, Session *session, MediaCache *media, CrimsonMessage *message) {
	const int WIDTH = 900, HEIGHT = 640;
	PlaceView *view = g_new(PlaceView, 1);
	GtkWidget *map = crimson_map_view_new(media), *frame = gtk_overlay_new(), *page = adw_toolbar_view_new();
	AdwDialog *dialog = adw_dialog_new();

	*view = (PlaceView){.map = CRIMSON_MAP_VIEW(map), .session = session, .message = g_object_ref(message),
		.faces = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL)};
	g_object_set_data_full(G_OBJECT(dialog), "place-view", view, free_view);
	crimson_map_view_let_move(view->map);
	crimson_map_view_show_place(view->map, message->latitude, message->longitude, CLOSE_UP);
	gtk_overlay_set_child(GTK_OVERLAY(frame), map);
	gtk_overlay_add_overlay(GTK_OVERLAY(frame), create_buttons(view));
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(page), create_header(view));
	if (message->is_live_place) {
		show_live_places(view);
		g_signal_connect_object(session->messages, "items-changed", G_CALLBACK(follow_messages), dialog, G_CONNECT_DEFAULT);
	} else {
		GtkWidget *marker = message->is_place_of_sender ? create_place_face() : create_place_pin();
		if (message->is_place_of_sender)
			show_place_face(marker, message);
		show_title(view);
		crimson_map_view_put_marker(view->map, marker, message->latitude, message->longitude);
	}
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(page), frame);
	adw_dialog_set_title(dialog, TEXT_LOCATION);
	adw_dialog_set_content_width(dialog, WIDTH);
	adw_dialog_set_content_height(dialog, HEIGHT);
	set_dialog_content(dialog, page);
	adw_dialog_set_focus(dialog, map);
	adw_dialog_present(dialog, parent);
}
