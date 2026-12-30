#include <string.h>

#include "widgets/marked-label.h"

/* No words that people see have such an alpha, and that of a background without a color shows nothing */
#define HIDDEN_ALPHA 1
#define PILL_ALPHA 1
#define LINE_ALPHA 2
#define NAME_ALPHA 3
/* How far a pill reaches past its words, in pixels */
#define PILL_PADDING 4

G_DECLARE_FINAL_TYPE(MarkedLabel, marked_label, CRIMSON, MARKED_LABEL, GtkBox)

struct _MarkedLabel {
	GtkBox parent_instance;
};

G_DEFINE_FINAL_TYPE(MarkedLabel, marked_label, GTK_TYPE_BOX)

typedef enum {
	MARK_NONE,
	MARK_COVER,
	MARK_PILL,
	MARK_LINE,
	MARK_NAME,
} MarkKind;

typedef struct {
	MarkKind kind;
	GdkRGBA color;
	graphene_rect_t area;
	/* Whether the marked words begin or end at that side, rather than go on in another line */
	gboolean is_left_end, is_right_end;
} Mark;


static MarkKind read_kind(const PangoAttribute *attribute) {
	int value;

	switch (attribute->klass->type) {
	case PANGO_ATTR_FOREGROUND_ALPHA:
		return ((const PangoAttrInt *)attribute)->value == HIDDEN_ALPHA ? MARK_COVER : MARK_NONE;
	case PANGO_ATTR_BACKGROUND_ALPHA:
		value = ((const PangoAttrInt *)attribute)->value;
		return value == PILL_ALPHA ? MARK_PILL : value == LINE_ALPHA ? MARK_LINE : value == NAME_ALPHA ? MARK_NAME : MARK_NONE;
	default:
		return MARK_NONE;
	}
}


static gboolean is_pill(MarkKind kind) {
	return kind == MARK_PILL || kind == MARK_NAME;
}


/* As high as its line, since words in another font have another height, with a gap to the marks over and under it. A pill
 * reaches past its words */
static graphene_rect_t find_area(GtkLabel *label, PangoLayoutIter *run, MarkKind kind) {
	const int GAP = 1, LINE_DROP = 2, LINE_HEIGHT = 1;
	int padding = is_pill(kind) ? PILL_PADDING : 0;
	PangoRectangle words, line;
	int x, y;

	gtk_label_get_layout_offsets(label, &x, &y);
	pango_layout_iter_get_run_extents(run, NULL, &words);
	pango_layout_iter_get_line_extents(run, NULL, &line);
	int left = PANGO_PIXELS(words.x) - padding, right = PANGO_PIXELS(words.x + words.width) + padding;
	int top = PANGO_PIXELS(line.y) + GAP, bottom = PANGO_PIXELS(line.y + line.height) - GAP;
	if (kind == MARK_LINE) {
		top = PANGO_PIXELS(pango_layout_iter_get_baseline(run)) + LINE_DROP;
		bottom = top + LINE_HEIGHT;
	}
	return GRAPHENE_RECT_INIT((float)(x + left), (float)(y + top), (float)(right - left), (float)(bottom - top));
}


/* A cover has the colour of the words around it, which shows on every bubble, a link its own, and what names the user that of
 * the frame */
static Mark read_mark(GtkLabel *label, PangoLayoutIter *run) {
	PangoLayoutRun *words = pango_layout_iter_get_run_readonly(run);
	const PangoAttribute *whole = NULL;
	Mark mark = {MARK_NONE};

	/* Each line ends in an empty one */
	for (GSList *item = words ? words->item->analysis.extra_attrs : NULL; item && mark.kind == MARK_NONE; item = item->next) {
		whole = item->data;
		mark.kind = read_kind(whole);
	}
	if (mark.kind == MARK_NONE)
		return mark;
	guint start = (guint)words->item->offset, end = start + (guint)words->item->length;
	gboolean is_leftward = words->item->analysis.level % 2;
	mark.is_left_end = is_leftward ? end >= whole->end_index : start <= whole->start_index;
	mark.is_right_end = is_leftward ? start <= whole->start_index : end >= whole->end_index;
	mark.area = find_area(label, run, mark.kind);
	gtk_widget_get_color(mark.kind == MARK_NAME ? gtk_widget_get_parent(GTK_WIDGET(label)) : GTK_WIDGET(label), &mark.color);
	for (GSList *item = words->item->analysis.extra_attrs; item && (mark.kind == MARK_PILL || mark.kind == MARK_LINE);
		item = item->next) {
		const PangoAttribute *attribute = item->data;
		if (attribute->klass->type == PANGO_ATTR_FOREGROUND) {
			const PangoColor *color = &((const PangoAttrColor *)attribute)->color;
			mark.color = (GdkRGBA){(float)color->red / G_MAXUINT16, (float)color->green / G_MAXUINT16,
				(float)color->blue / G_MAXUINT16, 1};
		}
	}
	return mark;
}


