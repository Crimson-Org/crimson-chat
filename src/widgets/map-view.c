#include <math.h>

#include <adwaita.h>

#include "lang/en.h"
#include "widgets/hand-moves.h"
#include "widgets/map-view.h"

/* One square piece of the map. A level holds twice as many in each direction as the one before. It lives as long as its
 * picture, which a load that failed keeps after the map has let go of it */
typedef struct {
	GtkWidget *picture;
	int level, column, row;
	gboolean is_needed, has_failed;
} Tile;

/* A place counts from the top left of the world, which is 1 wide and high */
typedef struct {
	GtkWidget *widget;
	/* Where it is, and where it glides to */
	double x, y, goal_x, goal_y;
} Marker;

struct _CrimsonMapView {
	GtkWidget parent_instance;
	MediaCache *media;
	/* By where they are */
	GHashTable *tiles;
	/* Of Marker */
	GPtrArray *markers;
	/* The widget of the marker that stays in the middle, or NULL */
	GtkWidget *followed;
	/* The last child, and before it the line that says when tiles are missing, or how to pick a place until one is */
	GtkWidget *credit, *note;
	gboolean is_lost, awaits_pick;
	/* The place in the middle, and the zoom, which glides to its goal around a point from the middle of the view */
	double x, y, zoom, zoom_goal, anchor_x, anchor_y;
	/* The level of the tiles on top */
	int level;
	gint64 glide_time, slide_time;
	guint glide, slide, filling;
	/* Hears of the place that the user picks, or NULL */
	void (*picked)(double latitude, double longitude, gpointer data);
	gpointer picked_data;
	/* The size that the tiles were last chosen for */
	int width, height;
};

G_DEFINE_FINAL_TYPE(CrimsonMapView, crimson_map_view, GTK_TYPE_WIDGET)


static void remove_tile(gpointer data) {
	Tile *tile = data;

	gtk_widget_unparent(tile->picture);
}


static void free_marker(gpointer data) {
	Marker *marker = data;

	gtk_widget_unparent(marker->widget);
	g_free(marker);
}


/* The width of the whole world in pixels */
static double measure_world(double zoom) {
	const double TILE_SIZE = 256;

	return TILE_SIZE * exp2(zoom);
}


static double find_x(double longitude) {
	return longitude / 360 + 0.5;
}


/* The map stretches towards the poles, and ends short of them so that it is square */
static double find_y(double latitude) {
	const double LAST_LATITUDE = 85.0511;
	double angle = CLAMP(latitude, -LAST_LATITUDE, LAST_LATITUDE) * G_PI / 180;

	return 0.5 - asinh(tan(angle)) / (2 * G_PI);
}


static double find_latitude(double y) {
	return atan(sinh((0.5 - y) * 2 * G_PI)) * 180 / G_PI;
}


/* The way around the world that is the shorter one */
static double find_way(double from, double to) {
	return to - from - round(to - from);
}


static double limit_zoom(double zoom) {
	const double FARTHEST = 2, CLOSEST = 19;

	return CLAMP(zoom, FARTHEST, CLOSEST);
}


static gboolean fill_view(GtkWidget *widget, GdkFrameClock *clock, gpointer data);


/* The next frame gets the tiles it needs, since a widget takes no children while it is laid out */
static void fill_soon(CrimsonMapView *view) {
	if (!view->filling)
		view->filling = gtk_widget_add_tick_callback(GTK_WIDGET(view), fill_view, NULL, NULL);
}


static void follow_tile(GtkWidget *picture) {
	GtkWidget *view = gtk_widget_get_parent(picture);

	if (view)
		fill_soon(CRIMSON_MAP_VIEW(view));
}


static void follow_failure(GtkWidget *picture, gpointer data) {
	Tile *tile = data;

	tile->has_failed = TRUE;
	follow_tile(picture);
}


/* Tiles lie under the markers, and those of the level that shows now over the others */
static void raise_tile(CrimsonMapView *view, Tile *tile) {
	Marker *first = view->markers->len > 0 ? g_ptr_array_index(view->markers, 0) : NULL;

	gtk_widget_insert_before(tile->picture, GTK_WIDGET(view), first ? first->widget : view->note);
}


