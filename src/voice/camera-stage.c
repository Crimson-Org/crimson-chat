#include "common/widgets/spacing.h"
#include "voice/camera-stage.h"
#include "voice/camera-tile.h"
#include "voice/full-picture.h"

/* As most cameras give it */
#define ASPECT (16.0 / 9.0)
#define GAP SPACING_SMALL
/* The height of the others below a large one, where a face and a name fit above each other */
#define LEAST_SMALL 80

struct _CrimsonCameraStage {
	GtkWidget parent_instance;
	Session *session;
	/* The tiles by the name of their camera or screen, and the same in the order of the people */
	GHashTable *tiles;
	GPtrArray *order;
	/* NULL while all are as large. The screen of someone else is large until it is gone or the user picks another tile */
	GtkWidget *large;
	gboolean is_picked;
};

G_DEFINE_FINAL_TYPE(CrimsonCameraStage, crimson_camera_stage, GTK_TYPE_WIDGET)

typedef struct {
	guint columns, rows;
	int width, height;
} Grid;


/* The number of columns that makes the tiles the largest */
static Grid fit_grid(guint count, int width, int height) {
	Grid best = {1, count, 0, 0};

	for (guint columns = 1; columns <= count; columns++) {
		guint rows = (count + columns - 1) / columns;
		double across = (width - GAP * (double)(columns - 1)) / columns, down = (height - GAP * (double)(rows - 1)) / rows;
		int tile_width = (int)MIN(across, down * ASPECT);
		if (tile_width > best.width)
			best = (Grid){columns, rows, tile_width, (int)(tile_width / ASPECT)};
	}
	return best;
}


/* Puts the tiles in the middle of the place, also those of a last row that is not full */
static void place_tiles(GPtrArray *tiles, int top, int width, int height) {
	if (tiles->len == 0)
		return;
	Grid grid = fit_grid(tiles->len, width, height);
	int used_height = (int)grid.rows * (grid.height + GAP) - GAP;

	for (guint index = 0; index < tiles->len; index++) {
		guint row = index / grid.columns, column = index % grid.columns;
		guint in_row = MIN(grid.columns, tiles->len - row * grid.columns);
		int used_width = (int)in_row * (grid.width + GAP) - GAP;
		GtkAllocation place = {
			(width - used_width) / 2 + (int)column * (grid.width + GAP),
			top + (height - used_height) / 2 + (int)row * (grid.height + GAP),
			grid.width, grid.height,
		};
		gtk_widget_size_allocate(tiles->pdata[index], &place, -1);
	}
}


static GtkWidget *find_screen(const CrimsonCameraStage *stage) {
	for (guint index = 0; index < stage->order->len; index++) {
		if (is_others_screen(stage->order->pdata[index]))
			return stage->order->pdata[index];
	}
	return NULL;
}


static void crimson_camera_stage_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
	const double SMALL_PART = 0.25;
	CrimsonCameraStage *stage = CRIMSON_CAMERA_STAGE(widget);
	g_autoptr(GPtrArray) others = g_ptr_array_new();

	for (guint index = 0; index < stage->order->len; index++) {
		GtkWidget *tile = stage->order->pdata[index];
		/* GTK wants to know how large a child must be before it gets its place */
		gtk_widget_measure(tile, GTK_ORIENTATION_HORIZONTAL, -1, NULL, NULL, NULL, NULL);
		if (tile != stage->large)
			g_ptr_array_add(others, tile);
	}
	int others_height = !stage->large ? height : others->len > 0 ? MAX((int)(height * SMALL_PART), LEAST_SMALL) : 0;
	place_tiles(others, height - others_height, width, others_height);
	if (stage->large) {
		GtkAllocation place = {0, 0, width, height - others_height - (others->len > 0 ? GAP : 0)};
		gtk_widget_size_allocate(stage->large, &place, -1);
	}
}


static void crimson_camera_stage_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum,
	int *natural, int *minimum_baseline, int *natural_baseline) {
	const int LEAST_WIDTH = 160, LEAST_HEIGHT = (int)(LEAST_WIDTH / ASPECT);
	const CrimsonCameraStage *stage = CRIMSON_CAMERA_STAGE(widget);
	int others_height = stage->large && stage->order->len > 1 ? LEAST_SMALL + GAP : 0;

	*minimum = *natural = orientation == GTK_ORIENTATION_HORIZONTAL ? LEAST_WIDTH : LEAST_HEIGHT + others_height;
}


