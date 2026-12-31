#include "conversation/labels.h"
#include "conversation/pictured-label.h"
#include "widgets/css-class.h"
#include "widgets/marked-label.h"

#define PICTURE_MARK "\uFFFC"

G_DECLARE_FINAL_TYPE(PicturedLayout, pictured_layout, CRIMSON, PICTURED_LAYOUT, GtkLayoutManager)

/* The label is the first child, and the pictures follow in the order of their marks */
struct _PicturedLayout {
	GtkLayoutManager parent_instance;
	/* The height of the font over and below its baseline when the label last got its room, in Pango units, or 0 before */
	int ascent, descent;
	/* The side of the room that each picture has, in pixels */
	int side;
	/* Where a picture narrower than its room lies in it, from 0 at the left to 1 at the right */
	double align;
};

G_DEFINE_FINAL_TYPE(PicturedLayout, pictured_layout, GTK_TYPE_LAYOUT_MANAGER)


/* Each mark takes the room of a square as high as a line, so a picture never pushes the lines apart */
static PangoAttrList *create_gaps(const char *words, int ascent, int side) {
	PangoAttrList *gaps = pango_attr_list_new();
	PangoRectangle room = {0, -ascent, side, side};

	for (const char *mark = words; (mark = strstr(mark, PICTURE_MARK)); mark += strlen(PICTURE_MARK)) {
		PangoAttribute *gap = pango_attr_shape_new(&room, &room);
		gap->start_index = (guint)(mark - words);
		gap->end_index = gap->start_index + (guint)strlen(PICTURE_MARK);
		pango_attr_list_insert(gaps, gap);
	}
	return gaps;
}


/* A picture larger than its own size would be blurred, so a small one leaves some of its room empty */
static void fit_picture(PicturedLayout *layout, GtkImage *picture) {
	const int MISSING_ICON = 48;
	GdkPaintable *paintable = gtk_image_get_storage_type(picture) == GTK_IMAGE_PAINTABLE ? gtk_image_get_paintable(picture)
		: NULL;
	int own = paintable
		? MAX(gdk_paintable_get_intrinsic_width(paintable), gdk_paintable_get_intrinsic_height(paintable))
		: MISSING_ICON;

	gtk_image_set_pixel_size(picture, own > 0 ? MIN(own, layout->side) : layout->side);
}


static void follow_picture(GtkImage *picture, GParamSpec *spec, PicturedLayout *layout) {
	fit_picture(layout, picture);
}


/* The font is only known once the label is in the window, and pictures change with it */
static void fit_words(PicturedLayout *layout, GtkWidget *label) {
	GtkWidget *picture = gtk_widget_get_next_sibling(label);

	if (!picture && layout->ascent > 0)
		return;
	PangoFontMetrics *metrics = pango_context_get_metrics(gtk_widget_get_pango_context(label), NULL, NULL);
	int ascent = pango_font_metrics_get_ascent(metrics), descent = pango_font_metrics_get_descent(metrics);
	pango_font_metrics_unref(metrics);
	if (ascent == layout->ascent && descent == layout->descent)
		return;
	layout->ascent = ascent;
	layout->descent = descent;
	layout->side = PANGO_PIXELS(ascent + descent);
	PangoAttrList *gaps = create_gaps(gtk_label_get_text(GTK_LABEL(label)), ascent, ascent + descent);
	if (add_pill_room(gaps, GTK_LABEL(label)) || picture)
		gtk_label_set_attributes(GTK_LABEL(label), gaps);
	pango_attr_list_unref(gaps);
	for (; picture; picture = gtk_widget_get_next_sibling(picture))
		fit_picture(layout, GTK_IMAGE(picture));
}


static GtkSizeRequestMode get_request_mode(GtkLayoutManager *manager, GtkWidget *frame) {
	return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}


static void measure(GtkLayoutManager *manager, GtkWidget *frame, GtkOrientation orientation, int for_size,
	int *minimum, int *natural, int *minimum_baseline, int *natural_baseline) {
	GtkWidget *label = gtk_widget_get_first_child(frame);

	fit_words(CRIMSON_PICTURED_LAYOUT(manager), label);
	gtk_widget_measure(label, orientation, for_size, minimum, natural, minimum_baseline, natural_baseline);
}


static void place_picture(PicturedLayout *layout, GtkWidget *picture, int x, int y) {
	GtkRequisition size;

	gtk_widget_get_preferred_size(picture, NULL, &size);
	x += (int)((layout->side - size.width) * layout->align);
	y += (layout->side - size.height) / 2;
	graphene_point_t place = GRAPHENE_POINT_INIT((float)x, (float)y);
	gtk_widget_allocate(picture, size.width, size.height, -1, gsk_transform_translate(NULL, &place));
}