/* A map goes on around the world, so a column may lie beyond its ends */
static Tile *add_tile(CrimsonMapView *view, const char *key, int level, int column, int row) {
	int count = 1 << level;
	g_autofree char *request = g_strdup_printf("map:%d/%d/%d", level, ((column % count) + count) % count, row);
	Tile *tile = g_new(Tile, 1);

	*tile = (Tile){gtk_picture_new(), level, column, row, TRUE, FALSE};
	g_object_set_data_full(G_OBJECT(tile->picture), "tile", tile, g_free);
	gtk_picture_set_content_fit(GTK_PICTURE(tile->picture), GTK_CONTENT_FIT_FILL);
	raise_tile(view, tile);
	g_hash_table_insert(view->tiles, g_strdup(key), tile);
	g_signal_connect(tile->picture, "notify::paintable", G_CALLBACK(follow_tile), NULL);
	follow_media_failure(tile->picture, follow_failure, tile);
	show_cached_media(view->media, tile->picture, request);
	return tile;
}


static gboolean has_loaded(const Tile *tile) {
	return gtk_picture_get_paintable(GTK_PICTURE(tile->picture)) != NULL;
}


/* What shows of another level stands in for the needed tiles until they are all there */
static gboolean is_spare(gpointer key, gpointer value, gpointer data) {
	const Tile *tile = value;
	const int *level = data;

	return !tile->is_needed && (!level || tile->level == *level || !has_loaded(tile));
}


static void show_note(CrimsonMapView *view) {
	gtk_label_set_text(GTK_LABEL(view->note), view->is_lost ? TEXT_MAP_LOST : TEXT_PUT_PIN);
	gtk_widget_set_visible(view->note, view->is_lost || view->awaits_pick);
}


static gboolean fill_view(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
	CrimsonMapView *view = CRIMSON_MAP_VIEW(widget);
	int level = (int)lround(view->zoom), count = 1 << level;
	double world = measure_world(view->zoom);
	double across = gtk_widget_get_width(widget) / world / 2, along = gtk_widget_get_height(widget) / world / 2;
	int first_column = (int)floor((view->x - across) * count), last_column = (int)floor((view->x + across) * count);
	int first_row = MAX((int)floor((view->y - along) * count), 0);
	int last_row = MIN((int)floor((view->y + along) * count), count - 1);
	gboolean is_whole = TRUE, is_lost = FALSE;
	GHashTableIter iter;
	gpointer value;

	view->filling = 0;
	g_hash_table_iter_init(&iter, view->tiles);
	while (g_hash_table_iter_next(&iter, NULL, &value))
		((Tile *)value)->is_needed = FALSE;
	for (int row = first_row; row <= last_row; row++) {
		for (int column = first_column; column <= last_column; column++) {
			g_autofree char *key = g_strdup_printf("%d/%d/%d", level, column, row);
			Tile *tile = g_hash_table_lookup(view->tiles, key);
			if (!tile)
				tile = add_tile(view, key, level, column, row);
			else if (level != view->level)
				raise_tile(view, tile);
			tile->is_needed = TRUE;
			is_whole = is_whole && has_loaded(tile);
			is_lost = is_lost || (tile->has_failed && !has_loaded(tile));
		}
	}
	view->level = level;
	view->is_lost = is_lost;
	show_note(view);
	g_hash_table_foreach_remove(view->tiles, is_spare, is_whole ? NULL : &level);
	gtk_widget_queue_allocate(widget);
	return G_SOURCE_REMOVE;
}


/* The map goes on to the sides, and ends at the poles */
static void place_middle(CrimsonMapView *view, double x, double y) {
	view->x = x - floor(x);
	view->y = CLAMP(y, 0, 1);
	fill_soon(view);
	gtk_widget_queue_allocate(GTK_WIDGET(view));
}


static void set_zoom(CrimsonMapView *view, double zoom) {
	double shift = 1 / measure_world(view->zoom) - 1 / measure_world(zoom);

	view->zoom = zoom;
	place_middle(view, view->x + view->anchor_x * shift, view->y + view->anchor_y * shift);
}


