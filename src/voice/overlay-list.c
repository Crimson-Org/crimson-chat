#include "app/preferences.h"
#include "media/avatars.h"
#include "voice/call.h"
#include "voice/overlay-list.h"
#include "widgets/css-class.h"

/* Every size in the style follows the size of the letters */
#define LETTER_SIZE 15
#define PICTURE_SIZE 32
/* How large the list is in the settings next to the one on the screen */
#define SAMPLE_PERCENT 90
/* How long a person fades out, in the style as well */
#define FADE (200 * G_TIME_SPAN_MILLISECOND)

typedef struct {
	char *user;
	GtkWidget *row, *avatar, *pill, *name, *muted;
	/* When they started to talk after they had been quiet, and when they talked last, or 0 */
	gint64 started, heard;
	/* A short pause is recent */
	gboolean is_talking, is_recent, is_own;
	/* Their place among those in the voice chat, and whether they are still in it */
	guint place;
	gboolean is_here, is_shown;
} Line;

typedef struct {
	GtkWidget *box;
	gboolean is_sample;
	void (*changed)(GtkWidget *list, gpointer data);
	gpointer data;
	GPtrArray *talkers;
	/* Of Line, by user ID */
	GHashTable *lines;
	/* When somebody has been quiet for long enough */
	guint timer;
} OverlayList;

static GPtrArray *lists;

static void refresh(OverlayList *list);


static const OverlayLook *get_look(void) {
	return &get_preferences()->overlay;
}


static GtkAlign get_side(int side) {
	const GtkAlign SIDES[OVERLAY_SIDES] = {GTK_ALIGN_START, GTK_ALIGN_CENTER, GTK_ALIGN_END};

	return SIDES[side];
}


GtkAlign get_overlay_column(void) {
	return get_side(get_look()->place % OVERLAY_SIDES);
}


GtkAlign get_overlay_line(void) {
	return get_side(get_look()->place / OVERLAY_SIDES);
}


int get_overlay_distance(void) {
	const int MOST = 200;

	return get_look()->distance * MOST / 100;
}


/* A size of the style in the size that the user picked */
static int scale_size(int size, gboolean is_sample) {
	return size * get_look()->size * (is_sample ? SAMPLE_PERCENT : 100) / (100 * 100);
}


static void free_line(gpointer data) {
	Line *line = data;

	g_free(line->user);
	g_free(line);
}