static void allocate(GtkLayoutManager *manager, GtkWidget *frame, int width, int height, int baseline) {
	GtkWidget *label = gtk_widget_get_first_child(frame), *picture = gtk_widget_get_next_sibling(label);
	const char *words = gtk_label_get_text(GTK_LABEL(label));
	int left, top;

	gtk_widget_allocate(label, width, height, baseline, NULL);
	if (!picture)
		return;
	PangoLayout *text = gtk_label_get_layout(GTK_LABEL(label));
	gtk_label_get_layout_offsets(GTK_LABEL(label), &left, &top);
	for (const char *mark = words; picture && (mark = strstr(mark, PICTURE_MARK)); mark += strlen(PICTURE_MARK)) {
		PangoRectangle room;
		pango_layout_index_to_pos(text, (int)(mark - words), &room);
		pango_extents_to_pixels(NULL, &room);
		/* A gap in text from right to left has its width below zero */
		place_picture(CRIMSON_PICTURED_LAYOUT(manager), picture, left + MIN(room.x, room.x + room.width), top + room.y);
		picture = gtk_widget_get_next_sibling(picture);
	}
}


static void pictured_layout_class_init(PicturedLayoutClass *class) {
	GtkLayoutManagerClass *layout_class = GTK_LAYOUT_MANAGER_CLASS(class);

	layout_class->get_request_mode = get_request_mode;
	layout_class->measure = measure;
	layout_class->allocate = allocate;
}


static void pictured_layout_init(PicturedLayout *layout) {
	layout->align = 0.5;
}


GtkWidget *create_pictured_label(GtkWidget *label) {
	GtkWidget *frame = create_marked_label(label);

	gtk_widget_set_layout_manager(frame, g_object_new(pictured_layout_get_type(), NULL));
	return frame;
}


void align_pictures(GtkWidget *frame, double align) {
	CRIMSON_PICTURED_LAYOUT(gtk_widget_get_layout_manager(frame))->align = align;
	gtk_widget_queue_allocate(frame);
}


/* How narrow the label may get, in letters. GTK otherwise breaks the text at each letter to find that out, which takes most
 * of the time of a long text */
static int find_least_width(const char *words) {
	const int LEAST = 10, LONG = 4 * LEAST;

	for (const char *line = words; line; line = strchr(line, '\n')) {
		line += *line == '\n';
		if (g_utf8_strlen(line, (gssize)strcspn(line, "\n")) >= LONG)
			return LEAST;
	}
	return -1;
}


const char *find_picture_at(GtkWidget *widget, double x, double y) {
	GtkWidget *picked = gtk_widget_pick(widget, x, y, GTK_PICK_NON_TARGETABLE);

	return picked ? g_object_get_data(G_OBJECT(picked), "request") : NULL;
}


static void show_missing(GtkWidget *picture, gpointer data) {
	gtk_image_set_from_icon_name(GTK_IMAGE(picture), "image-missing-symbolic");
}


void show_pictured_markup(GtkWidget *frame, const char *markup, GVariant *pictures, MediaCache *media) {
	GtkWidget *label = gtk_widget_get_first_child(frame);
	PicturedLayout *layout = CRIMSON_PICTURED_LAYOUT(gtk_widget_get_layout_manager(frame));
	gsize count = pictures ? g_variant_n_children(pictures) : 0;

	for (GtkWidget *old; (old = gtk_widget_get_next_sibling(label));)
		gtk_box_remove(GTK_BOX(frame), old);
	layout->ascent = layout->descent = 0;
	/* A hyphen where a long word or link breaks would look like one that the sender wrote */
	g_autofree char *whole = g_strdup_printf("<span insert_hyphens=\"false\">%s</span>", markup);
	set_css_class(frame, "names-user", names_user(markup));
	gtk_label_set_attributes(GTK_LABEL(label), NULL);
	gtk_label_set_markup(GTK_LABEL(label), whole);
	gtk_label_set_wrap_mode(GTK_LABEL(label),
		has_endless_word(gtk_label_get_text(GTK_LABEL(label))) ? PANGO_WRAP_CHAR : PANGO_WRAP_WORD_CHAR);
	gtk_label_set_width_chars(GTK_LABEL(label), find_least_width(gtk_label_get_text(GTK_LABEL(label))));
	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(pictures, index);
		g_autoptr(GVariant) request = g_variant_get_variant(boxed);
		/* One that has to wait has no request */
		GtkWidget *picture = gtk_image_new_from_icon_name("image-x-generic-symbolic");
		/* A click goes to the words, so they can be selected across it */
		gtk_widget_set_can_target(picture, FALSE);
		follow_media_failure(picture, show_missing, NULL);
		if (g_variant_get_string(request, NULL)[0]) {
			show_cached_media(media, picture, g_variant_get_string(request, NULL));
			g_object_set_data_full(G_OBJECT(picture), "request", g_variant_dup_string(request, NULL), g_free);
		}
		g_signal_connect_object(picture, "notify::paintable", G_CALLBACK(follow_picture), layout, G_CONNECT_DEFAULT);
		gtk_box_append(GTK_BOX(frame), picture);
	}
}