/* Two pills on a line with only a space between them share it */
static void part_pills(Mark *left, Mark *right) {
	const float GAP = 2;
	float overlap = left->area.origin.x + left->area.size.width + GAP - right->area.origin.x;

	if (!is_pill(left->kind) || !is_pill(right->kind) || left->area.origin.y != right->area.origin.y || overlap <= 0)
		return;
	left->area.size.width -= overlap / 2;
	right->area.size.width -= overlap / 2;
	right->area.origin.x += overlap / 2;
}


/* Round only where its words begin and end, so a mark over several lines looks like one */
static void draw_mark(GtkSnapshot *snapshot, const Mark *mark) {
	const float STRENGTHS[] = {[MARK_COVER] = 0.25f, [MARK_PILL] = 0.2f, [MARK_LINE] = 0.6f, [MARK_NAME] = 1};
	GdkRGBA color = mark->color;
	GskRoundedRect shape;

	if (mark->kind == MARK_NONE)
		return;
	color.alpha *= STRENGTHS[mark->kind];
	float radius = is_pill(mark->kind) ? mark->area.size.height / 2 : mark->kind == MARK_COVER ? 4 : 0;
	graphene_size_t left = GRAPHENE_SIZE_INIT(mark->is_left_end ? radius : 0, mark->is_left_end ? radius : 0);
	graphene_size_t right = GRAPHENE_SIZE_INIT(mark->is_right_end ? radius : 0, mark->is_right_end ? radius : 0);
	gsk_rounded_rect_init(&shape, &mark->area, &left, &right, &right, &left);
	gtk_snapshot_push_rounded_clip(snapshot, &shape);
	gtk_snapshot_append_color(snapshot, &color, &mark->area);
	gtk_snapshot_pop(snapshot);
}


/* Marked words beside each other, such as bold and plain ones, share one mark */
static void marked_label_snapshot(GtkWidget *frame, GtkSnapshot *snapshot) {
	GtkLabel *label = GTK_LABEL(gtk_widget_get_first_child(frame));
	PangoLayoutIter *runs = pango_layout_get_iter(gtk_label_get_layout(label));
	Mark mark = {MARK_NONE};
	gboolean goes_on = FALSE;

	do {
		Mark part = read_mark(label, runs);
		if (goes_on && part.kind == mark.kind) {
			graphene_rect_union(&mark.area, &part.area, &mark.area);
			mark.is_right_end = part.is_right_end;
			continue;
		}
		goes_on = part.kind != MARK_NONE;
		if (!goes_on)
			continue;
		part_pills(&mark, &part);
		draw_mark(snapshot, &mark);
		mark = part;
	} while (pango_layout_iter_next_run(runs));
	draw_mark(snapshot, &mark);
	pango_layout_iter_free(runs);
	GTK_WIDGET_CLASS(marked_label_parent_class)->snapshot(frame, snapshot);
}


static void marked_label_class_init(MarkedLabelClass *class) {
	GTK_WIDGET_CLASS(class)->snapshot = marked_label_snapshot;
}


static void marked_label_init(MarkedLabel *frame) {
	gtk_widget_set_layout_manager(GTK_WIDGET(frame), gtk_bin_layout_new());
}


GtkWidget *create_marked_label(GtkWidget *label) {
	GtkWidget *frame = g_object_new(marked_label_get_type(), NULL);

	gtk_box_append(GTK_BOX(frame), label);
	return frame;
}


static void add_room(PangoAttrList *attributes, const char *words, const char *start, const char *end) {
	PangoAttribute *room = pango_attr_letter_spacing_new(PILL_PADDING * PANGO_SCALE);

	room->start_index = (guint)(start - words);
	room->end_index = (guint)(end - words);
	pango_attr_list_insert(attributes, room);
}


gboolean add_pill_room(PangoAttrList *attributes, GtkLabel *label) {
	const char *words = gtk_label_get_text(label);
	PangoAttrList *marks = pango_layout_get_attributes(gtk_label_get_layout(label));
	GSList *all = marks ? pango_attr_list_get_attributes(marks) : NULL;
	gboolean has_pill = FALSE;

	for (GSList *item = all; item; item = item->next) {
		const PangoAttribute *mark = item->data;
		if (!is_pill(read_kind(mark)))
			continue;
		const char *start = words + mark->start_index, *end = words + mark->end_index;
		if (start > words)
			add_room(attributes, words, g_utf8_prev_char(start), start);
		if (*end)
			add_room(attributes, words, end, g_utf8_next_char(end));
		has_pill = TRUE;
	}
	g_slist_free_full(all, (GDestroyNotify)pango_attribute_destroy);
	return has_pill;
}


gboolean names_user(const char *markup) {
	return strstr(markup, "bgalpha=\"" G_STRINGIFY(NAME_ALPHA) "\"") != NULL;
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
