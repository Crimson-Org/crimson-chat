#include <adwaita.h>

#include "app/preferences.h"
#include "common/widgets/spacing.h"
#include "conversation/message-meta.h"
#include "conversation/seen-line.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "widgets/css-class.h"

#define FACE_SIZE 20
/* Each picture lies partly under the one before it */
#define FACE_STEP 17
/* Between the message and the pictures */
#define GAP_ABOVE 3

/* The picture of one person */
typedef struct {
	char *id;
	GtkWidget *avatar;
	/* It glides from this place in the view, or fades in when it was nowhere */
	graphene_point_t start;
	gboolean has_start;
} SeenFace;

struct _CrimsonSeenLine {
	GtkWidget parent_instance;
	Session *session;
	/* How many more people there are than pictures */
	GtkWidget *more;
	GPtrArray *faces;
	/* The view that the places of the pictures count in, which outlives its rows */
	GtkWidget *view;
	AdwAnimation *motion;
	/* From 0 as the pictures start to move to 1 when they are there */
	double progress;
	double start_height, height;
	gboolean is_last;
};

G_DEFINE_FINAL_TYPE(CrimsonSeenLine, crimson_seen_line, GTK_TYPE_WIDGET)


static void free_face(gpointer data) {
	SeenFace *face = data;

	gtk_widget_unparent(face->avatar);
	g_free(face->id);
	g_free(face);
}


static double get_height(CrimsonSeenLine *line) {
	return adw_lerp(line->start_height, line->height, line->progress);
}


static int measure_faces(CrimsonSeenLine *line) {
	return line->faces->len > 0 ? FACE_SIZE + ((int)line->faces->len - 1) * FACE_STEP : 0;
}


static void crimson_seen_line_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum,
	int *natural, int *minimum_baseline, int *natural_baseline) {
	CrimsonSeenLine *line = CRIMSON_SEEN_LINE(widget);
	int more = 0;

	/* GTK warns when a child is placed without being measured */
	for (guint index = 0; index < line->faces->len; index++)
		gtk_widget_measure(((SeenFace *)line->faces->pdata[index])->avatar, orientation, -1, NULL, NULL, NULL, NULL);
	if (gtk_widget_get_visible(line->more))
		gtk_widget_measure(line->more, orientation, -1, NULL, &more, NULL, NULL);
	*minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? (int)get_height(line)
		: measure_faces(line) + (more > 0 ? SPACING_TIGHT + more : 0);
}


static void place_child(GtkWidget *child, int width, double x, double y) {
	gtk_widget_allocate(child, width, FACE_SIZE, -1,
		gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT((float)x, (float)y)));
}


static void place_face(CrimsonSeenLine *line, SeenFace *face, double x, double y) {
	graphene_point_t end;
	double left = 1 - line->progress;

	if (left > 0 && face->has_start
		&& gtk_widget_compute_point(GTK_WIDGET(line), line->view, &GRAPHENE_POINT_INIT((float)x, (float)y), &end)) {
		x += (face->start.x - end.x) * left;
		y += (face->start.y - end.y) * left;
	}
	place_child(face->avatar, FACE_SIZE, x, y);
}


static void crimson_seen_line_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
	CrimsonSeenLine *line = CRIMSON_SEEN_LINE(widget);
	int faces = measure_faces(line);

	for (guint index = 0; index < line->faces->len; index++)
		place_face(line, line->faces->pdata[index], index * FACE_STEP, GAP_ABOVE);
	if (gtk_widget_get_visible(line->more))
		place_child(line->more, width - faces - SPACING_TIGHT, faces + SPACING_TIGHT, GAP_ABOVE);
}


static void crimson_seen_line_dispose(GObject *object) {
	CrimsonSeenLine *line = CRIMSON_SEEN_LINE(object);

	g_clear_object(&line->motion);
	g_clear_pointer(&line->faces, g_ptr_array_unref);
	g_clear_pointer(&line->more, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_seen_line_parent_class)->dispose(object);
}


static void crimson_seen_line_class_init(CrimsonSeenLineClass *class) {
	GTK_WIDGET_CLASS(class)->measure = crimson_seen_line_measure;
	GTK_WIDGET_CLASS(class)->size_allocate = crimson_seen_line_size_allocate;
	G_OBJECT_CLASS(class)->dispose = crimson_seen_line_dispose;
}


static void crimson_seen_line_init(CrimsonSeenLine *line) {
	line->faces = g_ptr_array_new_with_free_func(free_face);
	line->progress = 1;
}


static void follow_motion(double progress, gpointer data) {
	CrimsonSeenLine *line = data;

	line->progress = progress;
	for (guint index = 0; index < line->faces->len; index++) {
		SeenFace *face = line->faces->pdata[index];
		gtk_widget_set_opacity(face->avatar, face->has_start ? 1 : progress);
	}
	if (line->start_height != line->height)
		gtk_widget_queue_resize(GTK_WIDGET(line));
	else
		gtk_widget_queue_allocate(GTK_WIDGET(line));
}


GtkWidget *crimson_seen_line_new(Session *session) {
	const guint MOTION_MILLISECONDS = 250;
	CrimsonSeenLine *line = g_object_new(CRIMSON_TYPE_SEEN_LINE, NULL);
	GtkWidget *widget = GTK_WIDGET(line);

	line->session = session;
	line->more = gtk_label_new(NULL);
	gtk_widget_add_css_class(line->more, "numeric");
	gtk_widget_add_css_class(line->more, "wall-note");
	gtk_widget_set_parent(line->more, widget);
	gtk_widget_add_css_class(widget, "seen-line");
	gtk_widget_set_halign(widget, GTK_ALIGN_END);
	line->motion = adw_timed_animation_new(widget, 0, 1, MOTION_MILLISECONDS,
		adw_callback_animation_target_new(follow_motion, line, NULL));
	adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(line->motion), ADW_EASE_OUT_CUBIC);
	add_sent_card(widget, session);
	return widget;
}