static Line *create_line(OverlayList *list, const char *user) {
	Line *line = g_new0(Line, 1);

	line->user = g_strdup(user);
	line->row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	line->avatar = adw_avatar_new(PICTURE_SIZE, NULL, TRUE);
	line->pill = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	line->name = gtk_label_new(NULL);
	line->muted = gtk_image_new_from_icon_name("crimson-muted-symbolic");
	gtk_label_set_ellipsize(GTK_LABEL(line->name), PANGO_ELLIPSIZE_END);
	gtk_label_set_max_width_chars(GTK_LABEL(line->name), 20);
	gtk_widget_set_valign(line->pill, GTK_ALIGN_CENTER);
	gtk_widget_set_halign(line->avatar, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(line->row, "person");
	gtk_widget_add_css_class(line->avatar, "picture");
	gtk_widget_add_css_class(line->pill, "name");
	gtk_box_append(GTK_BOX(line->pill), line->name);
	gtk_box_append(GTK_BOX(line->pill), line->muted);
	gtk_box_append(GTK_BOX(line->row), line->avatar);
	gtk_box_append(GTK_BOX(line->row), line->pill);
	gtk_box_append(GTK_BOX(list->box), line->row);
	g_hash_table_insert(list->lines, line->user, line);
	return line;
}


static gint64 get_end(const Line *line) {
	return line->heard ? line->heard + get_look()->stay * G_TIME_SPAN_SECOND : 0;
}


static int compare_places(gconstpointer first, gconstpointer second) {
	const Line *one = first, *other = second;

	return (int)one->place - (int)other->place;
}


/* Those who talk, where the last to start is first, then those who talked last, and the others by their place. Nobody
 * moves in a short pause */
static int compare_talk(gconstpointer first, gconstpointer second) {
	const Line *one = first, *other = second;
	gint64 time = one->is_recent ? one->started : one->heard;
	gint64 other_time = other->is_recent ? other->started : other->heard;

	if (one->is_recent != other->is_recent)
		return other->is_recent - one->is_recent;
	if (time != other_time)
		return time < other_time ? 1 : -1;
	return compare_places(first, second);
}


/* The user sees all the time whether others hear them, so they come before everyone when not all fit */
static int compare_need(gconstpointer first, gconstpointer second) {
	const Line *one = first, *other = second;

	return one->is_own != other->is_own ? other->is_own - one->is_own : compare_talk(first, second);
}


static Line *follow_talker(OverlayList *list, const Talker *talker, guint place, gint64 now) {
	gboolean is_talking = talker->is_talking && !talker->is_muted;
	Line *line = g_hash_table_lookup(list->lines, talker->person->id);

	if (!line)
		line = create_line(list, talker->person->id);
	if (is_talking && !line->is_talking && now >= get_end(line))
		line->started = now;
	if (is_talking || line->is_talking)
		line->heard = now;
	line->is_talking = is_talking;
	line->is_recent = is_talking || now < get_end(line);
	line->is_here = TRUE;
	line->place = place;
	line->is_own = talker->is_own;
	line->is_shown = (get_look()->quiet != OVERLAY_QUIET_HIDDEN || now < get_end(line) + FADE || is_talking)
		&& (get_look()->shows_own || !line->is_own);
	return line;
}


static void show_line(OverlayList *list, Line *line, const Talker *talker) {
	const OverlayLook *look = get_look();
	gboolean is_named_now = look->names == OVERLAY_NAMES_WHILE_TALKING;
	gboolean has_name = look->names == OVERLAY_NAMES_ALWAYS || (is_named_now && line->is_recent);
	gboolean has_pill = has_name || talker->is_muted, is_quiet = !line->is_recent;
	/* Nobody moves when a name comes and goes, except in a row of pictures, where the names would leave gaps */
	gboolean keeps_place = is_named_now && (look->has_names_below || !look->runs_across);

	show_room_avatar(ADW_AVATAR(line->avatar), talker->person);
	adw_avatar_set_size(ADW_AVATAR(line->avatar), scale_size(PICTURE_SIZE, list->is_sample));
	gtk_label_set_text(GTK_LABEL(line->name), talker->person->name);
	gtk_widget_set_visible(line->name, has_name || !talker->is_muted);
	gtk_widget_set_visible(line->muted, talker->is_muted);
	gtk_widget_set_visible(line->pill, has_pill || keeps_place);
	set_css_class(line->pill, "unseen", !has_pill);
	gtk_orientable_set_orientation(GTK_ORIENTABLE(line->row),
		look->has_names_below ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
	set_css_class(line->row, "below", look->has_names_below);
	/* The pictures are in one line, which is at the edge of the screen when the names are beside them */
	gtk_widget_set_halign(line->row, look->has_names_below ? GTK_ALIGN_CENTER : GTK_ALIGN_START);
	gtk_widget_set_direction(line->row, get_overlay_column() == GTK_ALIGN_END ? GTK_TEXT_DIR_RTL : GTK_TEXT_DIR_LTR);
	set_css_class(line->avatar, "talking", line->is_talking);
	set_css_class(line->row, "gray", is_quiet && (look->quiet == OVERLAY_QUIET_BOTH || look->quiet == OVERLAY_QUIET_GRAY));
	set_css_class(line->row, "faint", is_quiet && (look->quiet == OVERLAY_QUIET_BOTH || look->quiet == OVERLAY_QUIET_DIMMED));
	set_css_class(line->row, "leaving", is_quiet && look->quiet == OVERLAY_QUIET_HIDDEN);
}


/* Those who left are gone, and the others show or not */
static void settle_lines(OverlayList *list) {
	GHashTableIter iter;
	gpointer data;

	g_hash_table_iter_init(&iter, list->lines);
	while (g_hash_table_iter_next(&iter, NULL, &data)) {
		Line *line = data;
		if (line->is_here) {
			gtk_widget_set_visible(line->row, line->is_shown);
			line->is_here = FALSE;
		} else {
			gtk_box_remove(GTK_BOX(list->box), line->row);
			g_hash_table_iter_remove(&iter);
		}
	}
}


static gboolean follow_time(gpointer data) {
	OverlayList *list = data;

	list->timer = 0;
	refresh(list);
	return G_SOURCE_REMOVE;
}


/* The next person who was quiet for long enough fades, or is gone */
static void wait_for_change(OverlayList *list, gint64 now) {
	gint64 next = G_MAXINT64;
	GHashTableIter iter;
	gpointer data;

	g_clear_handle_id(&list->timer, g_source_remove);
	g_hash_table_iter_init(&iter, list->lines);
	while (g_hash_table_iter_next(&iter, NULL, &data)) {
		const Line *line = data;
		gint64 end = get_end(line);
		if (line->is_talking || !line->heard)
			continue;
		if (end > now)
			next = MIN(next, end);
		else if (end + FADE > now)
			next = MIN(next, end + FADE);
	}
	if (next != G_MAXINT64)
		list->timer = g_timeout_add((guint)((next - now) / G_TIME_SPAN_MILLISECOND) + 1, follow_time, list);
}


static void refresh(OverlayList *list) {
	const OverlayLook *look = get_look();
	gint64 now = g_get_monotonic_time();
	g_autoptr(GPtrArray) shown = g_ptr_array_new();
	GtkWidget *last = NULL;

	for (guint index = 0; index < list->talkers->len; index++) {
		Line *line = follow_talker(list, g_ptr_array_index(list->talkers, index), index, now);
		if (line->is_shown)
			g_ptr_array_add(shown, line);
	}
	g_ptr_array_sort_values(shown, compare_need);
	while (shown->len > (guint)look->most_people)
		((Line *)g_ptr_array_steal_index(shown, shown->len - 1))->is_shown = FALSE;
	settle_lines(list);
	g_ptr_array_sort_values(shown, look->shows_last_first ? compare_talk : compare_places);
	for (guint index = 0; index < shown->len; index++) {
		Line *line = g_ptr_array_index(shown, index);
		show_line(list, line, g_ptr_array_index(list->talkers, line->place));
		gtk_box_reorder_child_after(GTK_BOX(list->box), line->row, last);
		last = line->row;
	}
	gtk_orientable_set_orientation(GTK_ORIENTABLE(list->box),
		look->runs_across ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL);
	gtk_widget_set_opacity(list->box, look->strength / 100.0);
	gtk_widget_set_visible(list->box, shown->len > 0);
	wait_for_change(list, now);
	list->changed(list->box, list->data);
}


void show_overlay_people(GtkWidget *box, GPtrArray *talkers) {
	OverlayList *list = g_object_get_data(G_OBJECT(box), "list");

	g_ptr_array_ref(talkers);
	g_ptr_array_unref(list->talkers);
	list->talkers = talkers;
	refresh(list);
}


static char *pick_color(const char *own, const char *theme) {
	GdkRGBA color;

	return g_strdup(get_look()->has_own_colors && gdk_rgba_parse(&color, own) ? own : theme);
}


static void write_style(void) {
	static GtkCssProvider *provider;
	static char *shown;
	const OverlayLook *look = get_look();
	g_autofree char *ring = pick_color(look->ring, "var(--success-bg-color)");
	g_autofree char *background = pick_color(look->background, "var(--window-bg-color)");
	g_autofree char *text = pick_color(look->text, "var(--window-fg-color)");
	char *style = g_strdup_printf(
		".voice-overlay { font-size: %dpx; }"
		".voice-overlay.sample { font-size: %dpx; }"
		".voice-overlay .picture.talking > avatar { outline-color: %s; }"
		".voice-overlay .name { color: %s; background: color-mix(in srgb, %s %d%%, transparent); }",
		scale_size(LETTER_SIZE, FALSE), scale_size(LETTER_SIZE, TRUE), ring, text, background, look->background_strength);

	if (!provider) {
		provider = gtk_css_provider_new();
		gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(provider),
			GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
	}
	/* A new style makes GTK style every window again, which is too slow for each step of a slider */
	if (g_strcmp0(style, shown) != 0)
		gtk_css_provider_load_from_string(provider, style);
	g_free(shown);
	shown = style;
}


void apply_overlay_look(void) {
	write_style();
	for (guint index = 0; lists && index < lists->len; index++)
		refresh(lists->pdata[index]);
}


static void free_list(gpointer data) {
	OverlayList *list = data;

	g_ptr_array_remove(lists, list);
	g_clear_handle_id(&list->timer, g_source_remove);
	g_ptr_array_unref(list->talkers);
	g_hash_table_unref(list->lines);
	g_free(list);
}


GtkWidget *create_overlay_list(gboolean is_sample, void (*changed)(GtkWidget *list, gpointer data), gpointer data) {
	OverlayList *list = g_new0(OverlayList, 1);

	if (!lists) {
		lists = g_ptr_array_new();
		write_style();
	}
	list->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	list->is_sample = is_sample;
	list->changed = changed;
	list->data = data;
	list->talkers = g_ptr_array_new();
	list->lines = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, free_line);
	gtk_widget_add_css_class(list->box, "voice-overlay");
	if (is_sample)
		gtk_widget_add_css_class(list->box, "sample");
	gtk_widget_set_visible(list->box, FALSE);
	g_ptr_array_add(lists, list);
	g_object_set_data_full(G_OBJECT(list->box), "list", list, free_list);
	return list->box;
}
