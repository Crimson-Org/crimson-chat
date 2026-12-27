#include <adwaita.h>

#include "conversation/place-picker.h"
#include "conversation/place-view.h"
#include "lang/en.h"
#include "widgets/dialog-toasts.h"

typedef struct {
	Session *session;
	/* The chat and thread that the place is for, since another may open meanwhile */
	char *room_id, *thread_id;
	void (*sent)(gpointer data);
	gpointer data;
	AdwDialog *dialog;
	CrimsonMapView *map;
	/* The pin is NULL until the user picks a place */
	GtkWidget *send, *pin;
	double latitude, longitude;
} PlacePicker;


static void free_picker(gpointer data) {
	PlacePicker *picker = data;

	g_free(picker->room_id);
	g_free(picker->thread_id);
	g_free(picker);
}


/* Reads degrees, minutes and maybe seconds without anything between them, such as +5920 or -0740023 */
static double read_angle(const char *text, char **end, int degree_digits) {
	gint64 number = ABS(g_ascii_strtoll(text, end, 10));
	gboolean has_seconds = *end - text > 1 + degree_digits + 2;
	gint64 seconds = has_seconds ? number : number * 100;
	double degrees = (double)(seconds / 10000) + (double)(seconds / 100 % 100) / 60 + (double)(seconds % 100) / 3600;

	return text[0] == '-' ? -degrees : degrees;
}


/* The city that the time zone is named after tells the country, without asking anyone where the user is */
static gboolean find_time_zone(double *latitude, double *longitude) {
	const char *const PLACES = "/usr/share/zoneinfo/zone.tab";
	const int LATITUDE_DIGITS = 2, LONGITUDE_DIGITS = 3;
	enum {COUNTRY, PLACE, NAME, FEWEST_COLUMNS};
	g_autoptr(GTimeZone) zone = g_time_zone_new_local();
	g_autofree char *text = NULL;

	if (!g_file_get_contents(PLACES, &text, NULL, NULL))
		return FALSE;
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	for (char **line = lines; *line; line++) {
		g_auto(GStrv) columns = g_strsplit(*line, "\t", -1);
		if (**line == '#' || g_strv_length(columns) < FEWEST_COLUMNS
			|| !g_str_equal(columns[NAME], g_time_zone_get_identifier(zone)))
			continue;
		char *rest;
		*latitude = read_angle(columns[PLACE], &rest, LATITUDE_DIGITS);
		*longitude = read_angle(rest, &rest, LONGITUDE_DIGITS);
		return TRUE;
	}
	return FALSE;
}


static void show_start(CrimsonMapView *map) {
	const double COUNTRY = 5, WORLD = 0;
	double latitude = 0, longitude = 0;
	gboolean is_known = find_time_zone(&latitude, &longitude);

	crimson_map_view_show_place(map, latitude, longitude, is_known ? COUNTRY : WORLD);
}


static void put_pin(double latitude, double longitude, gpointer data) {
	PlacePicker *picker = data;

	if (!picker->pin) {
		picker->pin = create_place_pin();
		gtk_widget_set_sensitive(picker->send, TRUE);
	}
	picker->latitude = latitude;
	picker->longitude = longitude;
	crimson_map_view_slide_marker(picker->map, picker->pin, latitude, longitude);
}


static void click_send(GtkButton *button, PlacePicker *picker) {
	send_place(picker->session, &(NewPlace){picker->room_id, picker->thread_id, picker->latitude, picker->longitude});
	if (is_chat_open(picker->session, picker->room_id, picker->thread_id))
		picker->sent(picker->data);
	adw_dialog_close(picker->dialog);
}


static GtkWidget *create_header(PlacePicker *picker) {
	GtkWidget *header = adw_header_bar_new();

	picker->send = gtk_button_new_with_label(TEXT_SEND);
	gtk_widget_add_css_class(picker->send, "suggested-action");
	gtk_widget_set_sensitive(picker->send, FALSE);
	g_signal_connect(picker->send, "clicked", G_CALLBACK(click_send), picker);
	adw_header_bar_pack_start(ADW_HEADER_BAR(header), picker->send);
	return header;
}


void open_place_picker(GtkWidget *parent, Session *session, MediaCache *media, void (*sent)(gpointer data), gpointer data) {
	const int WIDTH = 900, HEIGHT = 640;
	PlacePicker *picker = g_new0(PlacePicker, 1);
	GtkWidget *map = crimson_map_view_new(media), *frame = gtk_overlay_new(), *page = adw_toolbar_view_new();

	picker->session = session;
	picker->sent = sent;
	picker->data = data;
	picker->room_id = g_strdup(session->open_room_id);
	picker->thread_id = g_strdup(session->open_thread_id);
	picker->map = CRIMSON_MAP_VIEW(map);
	picker->dialog = adw_dialog_new();
	crimson_map_view_let_move(picker->map);
	crimson_map_view_let_pick(picker->map, put_pin, picker);
	show_start(picker->map);
	gtk_overlay_set_child(GTK_OVERLAY(frame), map);
	gtk_overlay_add_overlay(GTK_OVERLAY(frame), create_zoom_buttons(picker->map));
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(page), create_header(picker));
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(page), frame);
	adw_dialog_set_title(picker->dialog, TEXT_LOCATION);
	adw_dialog_set_content_width(picker->dialog, WIDTH);
	adw_dialog_set_content_height(picker->dialog, HEIGHT);
	set_dialog_content(picker->dialog, page);
	adw_dialog_set_focus(picker->dialog, map);
	g_object_set_data_full(G_OBJECT(picker->dialog), "place-picker", picker, free_picker);
	adw_dialog_present(picker->dialog, parent);
}
