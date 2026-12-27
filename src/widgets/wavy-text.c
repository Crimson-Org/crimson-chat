#include <adwaita.h>

#include "widgets/wavy-text.h"

struct _CrimsonWavyText {
	GtkTextView parent;
	WaveFinder find;
	gpointer data;
};

G_DEFINE_FINAL_TYPE(CrimsonWavyText, crimson_wavy_text, GTK_TYPE_TEXT_VIEW)


/* The red of errors in libadwaita, light or dark enough to show on its own */
static GdkRGBA get_wave_color(void) {
	const GdkRGBA ERROR_RED = {0.878f, 0.106f, 0.141f, 1};
	GdkRGBA color;

	adw_rgba_to_standalone(&ERROR_RED, adw_style_manager_get_dark(adw_style_manager_get_default()), &color);
	return color;
}


/* Only whole bends, so the wave starts and ends with the text */
static void add_wave(GskPathBuilder *waves, float start, float end, float height) {
	const float BEND_WIDTH = 3, BEND_HEIGHT = 1.8f;
	int bends = MAX(1, (int)roundf((end - start) / BEND_WIDTH));
	float width = (end - start) / (float)bends;

	gsk_path_builder_move_to(waves, start, height);
	for (int bend = 0; bend < bends; bend++)
		gsk_path_builder_rel_quad_to(waves, width / 2, bend % 2 ? BEND_HEIGHT : -BEND_HEIGHT, width, 0);
}


/* The distance from the bottom of a line of text up to the middle of the wave */
static float measure_wave_place(GtkTextView *view) {
	const float BELOW_LETTERS = 2.5f;
	g_autoptr(PangoFontMetrics) metrics = pango_context_get_metrics(gtk_widget_get_pango_context(GTK_WIDGET(view)), NULL,
		NULL);

	return (float)pango_font_metrics_get_descent(metrics) / PANGO_SCALE - BELOW_LETTERS;
}


/* A text that wraps gets a wave on each line */
static void add_waves(GtkTextView *view, GskPathBuilder *waves, GtkTextIter place, const GtkTextIter *end) {
	float rise = measure_wave_place(view);
	int left = 0, right = 0, bottom = 0;

	for (; gtk_text_iter_compare(&place, end) < 0; gtk_text_iter_forward_char(&place)) {
		GdkRectangle letter;
		gtk_text_view_get_iter_location(view, &place, &letter);
		/* A letter written from right to left has its width below zero */
		int letter_left = MIN(letter.x, letter.x + letter.width), letter_right = MAX(letter.x, letter.x + letter.width);
		if (letter.y + letter.height != bottom) {
			if (right > left)
				add_wave(waves, (float)left, (float)right, (float)bottom - rise);
			left = letter_left;
			right = letter_right;
			bottom = letter.y + letter.height;
		}
		left = MIN(left, letter_left);
		right = MAX(right, letter_right);
	}
	if (right > left)
		add_wave(waves, (float)left, (float)right, (float)bottom - rise);
}


/* A line may be written from either side, so its start is not always at the left */
void get_shown_text(CrimsonWavyText *text, GtkTextIter *start, GtkTextIter *end) {
	GtkTextView *view = GTK_TEXT_VIEW(text);
	GdkRectangle visible;

	gtk_text_view_get_visible_rect(view, &visible);
	gtk_text_view_get_iter_at_location(view, start, visible.x, visible.y);
	gtk_text_view_get_iter_at_location(view, end, visible.x, visible.y + visible.height);
	gtk_text_view_backward_display_line_start(view, start);
	gtk_text_view_forward_display_line_end(view, end);
	for (GtkTextIter before = *start; gtk_text_iter_backward_char(&before) && !g_unichar_isspace(gtk_text_iter_get_char(&before));)
		*start = before;
	while (!gtk_text_iter_is_end(end) && !g_unichar_isspace(gtk_text_iter_get_char(end)))
		gtk_text_iter_forward_char(end);
}


static GskPath *create_shown_waves(CrimsonWavyText *text) {
	GskPathBuilder *waves = gsk_path_builder_new();
	GtkTextIter start, end, limit;

	get_shown_text(text, &start, &limit);
	for (; text->find && text->find(&start, &end, &limit, text->data); start = end)
		add_waves(GTK_TEXT_VIEW(text), waves, start, &end);
	return gsk_path_builder_free_to_path(waves);
}


static void crimson_wavy_text_snapshot_layer(GtkTextView *view, GtkTextViewLayer layer, GtkSnapshot *snapshot) {
	const float THICKNESS = 1.3f;

	if (layer != GTK_TEXT_VIEW_LAYER_ABOVE_TEXT)
		return;
	g_autoptr(GskPath) waves = create_shown_waves(CRIMSON_WAVY_TEXT(view));
	if (gsk_path_is_empty(waves))
		return;
	g_autoptr(GskStroke) stroke = gsk_stroke_new(THICKNESS);
	GdkRGBA color = get_wave_color();
	gtk_snapshot_append_stroke(snapshot, waves, stroke, &color);
}


static void crimson_wavy_text_class_init(CrimsonWavyTextClass *class) {
	GTK_TEXT_VIEW_CLASS(class)->snapshot_layer = crimson_wavy_text_snapshot_layer;
}


static void crimson_wavy_text_init(CrimsonWavyText *text) {
}


GtkWidget *create_wavy_text(void) {
	return g_object_new(CRIMSON_TYPE_WAVY_TEXT, NULL);
}


void set_wave_finder(CrimsonWavyText *text, WaveFinder find, gpointer data) {
	text->find = find;
	text->data = data;
}