/* Covers the same share of the way that is left in the same time at any frame rate */
static gboolean glide_on(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
	const double GLIDE_MICROSECONDS = 55000, CLOSE_ENOUGH = 0.002;
	CrimsonMapView *view = CRIMSON_MAP_VIEW(widget);
	gint64 now = gdk_frame_clock_get_frame_time(clock);
	double left = view->zoom_goal - view->zoom;
	gboolean is_there = !adw_get_enable_animations(widget) || fabs(left) < CLOSE_ENOUGH;
	double share = 1 - exp(-(double)(now - view->glide_time) / GLIDE_MICROSECONDS);

	view->glide_time = now;
	set_zoom(view, is_there ? view->zoom_goal : view->zoom + left * share);
	if (is_there)
		view->glide = 0;
	return is_there ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}


static void zoom_by(CrimsonMapView *view, double levels) {
	view->zoom_goal = limit_zoom(view->zoom_goal + levels);
	if (view->glide)
		return;
	view->glide_time = gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(GTK_WIDGET(view)));
	view->glide = gtk_widget_add_tick_callback(GTK_WIDGET(view), glide_on, NULL, NULL);
}


static void set_anchor(CrimsonMapView *view, double x, double y) {
	view->anchor_x = x - gtk_widget_get_width(GTK_WIDGET(view)) / 2.0;
	view->anchor_y = y - gtk_widget_get_height(GTK_WIDGET(view)) / 2.0;
}


static void drag_map(GtkWidget *widget, double right, double down) {
	CrimsonMapView *view = CRIMSON_MAP_VIEW(widget);
	double world = measure_world(view->zoom);

	place_middle(view, view->x - right / world, view->y - down / world);
}


static void scroll_map(GtkWidget *widget, double steps, double x, double y) {
	const double LEVELS_PER_STEP = 0.5;
	CrimsonMapView *view = CRIMSON_MAP_VIEW(widget);

	set_anchor(view, x, y);
	zoom_by(view, steps * LEVELS_PER_STEP);
}


static void pinch_map(GtkWidget *widget, double growth, double x, double y) {
	CrimsonMapView *view = CRIMSON_MAP_VIEW(widget);

	set_anchor(view, x, y);
	view->zoom_goal = limit_zoom(view->zoom_goal + log2(growth));
	set_zoom(view, view->zoom_goal);
}


/* GTK wants each child measured before it gets its size */
static void allocate_child(GtkWidget *child, int x, int y, int width, int height) {
	gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, NULL, NULL, NULL, NULL);
	gtk_widget_allocate(child, width, height, -1,
		gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT((float)x, (float)y)));
}


static void allocate_marker(const Marker *marker, double x, double y) {
	gboolean stands = gtk_widget_get_valign(marker->widget) == GTK_ALIGN_END;
	GtkRequisition size;

	gtk_widget_get_preferred_size(marker->widget, NULL, &size);
	allocate_child(marker->widget, (int)lround(x - size.width / 2.0),
		(int)lround(y - (stands ? size.height : size.height / 2.0)), size.width, size.height);
}


/* Tiles share their edges in whole pixels, so no gap shows between them */
static void allocate_children(GtkWidget *widget, int width, int height, int baseline) {
	CrimsonMapView *view = CRIMSON_MAP_VIEW(widget);
	double world = measure_world(view->zoom), left = view->x * world - width / 2.0, top = view->y * world - height / 2.0;
	GtkRequisition credit;
	GHashTableIter iter;
	gpointer value;

	g_hash_table_iter_init(&iter, view->tiles);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		const Tile *tile = value;
		double size = world / (1 << tile->level);
		int x = (int)lround(tile->column * size - left), y = (int)lround(tile->row * size - top);
		allocate_child(tile->picture, x, y, (int)lround((tile->column + 1) * size - left) - x,
			(int)lround((tile->row + 1) * size - top) - y);
	}
	for (guint index = 0; index < view->markers->len; index++) {
		const Marker *marker = g_ptr_array_index(view->markers, index);
		if (gtk_widget_should_layout(marker->widget))
			allocate_marker(marker, find_way(view->x, marker->x) * world + width / 2.0, marker->y * world - top);
	}
	if (gtk_widget_should_layout(view->note)) {
		GtkRequisition note;
		gtk_widget_get_preferred_size(view->note, &note, NULL);
		allocate_child(view->note, (width - note.width) / 2, 0, note.width, note.height);
	}
	gtk_widget_get_preferred_size(view->credit, &credit, NULL);
	allocate_child(view->credit, width - credit.width, height - credit.height, credit.width, credit.height);
}


