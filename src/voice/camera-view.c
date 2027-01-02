#include <math.h>

#include "session/engine.h"
#include "session/fields.h"
#include "voice/camera.h"
#include "voice/camera-view.h"

struct _CrimsonCameraView {
	GtkWidget parent_instance;
	Session *session;
	char *name;
	gboolean is_screen;
	GdkTexture *picture;
	/* What the picture is made of */
	GBytes *pixels;
	/* How many quarter turns to the right the picture still needs */
	guint turns;
	/* The pictures that came after the one at `since`, up to the one at `latest`, by g_get_monotonic_time */
	guint count;
	gint64 since, latest;
	guint timer;
};

G_DEFINE_FINAL_TYPE(CrimsonCameraView, crimson_camera_view, GTK_TYPE_WIDGET)

static guint started, measured;

/* Those that are on the screen, of CrimsonCameraView */
static GList *shown;
static guint telling;


static gboolean is_looked_at(CrimsonCameraView *view) {
	GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(view));

	return GTK_IS_WINDOW(root) && !gtk_window_is_suspended(GTK_WINDOW(root));
}


/* Tells the engine how large each one shows, where the largest counts */
static gboolean tell_views(gpointer data) {
	Session *session = data;
	g_autoptr(GHashTable) sizes = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
	g_auto(GVariantDict) views = G_VARIANT_DICT_INIT(NULL);
	GHashTableIter iter;
	gpointer name, size;

	telling = 0;
	for (GList *link = shown; link; link = link->next) {
		CrimsonCameraView *view = link->data;
		int scale = gtk_widget_get_scale_factor(GTK_WIDGET(view));
		guint width = (guint)(gtk_widget_get_width(GTK_WIDGET(view)) * scale);
		guint height = (guint)(gtk_widget_get_height(GTK_WIDGET(view)) * scale);
		guint *known = g_hash_table_lookup(sizes, view->name);
		if (width == 0 || height == 0 || !is_looked_at(view))
			continue;
		if (!known) {
			known = g_new0(guint, 2);
			g_hash_table_insert(sizes, view->name, known);
		}
		known[0] = MAX(known[0], width);
		known[1] = MAX(known[1], height);
	}
	g_hash_table_iter_init(&iter, sizes);
	while (g_hash_table_iter_next(&iter, &name, &size))
		g_variant_dict_insert(&views, name, "(uu)", ((guint *)size)[0], ((guint *)size)[1]);
	engine_send(session->engine, g_variant_new_parsed("{'command': <'set-views'>, 'views': <%@a{sv}>}",
		g_variant_dict_end(&views)));
	return G_SOURCE_REMOVE;
}


static void note_change(CrimsonCameraView *view) {
	if (!telling)
		telling = g_idle_add(tell_views, view->session);
}


static void count_picture(CrimsonCameraView *view) {
	view->latest = g_get_monotonic_time();
	if (view->since)
		view->count++;
	else
		view->since = view->latest;
}


static gboolean tell_rate(gpointer data) {
	CrimsonCameraView *view = data;
	gint64 now = g_get_monotonic_time();

	if (view->count) {
		double seconds = (double)(view->latest - view->since) / G_TIME_SPAN_SECOND;
		g_signal_emit(view, measured, 0, (guint)round(view->count / seconds));
		view->since = view->latest;
		view->count = 0;
	} else if (view->picture && now - view->latest > G_TIME_SPAN_SECOND) {
		g_signal_emit(view, measured, 0, 0);
		view->since = 0;
	}
	return G_SOURCE_CONTINUE;
}


static void crimson_camera_view_map(GtkWidget *widget) {
	CRIMSON_CAMERA_VIEW(widget)->timer = g_timeout_add_seconds(1, tell_rate, widget);
	shown = g_list_prepend(shown, widget);
	g_signal_connect_object(gtk_widget_get_root(widget), "notify::suspended", G_CALLBACK(note_change), widget,
		G_CONNECT_SWAPPED);
	note_change(CRIMSON_CAMERA_VIEW(widget));
	GTK_WIDGET_CLASS(crimson_camera_view_parent_class)->map(widget);
}


static void crimson_camera_view_unmap(GtkWidget *widget) {
	CrimsonCameraView *view = CRIMSON_CAMERA_VIEW(widget);

	g_clear_handle_id(&view->timer, g_source_remove);
	view->count = 0;
	view->since = 0;
	shown = g_list_remove(shown, widget);
	g_signal_handlers_disconnect_by_data(gtk_widget_get_root(widget), widget);
	note_change(CRIMSON_CAMERA_VIEW(widget));
	GTK_WIDGET_CLASS(crimson_camera_view_parent_class)->unmap(widget);
}


static void crimson_camera_view_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
	note_change(CRIMSON_CAMERA_VIEW(widget));
}