void crimson_seen_line_note(CrimsonSeenLine *line, GtkWidget *view, GHashTable *places) {
	for (guint index = 0; index < line->faces->len; index++) {
		SeenFace *face = line->faces->pdata[index];
		graphene_point_t place;
		if (gtk_widget_get_mapped(face->avatar)
			&& gtk_widget_compute_point(face->avatar, view, &GRAPHENE_POINT_INIT(0, 0), &place))
			g_hash_table_insert(places, g_strdup(face->id), g_memdup2(&place, sizeof(place)));
	}
}


static gboolean is_face_of(gconstpointer face, gconstpointer id) {
	return g_str_equal(((const SeenFace *)face)->id, id);
}


/* A picture that stays is kept, so it never loads anew */
static SeenFace *take_face(GPtrArray *before, CrimsonRoom *person) {
	guint index;

	if (before && g_ptr_array_find_with_equal_func(before, person->id, is_face_of, &index))
		return g_ptr_array_steal_index(before, index);
	SeenFace *face = g_new0(SeenFace, 1);
	face->id = g_strdup(person->id);
	face->avatar = adw_avatar_new(FACE_SIZE, NULL, TRUE);
	return face;
}


static gboolean has_faces_of(CrimsonSeenLine *line, GPtrArray *people) {
	guint count = people ? people->len : 0;

	if (line->faces->len != count)
		return FALSE;
	for (guint index = 0; index < count; index++) {
		if (!is_face_of(line->faces->pdata[index], ((CrimsonRoom *)people->pdata[index])->id))
			return FALSE;
	}
	return TRUE;
}


static void show_faces(CrimsonSeenLine *line, GPtrArray *people, GHashTable *places) {
	g_autoptr(GPtrArray) before = g_steal_pointer(&line->faces);

	line->faces = g_ptr_array_new_with_free_func(free_face);
	for (guint index = 0; people && index < people->len; index++) {
		CrimsonRoom *person = people->pdata[index];
		SeenFace *face = take_face(before, person);
		const graphene_point_t *start = places ? g_hash_table_lookup(places, face->id) : NULL;
		face->has_start = start != NULL;
		if (start)
			face->start = *start;
		/* The last child lies over the others */
		gtk_widget_insert_after(face->avatar, GTK_WIDGET(line), line->more);
		g_ptr_array_add(line->faces, face);
	}
}


/* Their names and pictures may come later than they do */
static void show_people(CrimsonSeenLine *line, GPtrArray *people) {
	for (guint index = 0; index < line->faces->len; index++) {
		CrimsonRoom *person = people->pdata[index];
		show_avatar(ADW_AVATAR(((SeenFace *)line->faces->pdata[index])->avatar), person->id, person->name, person->avatar);
	}
}


static void show_count(CrimsonSeenLine *line, guint count) {
	guint more = count - line->faces->len;
	g_autofree char *text = g_strdup_printf("+%u", more);
	g_autofree char *spoken = g_strdup_printf(TEXT_SEEN_BY, count);

	gtk_label_set_text(GTK_LABEL(line->more), text);
	gtk_widget_set_visible(line->more, more > 0);
	gtk_accessible_update_property(GTK_ACCESSIBLE(line), GTK_ACCESSIBLE_PROPERTY_LABEL, count > 0 ? spoken : "", -1);
}


/* In the strip the line keeps its height, so the pointer finds it, and a margin takes that height back from the row */
static void follow_strip(CrimsonSeenLine *line) {
	set_css_class(GTK_WIDGET(line), "in-strip", line->is_last && line->height > 0);
}


void crimson_seen_line_set_last(CrimsonSeenLine *line, gboolean is_last) {
	if (line->is_last == is_last)
		return;
	line->is_last = is_last;
	follow_strip(line);
	/* A message that comes after this one slides in under the pictures, so they have their room at once */
	line->start_height = line->height;
	gtk_widget_queue_resize(GTK_WIDGET(line));
}


void crimson_seen_line_show(CrimsonSeenLine *line, CrimsonMessage *message, GtkWidget *view, GHashTable *places) {
	Session *session = line->session;
	gboolean is_used = get_preferences()->seen_sign == SEEN_PICTURES;
	SeenBy *seen = is_used ? g_hash_table_lookup(session->seen_rows, message->id) : NULL;
	/* The newest message has room before anyone reads it, so nothing moves when they do */
	gboolean has_room = seen || (is_used && g_strcmp0(message->id, session->newest_row) == 0);
	GPtrArray *people = seen ? seen->people : NULL;
	double start_height = get_height(line), height = has_room ? GAP_ABOVE + FACE_SIZE : 0;
	/* What moves already goes on, and stops only for a row that shows another message */
	gboolean stays = places && line->height == height && has_faces_of(line, people);

	show_sent_card(GTK_WIDGET(line), message);
	if (!stays)
		show_faces(line, people, places);
	show_people(line, people);
	show_count(line, seen ? seen->count : 0);
	if (stays)
		return;
	adw_animation_pause(line->motion);
	line->view = view;
	line->height = height;
	line->start_height = places && !line->is_last ? start_height : height;
	follow_strip(line);
	follow_motion(places ? 0 : 1, line);
	gtk_widget_queue_resize(GTK_WIDGET(line));
	if (places)
		adw_animation_play(line->motion);
}
