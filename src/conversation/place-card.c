#include <adwaita.h>

#include "conversation/place-card.h"
#include "conversation/place-view.h"
#include "lang/en.h"
#include "widgets/questions.h"

static const double STREETS = 15;

struct PlaceCard {
	/* The map as a button, with the badge of a live place over it, and what stops the user's own */
	GtkWidget *frame, *button, *badge, *stop;
	/* The map of a place that stands still, or NULL before the first one, since few rows ever show one */
	GtkWidget *map, *pin, *face;
	Session *session;
	MediaCache *media;
	GHashTable *live_maps;
	CrimsonMessage *message;
	/* Runs once the shown live place ends */
	void (*ended)(gpointer data);
	gpointer data;
	guint ending;
};


static void click_card(GtkButton *button, PlaceCard *card) {
	view_place(card->button, card->session, card->media, card->message);
}


/* The chat may be another by the time the user answers */
typedef struct {
	Session *session;
	char *room_id;
} Sharing;


static void stop_shared(const char *text, gpointer data) {
	Sharing *sharing = data;

	stop_sharing(sharing->session, sharing->room_id);
}


static void free_sharing(gpointer data) {
	Sharing *sharing = data;

	g_free(sharing->room_id);
	g_free(sharing);
}


static void click_stop(GtkButton *button, PlaceCard *card) {
	Sharing *sharing = g_new(Sharing, 1);

	*sharing = (Sharing){card->session, g_strdup(card->session->open_room_id)};
	const Question question = {.title = TEXT_STOP_SHARING_TITLE, .description = TEXT_STOP_SHARING_DESCRIPTION,
		.accept = TEXT_STOP};
	ask_question(GTK_WIDGET(button), &question, stop_shared, sharing, free_sharing);
}


static void free_card(gpointer data) {
	PlaceCard *card = data;

	g_clear_handle_id(&card->ending, g_source_remove);
	g_clear_object(&card->map);
	g_clear_object(&card->message);
	g_free(card);
}


PlaceCard *create_place_card(Session *session, MediaCache *media, GHashTable *live_maps, void (*ended)(gpointer data),
	gpointer data) {
	PlaceCard *card = g_new0(PlaceCard, 1);

	card->session = session;
	card->media = media;
	card->live_maps = live_maps;
	card->ended = ended;
	card->data = data;
	card->button = gtk_button_new();
	gtk_widget_set_focus_on_click(card->button, FALSE);
	gtk_widget_add_css_class(card->button, "message-picture-button");
	g_signal_connect(card->button, "clicked", G_CALLBACK(click_card), card);
	card->badge = gtk_label_new(TEXT_LIVE);
	gtk_widget_set_halign(card->badge, GTK_ALIGN_START);
	gtk_widget_set_valign(card->badge, GTK_ALIGN_START);
	gtk_widget_set_can_target(card->badge, FALSE);
	gtk_widget_add_css_class(card->badge, "live-badge");
	card->stop = gtk_button_new_with_label(TEXT_STOP);
	gtk_widget_set_halign(card->stop, GTK_ALIGN_END);
	gtk_widget_set_valign(card->stop, GTK_ALIGN_START);
	gtk_widget_set_focus_on_click(card->stop, FALSE);
	gtk_widget_add_css_class(card->stop, "osd");
	gtk_widget_add_css_class(card->stop, "stop-sharing");
	g_signal_connect(card->stop, "clicked", G_CALLBACK(click_stop), card);
	card->frame = gtk_overlay_new();
	gtk_widget_set_halign(card->frame, GTK_ALIGN_CENTER);
	gtk_overlay_set_child(GTK_OVERLAY(card->frame), card->button);
	gtk_overlay_add_overlay(GTK_OVERLAY(card->frame), card->badge);
	gtk_overlay_add_overlay(GTK_OVERLAY(card->frame), card->stop);
	g_object_set_data_full(G_OBJECT(card->frame), "place-card", card, free_card);
	return card;
}


GtkWidget *get_place_widget(PlaceCard *card) {
	return card->frame;
}


