#include <adwaita.h>

#include "conversation/upload-ring.h"
#include "lang/en.h"


typedef struct {
	GtkWidget *area;
	double progress;
	guint turning;
} UploadRing;


/* The arc turns while the file waits for its turn or a slow server, so the ring never seems stuck */
static double find_turn(GtkWidget *area) {
	const gint64 TURN_MICROSECONDS = 2000000;
	GdkFrameClock *clock = gtk_widget_get_frame_clock(area);

	if (!clock || !adw_get_enable_animations(area))
		return 0;
	return (double)(gdk_frame_clock_get_frame_time(clock) % TURN_MICROSECONDS) / TURN_MICROSECONDS;
}


static void draw_ring(GtkDrawingArea *area, cairo_t *context, int width, int height, gpointer data) {
	const double LINE_WIDTH = 3, FAINT = 0.3, SHORTEST_ARC = 0.06;
	const UploadRing *ring = data;
	double radius = (MIN(width, height) - LINE_WIDTH) / 2;
	double start = (find_turn(GTK_WIDGET(area)) - 0.25) * 2 * G_PI;
	double length = CLAMP(ring->progress, SHORTEST_ARC, 1) * 2 * G_PI;
	GdkRGBA color;

	gtk_widget_get_color(GTK_WIDGET(area), &color);
	cairo_set_line_width(context, LINE_WIDTH);
	cairo_set_line_cap(context, CAIRO_LINE_CAP_ROUND);
	cairo_set_source_rgba(context, color.red, color.green, color.blue, color.alpha * FAINT);
	cairo_arc(context, width / 2.0, height / 2.0, radius, 0, 2 * G_PI);
	cairo_stroke(context);
	gdk_cairo_set_source_rgba(context, &color);
	cairo_arc(context, width / 2.0, height / 2.0, radius, start, start + length);
	cairo_stroke(context);
}


static gboolean turn_ring(GtkWidget *area, GdkFrameClock *clock, gpointer data) {
	if (adw_get_enable_animations(area))
		gtk_widget_queue_draw(area);
	return G_SOURCE_CONTINUE;
}


/* A ring out of sight would keep the whole window drawing */
static void start_turning(GtkWidget *area, UploadRing *ring) {
	ring->turning = gtk_widget_add_tick_callback(area, turn_ring, NULL, NULL);
}


static void stop_turning(GtkWidget *area, UploadRing *ring) {
	gtk_widget_remove_tick_callback(area, ring->turning);
	ring->turning = 0;
}


GtkWidget *create_upload_ring(int size, GCallback clicked, gpointer data) {
	const int CROSS_SIZE = 16;
	GtkWidget *button = gtk_button_new();
	GtkWidget *area = gtk_drawing_area_new();
	GtkWidget *cross = gtk_image_new_from_icon_name("window-close-symbolic");
	GtkWidget *parts = gtk_overlay_new();
	UploadRing *ring = g_new0(UploadRing, 1);

	ring->area = area;
	g_object_set_data_full(G_OBJECT(button), "ring", ring, g_free);
	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), size);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), size);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw_ring, ring, NULL);
	g_signal_connect(area, "map", G_CALLBACK(start_turning), ring);
	g_signal_connect(area, "unmap", G_CALLBACK(stop_turning), ring);
	gtk_image_set_pixel_size(GTK_IMAGE(cross), CROSS_SIZE);
	gtk_overlay_set_child(GTK_OVERLAY(parts), area);
	gtk_overlay_add_overlay(GTK_OVERLAY(parts), cross);
	gtk_button_set_child(GTK_BUTTON(button), parts);
	/* The ring goes away with its message, and must not take the focus from the box the user types in */
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_set_tooltip_text(button, TEXT_CANCEL_SENDING);
	gtk_widget_add_css_class(button, "circular");
	gtk_widget_add_css_class(button, "upload-ring");
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	g_signal_connect(button, "clicked", clicked, data);
	return button;
}


void set_upload_progress(GtkWidget *button, double progress) {
	UploadRing *ring = g_object_get_data(G_OBJECT(button), "ring");

	ring->progress = progress;
	gtk_widget_queue_draw(ring->area);
}
