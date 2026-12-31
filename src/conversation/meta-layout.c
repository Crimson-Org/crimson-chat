#include "conversation/meta-layout.h"

G_DECLARE_FINAL_TYPE(MetaLayout, meta_layout, CRIMSON, META_LAYOUT, GtkLayoutManager)

#define KEPT_REACHES 4

struct _MetaLayout {
	GtkLayoutManager parent_instance;
	/* Belongs to the widget that is laid out, which also owns this layout */
	GtkLabel *last;
	gboolean is_over;
	/* What the label last measured, by width, since each measure shapes the whole text again. The label makes a new layout
	 * when its text changes, and its context counts each change of the font */
	PangoLayout *measured;
	guint font_serial;
	struct {
		int width, reach;
	} reaches[KEPT_REACHES];
	guint kept;
};

G_DEFINE_FINAL_TYPE(MetaLayout, meta_layout, GTK_TYPE_LAYOUT_MANAGER)


static int measure_natural(GtkWidget *widget, GtkOrientation orientation, int for_size) {
	int natural;

	gtk_widget_measure(widget, orientation, for_size, NULL, &natural, NULL, NULL);
	return natural;
}


/* How far the last line and the time beside it reach when the text wraps at this width, or -1 without wrapping. A line
 * written from right to left starts in the corner of the time, so it leaves no room there */
static int measure_text_reach(MetaLayout *layout, int width) {
	const int META_GAP = 8;
	g_autoptr(PangoLayout) text = pango_layout_copy(gtk_label_get_layout(layout->last));
	PangoRectangle extents;

	pango_layout_set_width(text, width < 0 ? -1 : width * PANGO_SCALE);
	PangoLayoutLine *line = pango_layout_get_line_readonly(text, pango_layout_get_line_count(text) - 1);
	pango_layout_line_get_pixel_extents(line, NULL, &extents);
	if (pango_layout_line_get_resolved_direction(line) == PANGO_DIRECTION_RTL && extents.width > 0)
		return G_MAXINT;
	return extents.width + META_GAP;
}


static void forget_old_reaches(MetaLayout *layout) {
	PangoLayout *text = gtk_label_get_layout(layout->last);
	guint font_serial = pango_context_get_serial(pango_layout_get_context(text));

	if (g_set_object(&layout->measured, text) || layout->font_serial != font_serial)
		layout->kept = 0;
	layout->font_serial = font_serial;
}


static int measure_last_line(MetaLayout *layout, GtkWidget *meta, int width) {
	int reach = -1;

	if (layout->is_over || !gtk_widget_should_layout(meta))
		return 0;
	forget_old_reaches(layout);
	for (guint index = 0; index < MIN(layout->kept, KEPT_REACHES); index++)
		if (layout->reaches[index].width == width)
			reach = layout->reaches[index].reach;
	if (reach < 0) {
		reach = measure_text_reach(layout, width);
		layout->reaches[layout->kept % KEPT_REACHES].width = width;
		layout->reaches[layout->kept++ % KEPT_REACHES].reach = reach;
	}
	return reach == G_MAXINT ? reach : reach + measure_natural(meta, GTK_ORIENTATION_HORIZONTAL, -1);
}


/* The height of the line that the time gets for itself, or 0 */
static int measure_meta_line(MetaLayout *layout, GtkWidget *meta, int width) {
	return measure_last_line(layout, meta, width) > width ? measure_natural(meta, GTK_ORIENTATION_VERTICAL, -1) : 0;
}


static GtkSizeRequestMode get_request_mode(GtkLayoutManager *manager, GtkWidget *widget) {
	return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}


static void measure(GtkLayoutManager *manager, GtkWidget *widget, GtkOrientation orientation, int for_size,
	int *minimum, int *natural, int *minimum_baseline, int *natural_baseline) {
	MetaLayout *layout = CRIMSON_META_LAYOUT(manager);
	GtkWidget *text = gtk_widget_get_first_child(widget), *meta = gtk_widget_get_last_child(widget);

	if (orientation == GTK_ORIENTATION_HORIZONTAL) {
		/* The label only has its gaps for pictures once the text is measured */
		gtk_widget_measure(text, orientation, -1, minimum, natural, NULL, NULL);
		int with_meta = measure_last_line(layout, meta, -1);
		*minimum = MAX(*minimum, measure_natural(meta, orientation, -1));
		*natural = MAX(*natural, with_meta == G_MAXINT ? *minimum : with_meta);
		return;
	}
	int width = for_size < 0 ? measure_natural(widget, GTK_ORIENTATION_HORIZONTAL, -1) : for_size;
	int text_height = measure_natural(text, orientation, width);
	/* The time can be higher than the line it shares */
	*minimum = *natural = MAX(text_height + measure_meta_line(layout, meta, width), measure_natural(meta, orientation, -1));
}


static void allocate(GtkLayoutManager *manager, GtkWidget *widget, int width, int height, int baseline) {
	GtkWidget *text = gtk_widget_get_first_child(widget), *meta = gtk_widget_get_last_child(widget);
	int meta_line = measure_meta_line(CRIMSON_META_LAYOUT(manager), meta, width);

	gtk_widget_allocate(text, width, height - meta_line, -1, NULL);
	gtk_widget_allocate(meta, width, height, -1, NULL);
}


static void finalize_meta_layout(GObject *object) {
	g_clear_object(&CRIMSON_META_LAYOUT(object)->measured);
	G_OBJECT_CLASS(meta_layout_parent_class)->finalize(object);
}


static void meta_layout_class_init(MetaLayoutClass *class) {
	GtkLayoutManagerClass *layout_class = GTK_LAYOUT_MANAGER_CLASS(class);

	layout_class->get_request_mode = get_request_mode;
	layout_class->measure = measure;
	layout_class->allocate = allocate;
	G_OBJECT_CLASS(class)->finalize = finalize_meta_layout;
}


static void meta_layout_init(MetaLayout *layout) {
}


GtkLayoutManager *create_meta_layout(GtkLabel *last) {
	MetaLayout *layout = g_object_new(meta_layout_get_type(), NULL);

	layout->last = last;
	return GTK_LAYOUT_MANAGER(layout);
}


void lay_meta_over(GtkWidget *widget, gboolean is_over) {
	MetaLayout *layout = CRIMSON_META_LAYOUT(gtk_widget_get_layout_manager(widget));

	if (layout->is_over == is_over)
		return;
	layout->is_over = is_over;
	gtk_layout_manager_layout_changed(GTK_LAYOUT_MANAGER(layout));
}
