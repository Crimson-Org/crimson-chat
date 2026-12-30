#include "media/animation.h"
#include "session/engine.h"

struct _CrimsonAnimation {
	GObject parent_instance;
	/* Used by one thread at a time, since the next frame is only read once the last one shows */
	Animation *frames;
	GdkTexture *shown, *next;
	guint shown_milliseconds, next_milliseconds;
	/* When the next frame takes over */
	gint64 due;
	gboolean is_advancing;
};

/* The ones drawn since all of them rest, or NULL while they move */
static GHashTable *resting;

static void implement_paintable(GdkPaintableInterface *paintable);

G_DEFINE_FINAL_TYPE_WITH_CODE(CrimsonAnimation, crimson_animation, G_TYPE_OBJECT,
	G_IMPLEMENT_INTERFACE(GDK_TYPE_PAINTABLE, implement_paintable))


static GdkTexture *read_frame(Animation *frames, guint *milliseconds) {
	const gsize PIXEL_SIZE = 4;
	guint width, height;
	g_autoptr(GBytes) pixels = animation_read_next(frames, &width, &height, milliseconds);

	return pixels ? gdk_memory_texture_new((int)width, (int)height, GDK_MEMORY_R8G8B8A8, pixels, width * PIXEL_SIZE)
		: NULL;
}


/* The next frame is asked for by drawing this one, so an animation out of sight stops here */
static gboolean show_next(gpointer data) {
	CrimsonAnimation *animation = data;

	g_set_object(&animation->shown, animation->next);
	g_clear_object(&animation->next);
	animation->shown_milliseconds = animation->next_milliseconds;
	animation->is_advancing = FALSE;
	gdk_paintable_invalidate_contents(GDK_PAINTABLE(animation));
	return G_SOURCE_REMOVE;
}


static void read_in_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable) {
	CrimsonAnimation *animation = source;

	animation->next = read_frame(animation->frames, &animation->next_milliseconds);
	g_task_return_boolean(task, animation->next != NULL);
}


static void finish_reading(GObject *source, GAsyncResult *result, gpointer data) {
	CrimsonAnimation *animation = CRIMSON_ANIMATION(source);
	gint64 left = animation->due - g_get_monotonic_time();

	/* A file that cannot be read any further stays at its last frame */
	if (g_task_propagate_boolean(G_TASK(result), NULL))
		g_timeout_add_full(G_PRIORITY_DEFAULT, (guint)(MAX(left, 0) / G_TIME_SPAN_MILLISECOND), show_next,
			g_object_ref(animation), g_object_unref);
}


/* Counts from when the frame was due rather than drawn, so the picture keeps its pace, except after a rest */
static void advance(CrimsonAnimation *animation) {
	gint64 now = g_get_monotonic_time(), length = animation->shown_milliseconds * G_TIME_SPAN_MILLISECOND;
	g_autoptr(GTask) task = g_task_new(animation, NULL, finish_reading, NULL);

	animation->is_advancing = TRUE;
	animation->due += length;
	if (animation->due - now < length / 2)
		animation->due = now + length;
	g_task_run_in_thread(task, read_in_thread);
}


static void crimson_animation_snapshot(GdkPaintable *paintable, GdkSnapshot *snapshot, double width, double height) {
	CrimsonAnimation *animation = CRIMSON_ANIMATION(paintable);

	gdk_paintable_snapshot(GDK_PAINTABLE(animation->shown), snapshot, width, height);
	if (resting)
		g_hash_table_add(resting, g_object_ref(animation));
	else if (!animation->is_advancing)
		advance(animation);
}


static GdkPaintable *crimson_animation_get_current_image(GdkPaintable *paintable) {
	return g_object_ref(GDK_PAINTABLE(CRIMSON_ANIMATION(paintable)->shown));
}


static int crimson_animation_get_intrinsic_width(GdkPaintable *paintable) {
	return gdk_texture_get_width(CRIMSON_ANIMATION(paintable)->shown);
}


static int crimson_animation_get_intrinsic_height(GdkPaintable *paintable) {
	return gdk_texture_get_height(CRIMSON_ANIMATION(paintable)->shown);
}


static GdkPaintableFlags crimson_animation_get_flags(GdkPaintable *paintable) {
	return GDK_PAINTABLE_STATIC_SIZE;
}


static void implement_paintable(GdkPaintableInterface *paintable) {
	paintable->snapshot = crimson_animation_snapshot;
	paintable->get_current_image = crimson_animation_get_current_image;
	paintable->get_intrinsic_width = crimson_animation_get_intrinsic_width;
	paintable->get_intrinsic_height = crimson_animation_get_intrinsic_height;
	paintable->get_flags = crimson_animation_get_flags;
}


static void crimson_animation_finalize(GObject *object) {
	CrimsonAnimation *animation = CRIMSON_ANIMATION(object);

	animation_free(animation->frames);
	g_clear_object(&animation->shown);
	g_clear_object(&animation->next);
	G_OBJECT_CLASS(crimson_animation_parent_class)->finalize(object);
}


static void crimson_animation_class_init(CrimsonAnimationClass *class) {
	G_OBJECT_CLASS(class)->finalize = crimson_animation_finalize;
}


static void crimson_animation_init(CrimsonAnimation *animation) {
}


GdkPaintable *crimson_animation_new(GBytes *bytes) {
	guint milliseconds;
	Animation *frames = animation_open(bytes);
	GdkTexture *shown = frames ? read_frame(frames, &milliseconds) : NULL;

	if (!shown) {
		animation_free(frames);
		return NULL;
	}
	CrimsonAnimation *animation = g_object_new(CRIMSON_TYPE_ANIMATION, NULL);
	animation->frames = frames;
	animation->shown = shown;
	animation->shown_milliseconds = milliseconds;
	return GDK_PAINTABLE(animation);
}


void rest_animations(gboolean are_resting) {
	GHashTableIter iter;
	gpointer animation;

	if (are_resting == (resting != NULL))
		return;
	if (are_resting) {
		resting = g_hash_table_new_full(NULL, NULL, g_object_unref, NULL);
		return;
	}
	g_autoptr(GHashTable) rested = g_steal_pointer(&resting);
	g_hash_table_iter_init(&iter, rested);
	while (g_hash_table_iter_next(&iter, &animation, NULL))
		gdk_paintable_invalidate_contents(GDK_PAINTABLE(animation));
}
