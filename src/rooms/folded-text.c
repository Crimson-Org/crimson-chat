#include "lang/en.h"
#include "rooms/folded-text.h"

#define WIDTH_CHARS 44

struct _CrimsonFoldedText {
	GtkWidget parent_instance;
	/* The first lines and the whole text, of which one shows at a time. The gauge only tells how high the first lines
	 * may be */
	GtkWidget *start, *whole, *gauge, *toggle;
	gboolean is_open;
};

G_DEFINE_FINAL_TYPE(CrimsonFoldedText, crimson_folded_text, GTK_TYPE_WIDGET)


static int measure_height(GtkWidget *widget, int width) {
	int height;

	gtk_widget_measure(widget, GTK_ORIENTATION_VERTICAL, width, NULL, &height, NULL, NULL);
	return height;
}


static gboolean has_more(CrimsonFoldedText *text, int width) {
	return measure_height(text->whole, width) > measure_height(text->gauge, width);
}


static GtkSizeRequestMode crimson_folded_text_get_request_mode(GtkWidget *widget) {
	return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}


static void crimson_folded_text_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum,
	int *natural, int *minimum_baseline, int *natural_baseline) {
	CrimsonFoldedText *text = CRIMSON_FOLDED_TEXT(widget);

	if (orientation == GTK_ORIENTATION_HORIZONTAL) {
		int toggle_minimum, toggle_natural;
		gtk_widget_measure(text->whole, orientation, -1, minimum, natural, NULL, NULL);
		gtk_widget_measure(text->toggle, orientation, -1, &toggle_minimum, &toggle_natural, NULL, NULL);
		*minimum = MAX(*minimum, toggle_minimum);
		*natural = MAX(*natural, toggle_natural);
		return;
	}
	gboolean is_foldable = has_more(text, for_size);
	int toggle_height = is_foldable ? measure_height(text->toggle, for_size) : 0;
	*minimum = *natural = measure_height(is_foldable && !text->is_open ? text->start : text->whole, for_size) + toggle_height;
}


static void crimson_folded_text_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
	CrimsonFoldedText *text = CRIMSON_FOLDED_TEXT(widget);
	gboolean is_foldable = has_more(text, width);
	GtkWidget *shown = is_foldable && !text->is_open ? text->start : text->whole;
	int text_height = measure_height(shown, width);

	gtk_widget_set_child_visible(text->start, shown == text->start);
	gtk_widget_set_child_visible(text->whole, shown == text->whole);
	gtk_widget_set_child_visible(text->toggle, is_foldable);
	gtk_widget_allocate(shown, width, text_height, -1, NULL);
	if (is_foldable) {
		GtkAllocation place = {0, text_height, width, measure_height(text->toggle, width)};
		gtk_widget_size_allocate(text->toggle, &place, -1);
	}
}


static void crimson_folded_text_dispose(GObject *object) {
	CrimsonFoldedText *text = CRIMSON_FOLDED_TEXT(object);

	g_clear_pointer(&text->start, gtk_widget_unparent);
	g_clear_pointer(&text->whole, gtk_widget_unparent);
	g_clear_pointer(&text->gauge, gtk_widget_unparent);
	g_clear_pointer(&text->toggle, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_folded_text_parent_class)->dispose(object);
}


static void crimson_folded_text_class_init(CrimsonFoldedTextClass *class) {
	GTK_WIDGET_CLASS(class)->get_request_mode = crimson_folded_text_get_request_mode;
	GTK_WIDGET_CLASS(class)->measure = crimson_folded_text_measure;
	GTK_WIDGET_CLASS(class)->size_allocate = crimson_folded_text_size_allocate;
	G_OBJECT_CLASS(class)->dispose = crimson_folded_text_dispose;
}


static void set_open(CrimsonFoldedText *text, gboolean is_open) {
	text->is_open = is_open;
	gtk_button_set_label(GTK_BUTTON(text->toggle), is_open ? TEXT_SHOW_LESS : TEXT_SHOW_WHOLE_TEXT);
	gtk_widget_queue_resize(GTK_WIDGET(text));
}


static void click_toggle(CrimsonFoldedText *text) {
	set_open(text, !text->is_open);
}


static gboolean follow_link(GtkLabel *label, const char *address, gpointer data) {
	gtk_widget_activate_action(GTK_WIDGET(label), "win.open-link", "s", address);
	return GDK_EVENT_STOP;
}


static GtkWidget *add_label(CrimsonFoldedText *text) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
	gtk_label_set_max_width_chars(GTK_LABEL(label), WIDTH_CHARS);
	g_signal_connect(label, "activate-link", G_CALLBACK(follow_link), NULL);
	gtk_widget_set_parent(label, GTK_WIDGET(text));
	return label;
}


static void crimson_folded_text_init(CrimsonFoldedText *text) {
	text->start = add_label(text);
	text->whole = add_label(text);
	text->gauge = add_label(text);
	gtk_widget_set_child_visible(text->gauge, FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(text->start), PANGO_ELLIPSIZE_END);
	text->toggle = gtk_button_new();
	gtk_widget_add_css_class(text->toggle, "flat");
	gtk_widget_add_css_class(text->toggle, "chat-section-more");
	gtk_widget_set_halign(text->toggle, GTK_ALIGN_CENTER);
	g_signal_connect_swapped(text->toggle, "clicked", G_CALLBACK(click_toggle), text);
	gtk_widget_set_parent(text->toggle, GTK_WIDGET(text));
	set_open(text, FALSE);
}


GtkWidget *crimson_folded_text_new(void) {
	return g_object_new(CRIMSON_TYPE_FOLDED_TEXT, NULL);
}


void crimson_folded_text_set_markup(CrimsonFoldedText *text, const char *markup) {
	if (g_str_equal(gtk_label_get_label(GTK_LABEL(text->whole)), markup))
		return;
	/* A label limits the lines of each paragraph apart, so the first lines are one paragraph */
	g_autofree char *paragraph = g_strdelimit(g_strdup(markup), "\n", ' ');
	gtk_label_set_markup(GTK_LABEL(text->start), paragraph);
	gtk_label_set_markup(GTK_LABEL(text->whole), markup);
	set_open(text, FALSE);
}


void crimson_folded_text_set_lines(CrimsonFoldedText *text, int lines) {
	g_autofree char *breaks = g_strnfill((gsize)lines - 1, '\n');

	gtk_label_set_lines(GTK_LABEL(text->start), lines);
	gtk_label_set_text(GTK_LABEL(text->gauge), breaks);
}