/* The picture of a camera fills a place of nearly the same shape, and any other shows whole, such as that of an upright
 * phone */
static float fit_picture(const CrimsonCameraView *view, float picture_width, float picture_height) {
	const float LEAST_SEEN = 0.7f;
	float width = (float)gtk_widget_get_width(GTK_WIDGET(view)), height = (float)gtk_widget_get_height(GTK_WIDGET(view));
	float whole = MIN(width / picture_width, height / picture_height);
	float filling = MAX(width / picture_width, height / picture_height);

	return view->is_screen || whole / filling < LEAST_SEEN ? whole : filling;
}


static void crimson_camera_view_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
	const float QUARTER = 90;
	CrimsonCameraView *view = CRIMSON_CAMERA_VIEW(widget);
	float width = (float)gtk_widget_get_width(widget), height = (float)gtk_widget_get_height(widget);

	if (!view->picture)
		return;
	float across = (float)gdk_texture_get_width(view->picture), down = (float)gdk_texture_get_height(view->picture);
	gboolean is_on_side = view->turns % 2 == 1;
	float scale = fit_picture(view, is_on_side ? down : across, is_on_side ? across : down);
	gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT(width / 2, height / 2));
	if (g_str_equal(view->name, OWN_CAMERA))
		gtk_snapshot_scale(snapshot, -1, 1);
	gtk_snapshot_rotate(snapshot, QUARTER * (float)view->turns);
	gtk_snapshot_scale(snapshot, scale, scale);
	gtk_snapshot_append_scaled_texture(snapshot, view->picture, GSK_SCALING_FILTER_TRILINEAR,
		&GRAPHENE_RECT_INIT(-across / 2, -down / 2, across, down));
}


static void crimson_camera_view_finalize(GObject *object) {
	CrimsonCameraView *view = CRIMSON_CAMERA_VIEW(object);

	g_free(view->name);
	g_clear_object(&view->picture);
	g_clear_pointer(&view->pixels, g_bytes_unref);
	G_OBJECT_CLASS(crimson_camera_view_parent_class)->finalize(object);
}


static void crimson_camera_view_class_init(CrimsonCameraViewClass *class) {
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(class);

	widget_class->map = crimson_camera_view_map;
	widget_class->unmap = crimson_camera_view_unmap;
	widget_class->size_allocate = crimson_camera_view_size_allocate;
	widget_class->snapshot = crimson_camera_view_snapshot;
	G_OBJECT_CLASS(class)->finalize = crimson_camera_view_finalize;
	gtk_widget_class_set_css_name(widget_class, "camera-view");
	started = g_signal_new("started", CRIMSON_TYPE_CAMERA_VIEW, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
	measured = g_signal_new("measured", CRIMSON_TYPE_CAMERA_VIEW, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
		G_TYPE_UINT);
}


static void crimson_camera_view_init(CrimsonCameraView *view) {
	gtk_widget_set_overflow(GTK_WIDGET(view), GTK_OVERFLOW_HIDDEN);
}


GtkWidget *create_camera_view(Session *session, const char *name, gboolean is_screen) {
	CrimsonCameraView *view = g_object_new(CRIMSON_TYPE_CAMERA_VIEW, NULL);

	view->session = session;
	view->name = g_strdup(name);
	view->is_screen = is_screen;
	return GTK_WIDGET(view);
}


/* A shared screen with this window on it is filmed anew each time the window draws, and would never come to rest */
static gboolean shows_already(const CrimsonCameraView *view, GdkTexture *picture, GBytes *pixels, guint turns) {
	return view->picture && view->turns == turns && gdk_texture_get_width(view->picture) == gdk_texture_get_width(picture)
		&& g_bytes_equal(view->pixels, pixels);
}


void apply_picture(Session *session, GVariantDict *event) {
	const gsize PIXEL = 4;
	g_autofree char *name = read_text(event, "name");
	guint width, height, turns;
	g_autoptr(GBytes) pixels = voice_take_picture(session->engine, name, &width, &height, &turns);

	/* It went out of sight meanwhile */
	if (!pixels)
		return;
	g_autoptr(GdkTexture) picture = gdk_memory_texture_new((int)width, (int)height, GDK_MEMORY_R8G8B8X8, pixels, width * PIXEL);
	for (GList *link = shown; link; link = link->next) {
		CrimsonCameraView *view = link->data;
		if (!g_str_equal(view->name, name))
			continue;
		count_picture(view);
		if (shows_already(view, picture, pixels, turns))
			continue;
		gboolean is_first = !view->picture;
		g_set_object(&view->picture, picture);
		g_clear_pointer(&view->pixels, g_bytes_unref);
		view->pixels = g_bytes_ref(pixels);
		view->turns = turns;
		gtk_widget_queue_draw(GTK_WIDGET(view));
		if (is_first)
			g_signal_emit(view, started, 0);
	}
}
