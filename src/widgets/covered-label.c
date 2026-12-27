#include <string.h>

#include "widgets/covered-label.h"

#define HIDDEN_ALPHA 1

G_DECLARE_FINAL_TYPE(CoveredLabel, covered_label, CRIMSON, COVERED_LABEL, GtkBox)

struct _CoveredLabel {
	GtkBox parent_instance;
};

G_DEFINE_FINAL_TYPE(CoveredLabel, covered_label, GTK_TYPE_BOX)


static gboolean is_hidden(const PangoLayoutRun *run) {
	for (GSList *item = run->item->analysis.extra_attrs; item; item = item->next) {
		PangoAttribute *attribute = item->data;
		if (attribute->klass->type == PANGO_ATTR_FOREGROUND_ALPHA && pango_attribute_as_int(attribute)->value == HIDDEN_ALPHA)
			return TRUE;
	}
	return FALSE;
}


/* As high as its line, since words in another font have another height, with a gap to the covers over and under it */
static graphene_rect_t find_cover(GtkLabel *label, PangoLayoutIter *run) {
	const int GAP = 1;
	PangoRectangle words, line;
	int x, y;

	gtk_label_get_layout_offsets(label, &x, &y);
	pango_layout_iter_get_run_extents(run, NULL, &words);
	pango_layout_iter_get_line_extents(run, NULL, &line);
	int left = PANGO_PIXELS(words.x), right = PANGO_PIXELS(words.x + words.width);
	int top = PANGO_PIXELS(line.y) + GAP, bottom = PANGO_PIXELS(line.y + line.height) - GAP;
	return GRAPHENE_RECT_INIT((float)(x + left), (float)(y + top), (float)(right - left), (float)(bottom - top));
}


/* In the colour of the words, which shows on every bubble */
static void draw_cover(GtkWidget *label, GtkSnapshot *snapshot, const graphene_rect_t *cover) {
	const float STRENGTH = 0.25f, ROUNDING = 4;
	GskRoundedRect shape;
	GdkRGBA color;

	gtk_widget_get_color(label, &color);
	color.alpha *= STRENGTH;
	gsk_rounded_rect_init_from_rect(&shape, cover, ROUNDING);
	gtk_snapshot_push_rounded_clip(snapshot, &shape);
	gtk_snapshot_append_color(snapshot, &color, cover);
	gtk_snapshot_pop(snapshot);
}


/* Hidden words beside each other, such as bold and plain ones, get one cover */
static void covered_label_snapshot(GtkWidget *frame, GtkSnapshot *snapshot) {
	GtkWidget *label = gtk_widget_get_first_child(frame);
	PangoLayoutIter *runs = pango_layout_get_iter(gtk_label_get_layout(GTK_LABEL(label)));
	graphene_rect_t cover = GRAPHENE_RECT_INIT(0, 0, 0, 0);

	do {
		/* Each line ends in an empty one */
		PangoLayoutRun *run = pango_layout_iter_get_run_readonly(runs);
		graphene_rect_t part = run && is_hidden(run) ? find_cover(GTK_LABEL(label), runs) : GRAPHENE_RECT_INIT(0, 0, 0, 0);
		if (part.size.width > 0 && cover.size.width > 0) {
			cover.size.width += part.size.width;
			continue;
		}
		if (cover.size.width > 0)
			draw_cover(label, snapshot, &cover);
		cover = part;
	} while (pango_layout_iter_next_run(runs));
	pango_layout_iter_free(runs);
	GTK_WIDGET_CLASS(covered_label_parent_class)->snapshot(frame, snapshot);
}


static void covered_label_class_init(CoveredLabelClass *class) {
	GTK_WIDGET_CLASS(class)->snapshot = covered_label_snapshot;
}


static void covered_label_init(CoveredLabel *frame) {
	gtk_widget_set_layout_manager(GTK_WIDGET(frame), gtk_bin_layout_new());
}


GtkWidget *create_covered_label(GtkWidget *label) {
	GtkWidget *frame = g_object_new(covered_label_get_type(), NULL);

	gtk_box_append(GTK_BOX(frame), label);
	return frame;
}


void name_covered_label(GtkLabel *label, const char *cover) {
	PangoAttrList *attributes = pango_layout_get_attributes(gtk_label_get_layout(label));
	const char *words = gtk_label_get_text(label);
	const int LENGTH = (int)strlen(words);
	g_autoptr(GString) name = g_string_new(NULL);
	gboolean follows_cover = FALSE;
	int start, end;

	if (!attributes)
		return;
	PangoAttrIterator *parts = pango_attr_list_get_iterator(attributes);
	do {
		PangoAttribute *alpha = pango_attr_iterator_get(parts, PANGO_ATTR_FOREGROUND_ALPHA);
		gboolean is_covered = alpha && pango_attribute_as_int(alpha)->value == HIDDEN_ALPHA;
		pango_attr_iterator_range(parts, &start, &end);
		start = MIN(start, LENGTH);
		if (!is_covered)
			g_string_append_len(name, words + start, MIN(end, LENGTH) - start);
		else if (!follows_cover)
			g_string_append(name, cover);
		follows_cover = is_covered;
	} while (pango_attr_iterator_next(parts));
	pango_attr_iterator_destroy(parts);
	gtk_accessible_update_property(GTK_ACCESSIBLE(label), GTK_ACCESSIBLE_PROPERTY_LABEL, name->str, -1);
}


void show_covered_line(GtkLabel *label, const char *line) {
	const char *MARK = "\u2063";
	PangoAttrList *attributes = pango_attr_list_new();
	const char *start, *end;

	for (const char *rest = line; (start = strstr(rest, MARK)) && (end = strstr(start + strlen(MARK), MARK));
		rest = end + strlen(MARK)) {
		PangoAttribute *hidden = pango_attr_foreground_alpha_new(HIDDEN_ALPHA);
		hidden->start_index = (guint)(start - line);
		hidden->end_index = (guint)(end - line);
		pango_attr_list_insert(attributes, hidden);
	}
	gtk_label_set_text(label, line);
	gtk_label_set_attributes(label, attributes);
	pango_attr_list_unref(attributes);
}