static void follow_size(GtkWidget *widget, int width, int height, int baseline) {
	CrimsonMapView *view = CRIMSON_MAP_VIEW(widget);

	allocate_children(widget, width, height, baseline);
	if (width != view->width || height != view->height)
		fill_soon(view);
	view->width = width;
	view->height = height;
}


/* The map takes what room there is */
static void measure_view(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
	int *minimum_baseline, int *natural_baseline) {
	*minimum = *natural = 0;
}


static void dispose_view(GObject *object) {
	CrimsonMapView *view = CRIMSON_MAP_VIEW(object);

	g_clear_pointer(&view->tiles, g_hash_table_unref);
	g_clear_pointer(&view->markers, g_ptr_array_unref);
	g_clear_pointer(&view->note, gtk_widget_unparent);
	g_clear_pointer(&view->credit, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_map_view_parent_class)->dispose(object);
}


static void crimson_map_view_class_init(CrimsonMapViewClass *class) {
	G_OBJECT_CLASS(class)->dispose = dispose_view;
	GTK_WIDGET_CLASS(class)->measure = measure_view;
	GTK_WIDGET_CLASS(class)->size_allocate = follow_size;
}


static void crimson_map_view_init(CrimsonMapView *view) {
	view->tiles = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, remove_tile);
	view->markers = g_ptr_array_new_with_free_func(free_marker);
	view->credit = gtk_label_new(TEXT_MAP_CREDIT);
	gtk_widget_add_css_class(view->credit, "map-credit");
	view->note = gtk_label_new(NULL);
	gtk_widget_add_css_class(view->note, "map-note");
	show_note(view);
	gtk_widget_set_parent(view->note, GTK_WIDGET(view));
	gtk_widget_set_parent(view->credit, GTK_WIDGET(view));
	gtk_widget_add_css_class(GTK_WIDGET(view), "map");
	gtk_widget_set_overflow(GTK_WIDGET(view), GTK_OVERFLOW_HIDDEN);
}


GtkWidget *crimson_map_view_new(MediaCache *media) {
	CrimsonMapView *view = g_object_new(CRIMSON_TYPE_MAP_VIEW, NULL);

	view->media = media;
	return GTK_WIDGET(view);
}


void crimson_map_view_show_place(CrimsonMapView *view, double latitude, double longitude, double zoom) {
	view->zoom = view->zoom_goal = limit_zoom(zoom);
	place_middle(view, find_x(longitude), find_y(latitude));
}


static Marker *find_marker(CrimsonMapView *view, GtkWidget *widget) {
	for (guint index = 0; index < view->markers->len; index++) {
		Marker *marker = g_ptr_array_index(view->markers, index);
		if (marker->widget == widget)
			return marker;
	}
	return NULL;
}


static void move_marker(CrimsonMapView *view, Marker *marker, double x, double y) {
	marker->x = x;
	marker->y = y;
	if (marker->widget == view->followed)
		place_middle(view, x, y);
	gtk_widget_queue_allocate(GTK_WIDGET(view));
}


/* Covers the same share of the way that is left in the same time, so a new goal along the way never starts it over */
static gboolean slide_on(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
	const double SLIDE_MICROSECONDS = 350000, CLOSE_ENOUGH = 0.25;
	CrimsonMapView *view = CRIMSON_MAP_VIEW(widget);
	gint64 now = gdk_frame_clock_get_frame_time(clock);
	/* The first frame may come long after the marker got its goal, once the map shows */
	double share = view->slide_time ? 1 - exp(-(double)(now - view->slide_time) / SLIDE_MICROSECONDS) : 0;
	double world = measure_world(view->zoom);
	gboolean is_there = TRUE;

	view->slide_time = now;
	for (guint index = 0; index < view->markers->len; index++) {
		Marker *marker = g_ptr_array_index(view->markers, index);
		double right = find_way(marker->x, marker->goal_x), down = marker->goal_y - marker->y;
		if (!adw_get_enable_animations(widget) || hypot(right, down) * world < CLOSE_ENOUGH) {
			move_marker(view, marker, marker->goal_x, marker->goal_y);
		} else {
			move_marker(view, marker, marker->x + right * share, marker->y + down * share);
			is_there = FALSE;
		}
	}
	if (is_there)
		view->slide = 0;
	return is_there ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}


