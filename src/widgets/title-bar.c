#include "widgets/title-bar.h"

#define TEXT_KEY "text"


GtkWidget *create_title_bar(void) {
	GtkWidget *bar = adw_header_bar_new();

	gtk_widget_add_css_class(bar, "title-bar");
	return bar;
}


void pack_title_button(GtkWidget *bar, GtkPackType side, GtkWidget *button) {
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	if (side == GTK_PACK_START)
		adw_header_bar_pack_start(ADW_HEADER_BAR(bar), button);
	else
		adw_header_bar_pack_end(ADW_HEADER_BAR(bar), button);
}


static int measure_width(GtkWidget *widget) {
	int natural;

	gtk_widget_measure(widget, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &natural, NULL, NULL);
	return natural;
}


/* How much further the text lies from the start of its row than from the end */
static int measure_lean(GtkWidget *text) {
	int lean = 0;

	for (GtkWidget *before = gtk_widget_get_prev_sibling(text); before; before = gtk_widget_get_prev_sibling(before))
		lean += measure_width(before);
	for (GtkWidget *after = gtk_widget_get_next_sibling(text); after; after = gtk_widget_get_next_sibling(after))
		lean -= measure_width(after);
	return lean;
}


/* The bar gives its title no more than the title wants, so it wants more than any bar has */
static void measure_title(GtkWidget *title, GtkOrientation orientation, int for_size, int *minimum, int *natural,
	int *minimum_baseline, int *natural_baseline) {
	const int WHOLE_BAR = 10000;

	gtk_widget_measure(gtk_widget_get_first_child(title), orientation, for_size, minimum, natural, minimum_baseline,
		natural_baseline);
	if (orientation == GTK_ORIENTATION_HORIZONTAL)
		*natural = WHOLE_BAR;
}


static void place_title(GtkWidget *title, int width, int height, int baseline) {
	GtkWidget *button = gtk_widget_get_first_child(title), *header = gtk_widget_get_ancestor(title, ADW_TYPE_HEADER_BAR);
	int lean = measure_lean(g_object_get_data(G_OBJECT(title), TEXT_KEY));
	int taken = MIN(measure_width(button), width);
	gboolean is_mirrored = gtk_widget_get_direction(title) == GTK_TEXT_DIR_RTL;
	graphene_point_t middle = GRAPHENE_POINT_INIT((float)width / 2, 0);

	if (header && !gtk_widget_compute_point(header, title,
		&GRAPHENE_POINT_INIT((float)gtk_widget_get_width(header) / 2, 0), &middle))
		g_warning("the title is not in its header bar");
	int start = (int)middle.x - (taken + (is_mirrored ? -lean : lean)) / 2;
	gtk_widget_size_allocate(button, &(GtkAllocation){CLAMP(start, 0, width - taken), 0, taken, height}, baseline);
}


void add_centred_title(GtkWidget *bar, GtkWidget *button, GtkWidget *text) {
	GtkWidget *title = adw_bin_new();

	g_object_set_data(G_OBJECT(title), TEXT_KEY, text);
	adw_bin_set_child(ADW_BIN(title), button);
	gtk_widget_set_layout_manager(title, gtk_custom_layout_new(NULL, measure_title, place_title));
	adw_header_bar_set_title_widget(ADW_HEADER_BAR(bar), title);
}