static GtkWidget *create_map(PlaceCard *card) {
	/* As wide as fits a bubble in the narrowest window */
	const int WIDTH = 284, HEIGHT = 160;
	GtkWidget *map = crimson_map_view_new(card->media);

	gtk_widget_set_size_request(map, WIDTH, HEIGHT);
	gtk_widget_set_can_target(map, FALSE);
	gtk_widget_add_css_class(map, "message-picture");
	return g_object_ref_sink(map);
}


static gboolean end_place(gpointer data) {
	PlaceCard *card = data;

	card->ending = 0;
	card->ended(card->data);
	return G_SOURCE_REMOVE;
}


static GtkWidget *show_still_place(PlaceCard *card) {
	CrimsonMessage *message = card->message;

	if (!card->map) {
		card->map = create_map(card);
		card->pin = create_place_pin();
		card->face = create_place_face();
	}
	gtk_widget_set_visible(card->pin, !message->is_place_of_sender);
	gtk_widget_set_visible(card->face, message->is_place_of_sender);
	show_place_face(card->face, message);
	crimson_map_view_show_place(CRIMSON_MAP_VIEW(card->map), message->latitude, message->longitude, STREETS);
	crimson_map_view_put_marker(CRIMSON_MAP_VIEW(card->map), card->pin, message->latitude, message->longitude);
	crimson_map_view_put_marker(CRIMSON_MAP_VIEW(card->map), card->face, message->latitude, message->longitude);
	return card->map;
}


/* The map stays with the sender, and shows the whole world until they send their first place */
static GtkWidget *show_live_place(PlaceCard *card) {
	const double WORLD = 0;
	CrimsonMessage *message = card->message;
	GtkWidget *map = g_hash_table_lookup(card->live_maps, message->id), *face;

	if (!map) {
		map = create_map(card);
		g_hash_table_insert(card->live_maps, g_strdup(message->id), map);
		crimson_map_view_show_place(CRIMSON_MAP_VIEW(map), 0, 0, WORLD);
	}
	if (!message->place_link[0])
		return map;
	face = g_object_get_data(G_OBJECT(map), "face");
	if (!face) {
		face = create_place_face();
		g_object_set_data(G_OBJECT(map), "face", face);
		crimson_map_view_show_place(CRIMSON_MAP_VIEW(map), message->latitude, message->longitude, STREETS);
		crimson_map_view_follow_marker(CRIMSON_MAP_VIEW(map), face);
	}
	show_place_face(face, message);
	crimson_map_view_slide_marker(CRIMSON_MAP_VIEW(map), face, message->latitude, message->longitude);
	return map;
}


/* The map of a live place may still be in the row that showed it last */
static void take_map(PlaceCard *card, GtkWidget *map) {
	GtkWidget *last = gtk_widget_get_parent(map);

	if (last == card->button)
		return;
	if (last)
		gtk_button_set_child(GTK_BUTTON(last), NULL);
	gtk_button_set_child(GTK_BUTTON(card->button), map);
}


void show_place_card(PlaceCard *card, CrimsonMessage *message) {
	gboolean is_shown = message->place_link[0] || message->is_live_place;

	g_clear_handle_id(&card->ending, g_source_remove);
	gtk_widget_set_visible(card->frame, is_shown);
	gtk_widget_set_visible(card->badge, is_live(message));
	gtk_widget_set_visible(card->stop, is_live(message) && message->is_own);
	g_set_object(&card->message, message);
	if (!is_shown)
		return;
	gtk_widget_set_can_target(card->button, message->place_link[0]);
	gtk_accessible_update_property(GTK_ACCESSIBLE(card->button), GTK_ACCESSIBLE_PROPERTY_LABEL,
		message->text[0] ? message->text : TEXT_LOCATION, -1);
	take_map(card, message->is_live_place ? show_live_place(card) : show_still_place(card));
	if (is_live(message))
		card->ending = g_timeout_add((guint)MIN(message->live_until - g_get_real_time() / 1000 + 1, G_MAXUINT), end_place, card);
}