void crimson_map_view_put_marker(CrimsonMapView *view, GtkWidget *widget, double latitude, double longitude) {
	Marker *marker = find_marker(view, widget);

	if (!marker) {
		marker = g_new(Marker, 1);
		marker->widget = widget;
		gtk_widget_insert_before(widget, GTK_WIDGET(view), view->note);
		g_ptr_array_add(view->markers, marker);
	}
	marker->goal_x = find_x(longitude);
	marker->goal_y = find_y(latitude);
	move_marker(view, marker, marker->goal_x, marker->goal_y);
}


void crimson_map_view_slide_marker(CrimsonMapView *view, GtkWidget *widget, double latitude, double longitude) {
	Marker *marker = find_marker(view, widget);

	if (!marker) {
		crimson_map_view_put_marker(view, widget, latitude, longitude);
		return;
	}
	marker->goal_x = find_x(longitude);
	marker->goal_y = find_y(latitude);
	if (view->slide)
		return;
	view->slide_time = 0;
	view->slide = gtk_widget_add_tick_callback(GTK_WIDGET(view), slide_on, NULL, NULL);
}


void crimson_map_view_follow_marker(CrimsonMapView *view, GtkWidget *widget) {
	view->followed = widget;
}


void crimson_map_view_zoom(CrimsonMapView *view, double levels) {
	view->anchor_x = view->anchor_y = 0;
	zoom_by(view, levels);
}


/* The point counts from the middle of the view */
static void pick_place(CrimsonMapView *view, double right, double down) {
	double world = measure_world(view->zoom), x = view->x + right / world, y = view->y + down / world;

	if (y < 0 || y > 1)
		return;
	view->awaits_pick = FALSE;
	show_note(view);
	view->picked(find_latitude(y), (x - floor(x) - 0.5) * 360, view->picked_data);
}


static void click_map(GtkGestureClick *gesture, int presses, double x, double y, CrimsonMapView *view) {
	GtkWidget *widget = GTK_WIDGET(view);

	pick_place(view, x - gtk_widget_get_width(widget) / 2.0, y - gtk_widget_get_height(widget) / 2.0);
}


/* The arrows move the map, plus and minus or the Page keys zoom it, and Enter picks a place */
static gboolean press_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, CrimsonMapView *view) {
	const double STEP = 80;
	double right = (key == GDK_KEY_Left) - (key == GDK_KEY_Right), down = (key == GDK_KEY_Up) - (key == GDK_KEY_Down);
	gboolean is_closer = key == GDK_KEY_plus || key == GDK_KEY_equal || key == GDK_KEY_KP_Add || key == GDK_KEY_Page_Up;
	gboolean is_farther = key == GDK_KEY_minus || key == GDK_KEY_KP_Subtract || key == GDK_KEY_Page_Down;

	if (is_closer || is_farther)
		crimson_map_view_zoom(view, is_closer ? 1 : -1);
	else if (right || down)
		drag_map(GTK_WIDGET(view), right * STEP, down * STEP);
	else if (view->picked && (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter))
		pick_place(view, 0, 0);
	else
		return GDK_EVENT_PROPAGATE;
	return GDK_EVENT_STOP;
}


void crimson_map_view_let_move(CrimsonMapView *view) {
	static const HandMoves MOVES = {drag_map, scroll_map, pinch_map};
	GtkEventController *keys = gtk_event_controller_key_new();

	follow_hand_moves(GTK_WIDGET(view), &MOVES);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_key), view);
	gtk_widget_add_controller(GTK_WIDGET(view), keys);
	gtk_widget_set_focusable(GTK_WIDGET(view), TRUE);
	g_autofree char *credit =
		g_strdup_printf(TEXT_MAP_CREDIT_LINK, "<a href=\"https://www.openstreetmap.org/copyright\">OpenStreetMap</a>");
	gtk_label_set_markup(GTK_LABEL(view->credit), credit);
}


void crimson_map_view_let_pick(CrimsonMapView *view, void (*picked)(double latitude, double longitude, gpointer data),
	gpointer data) {
	GtkGesture *click = gtk_gesture_click_new();

	view->picked = picked;
	view->picked_data = data;
	view->awaits_pick = TRUE;
	show_note(view);
	g_signal_connect(click, "released", G_CALLBACK(click_map), view);
	gtk_widget_add_controller(GTK_WIDGET(view), GTK_EVENT_CONTROLLER(click));
}
