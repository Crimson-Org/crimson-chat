#include "lang/en.h"
#include "media/wave.h"

typedef struct {
	GArray *loudness;
	double progress;
} Wave;


static void free_wave(gpointer data) {
	Wave *wave = data;

	g_array_unref(wave->loudness);
	g_free(wave);
}


/* The loudest moment of the stretch that one bar stands for */
static double find_loudest(GArray *loudness, int bar, int bars) {
	guint start = (guint)((gint64)bar * loudness->len / bars);
	guint end = MAX(start + 1, (guint)((gint64)(bar + 1) * loudness->len / bars));
	double loudest = 0;

	for (guint index = start; index < MIN(end, loudness->len); index++)
		loudest = MAX(loudest, g_array_index(loudness, double, index));
	return MIN(loudest, 1);
}


static void draw_wave(GtkDrawingArea *area, cairo_t *context, int width, int height, gpointer data) {
	const double BAR_WIDTH = 3, BAR_STEP = 5, FAINT = 0.35;
	Wave *wave = data;
	int bars = MAX(1, (int)((width + BAR_STEP - BAR_WIDTH) / BAR_STEP));
	GdkRGBA color;

	gtk_widget_get_color(GTK_WIDGET(area), &color);
	cairo_set_line_width(context, BAR_WIDTH);
	cairo_set_line_cap(context, CAIRO_LINE_CAP_ROUND);
	for (int bar = 0; bar < bars; bar++) {
		double length = find_loudest(wave->loudness, bar, bars) * (height - BAR_WIDTH);
		double x = bar * BAR_STEP + BAR_WIDTH / 2;
		gboolean is_played = bar < wave->progress * bars;
		cairo_set_source_rgba(context, color.red, color.green, color.blue, color.alpha * (is_played ? 1 : FAINT));
		cairo_move_to(context, x, (height - length) / 2);
		cairo_line_to(context, x, (height + length) / 2);
		cairo_stroke(context);
	}
}


GtkWidget *create_wave(void) {
	const int WAVE_WIDTH = 158, WAVE_HEIGHT = 28;
	GtkWidget *area = g_object_new(GTK_TYPE_DRAWING_AREA, "accessible-role", GTK_ACCESSIBLE_ROLE_SLIDER, NULL);
	Wave *wave = g_new0(Wave, 1);

	wave->loudness = g_array_new(FALSE, FALSE, sizeof(double));
	g_object_set_data(G_OBJECT(area), "wave", wave);
	gtk_widget_set_focusable(area, TRUE);
	gtk_widget_add_css_class(area, "sound-wave");
	gtk_accessible_update_property(GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_LABEL, TEXT_PLACE_IN_SOUND,
		GTK_ACCESSIBLE_PROPERTY_VALUE_MIN, 0.0, -1);
	gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), WAVE_WIDTH);
	gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), WAVE_HEIGHT);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw_wave, wave, free_wave);
	return area;
}


void set_wave_loudness(GtkWidget *area, const double *loudness, guint count) {
	Wave *wave = g_object_get_data(G_OBJECT(area), "wave");

	g_array_set_size(wave->loudness, 0);
	if (count > 0)
		g_array_append_vals(wave->loudness, loudness, count);
	gtk_widget_queue_draw(area);
}


void set_wave_progress(GtkWidget *area, double progress) {
	Wave *wave = g_object_get_data(G_OBJECT(area), "wave");

	if (wave->progress == progress)
		return;
	wave->progress = progress;
	gtk_widget_queue_draw(area);
}