/* Nothing covers the picture that the user clicked to see it larger, and the small ones below a large one only have room
 * for the name */
static void label_tiles(CrimsonCameraStage *stage) {
	for (guint index = 0; index < stage->order->len; index++) {
		GtkWidget *tile = stage->order->pdata[index];
		gboolean is_clear = tile == stage->large && stage->is_picked;
		set_tile_labels(tile, !is_clear, !is_clear && (!stage->large || tile == stage->large));
	}
}


static void make_large(CrimsonCameraStage *stage, GtkWidget *tile, gboolean is_picked) {
	stage->large = tile;
	stage->is_picked = is_picked;
	gtk_widget_queue_resize(GTK_WIDGET(stage));
}


static void click_tile(GtkWidget *tile, CrimsonCameraStage *stage) {
	if (is_others_screen(tile) && tile == stage->large)
		open_full_picture(tile, stage->session, g_object_get_data(G_OBJECT(tile), "name"));
	else if (tile == stage->large)
		make_large(stage, find_screen(stage), FALSE);
	else
		make_large(stage, tile, TRUE);
	label_tiles(stage);
}


static void remove_tile(gpointer tile) {
	CrimsonCameraStage *stage = CRIMSON_CAMERA_STAGE(gtk_widget_get_parent(tile));

	if (stage->large == tile)
		make_large(stage, NULL, FALSE);
	gtk_widget_unparent(tile);
}


static GtkWidget *add_tile(CrimsonCameraStage *stage, const Talker *talker, const char *name) {
	GtkWidget *tile = create_camera_tile(stage->session, talker, name == talker->screen);

	gtk_widget_set_parent(tile, GTK_WIDGET(stage));
	g_signal_connect(tile, "clicked", G_CALLBACK(click_tile), stage);
	g_object_set_data_full(G_OBJECT(tile), "name", g_strdup(name), g_free);
	g_hash_table_insert(stage->tiles, g_strdup(name), tile);
	return tile;
}


static gboolean is_off(gpointer name, gpointer tile, gpointer data) {
	const CrimsonCameraStage *stage = data;

	return !g_ptr_array_find(stage->order, tile, NULL);
}


static void show_one(CrimsonCameraStage *stage, const Talker *talker, const char *name) {
	GtkWidget *tile = name ? g_hash_table_lookup(stage->tiles, name) : NULL;

	if (!name)
		return;
	if (tile)
		show_camera_tile(tile, talker);
	else
		tile = add_tile(stage, talker, name);
	g_ptr_array_add(stage->order, tile);
}


void show_cameras(CrimsonCameraStage *stage) {
	GPtrArray *talkers = stage->session->call.talkers;

	g_ptr_array_set_size(stage->order, 0);
	for (guint index = 0; index < talkers->len; index++) {
		const Talker *talker = talkers->pdata[index];
		show_one(stage, talker, talker->screen);
		show_one(stage, talker, talker->camera);
	}
	g_hash_table_foreach_remove(stage->tiles, is_off, stage);
	if (!stage->large)
		make_large(stage, find_screen(stage), FALSE);
	label_tiles(stage);
	gtk_widget_set_visible(GTK_WIDGET(stage), stage->order->len > 0);
	gtk_widget_queue_resize(GTK_WIDGET(stage));
}


static void crimson_camera_stage_dispose(GObject *object) {
	CrimsonCameraStage *stage = CRIMSON_CAMERA_STAGE(object);

	g_clear_pointer(&stage->tiles, g_hash_table_unref);
	g_clear_pointer(&stage->order, g_ptr_array_unref);
	G_OBJECT_CLASS(crimson_camera_stage_parent_class)->dispose(object);
}


static void crimson_camera_stage_class_init(CrimsonCameraStageClass *class) {
	GTK_WIDGET_CLASS(class)->measure = crimson_camera_stage_measure;
	GTK_WIDGET_CLASS(class)->size_allocate = crimson_camera_stage_size_allocate;
	G_OBJECT_CLASS(class)->dispose = crimson_camera_stage_dispose;
}


static void crimson_camera_stage_init(CrimsonCameraStage *stage) {
	stage->tiles = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, remove_tile);
	stage->order = g_ptr_array_new();
}


GtkWidget *create_camera_stage(Session *session) {
	CrimsonCameraStage *stage = g_object_new(CRIMSON_TYPE_CAMERA_STAGE, NULL);

	stage->session = session;
	gtk_widget_set_visible(GTK_WIDGET(stage), FALSE);
	return GTK_WIDGET(stage);
}
