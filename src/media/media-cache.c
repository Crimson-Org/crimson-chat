#include <adwaita.h>

#include "common/widgets/avatar-picture.h"
#include "media/animation.h"
#include "media/media-cache.h"
#include "media/media-probe.h"
#include "session/engine.h"

/* The request a picture shows now, which changes as the list reuses its rows */
#define PICTURE_REQUEST "media-request"
#define FAILURE_FOLLOWER "media-failure"

struct MediaCache {
	Session *session;
	/* Request to a GdkPaintable, still or moving, or to NULL while it loads or after it failed */
	GHashTable *pictures;
	/* How much the pictures take, about */
	gsize bytes;
	/* Request to a GPtrArray of the pictures waiting for it */
	GHashTable *waiting;
	/* The pictures whose request could not load */
	GHashTable *failed;
	/* Of BytesWaiter */
	GPtrArray *bytes_waiters;
	/* Counts the clears, so a picture decoded for a chat left since is dropped */
	guint generation;
};

typedef struct {
	void (*failed)(GtkWidget *picture, gpointer data);
	gpointer data;
} FailureFollower;

/* Someone who waits for bytes rather than a picture */
typedef struct {
	char *request;
	void (*loaded)(GBytes *bytes, gpointer data);
	gpointer data;
} BytesWaiter;

typedef struct {
	MediaCache *cache;
	char *request;
	GBytes *bytes;
	guint generation;
} Decoding;


/* A picture still loading has nothing to show yet */
static void unref_paintable(gpointer paintable) {
	g_clear_object(&paintable);
}


static void free_bytes_waiter(gpointer data) {
	BytesWaiter *waiter = data;

	g_free(waiter->request);
	g_free(waiter);
}


MediaCache *create_media_cache(Session *session) {
	MediaCache *cache = g_new0(MediaCache, 1);

	cache->session = session;
	cache->pictures = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, unref_paintable);
	cache->waiting = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
	cache->failed = g_hash_table_new_full(NULL, NULL, g_object_unref, NULL);
	cache->bytes_waiters = g_ptr_array_new_with_free_func(free_bytes_waiter);
	return cache;
}


void load_bytes(MediaCache *cache, const char *request, void (*loaded)(GBytes *bytes, gpointer data), gpointer data) {
	BytesWaiter *waiter = g_new(BytesWaiter, 1);

	*waiter = (BytesWaiter){g_strdup(request), loaded, data};
	g_ptr_array_add(cache->bytes_waiters, waiter);
	load_media(cache->session, request);
}


void cancel_bytes(MediaCache *cache, gpointer data) {
	for (guint index = cache->bytes_waiters->len; index > 0; index--) {
		BytesWaiter *waiter = g_ptr_array_index(cache->bytes_waiters, index - 1);
		if (waiter->data == data)
			g_ptr_array_remove_index(cache->bytes_waiters, index - 1);
	}
}


/* Whoever gets the bytes may ask for others at once, so each leaves the list first */
static void hand_over_bytes(MediaCache *cache, const char *request, GBytes *bytes) {
	for (guint index = cache->bytes_waiters->len; index > 0; index--) {
		BytesWaiter *waiter = index <= cache->bytes_waiters->len ? g_ptr_array_index(cache->bytes_waiters, index - 1) : NULL;
		if (!waiter || !g_str_equal(waiter->request, request))
			continue;
		g_ptr_array_steal_index(cache->bytes_waiters, index - 1);
		waiter->loaded(bytes, waiter->data);
		free_bytes_waiter(waiter);
	}
}


static void show_paintable(GtkWidget *widget, GdkPaintable *paintable) {
	if (ADW_IS_AVATAR(widget))
		show_avatar_picture(ADW_AVATAR(widget), paintable);
	else if (GTK_IS_IMAGE(widget))
		gtk_image_set_from_paintable(GTK_IMAGE(widget), paintable);
	else
		gtk_picture_set_paintable(GTK_PICTURE(widget), paintable);
}


static gboolean has_loaded(gpointer request, gpointer paintable, gpointer data) {
	return paintable != NULL;
}


/* An animation holds the frame it shows, the next one and the one it builds them from */
static gsize measure_paintable(GdkPaintable *paintable) {
	const gsize PIXEL_SIZE = 4, FRAMES = 3;
	gsize pixels = (gsize)gdk_paintable_get_intrinsic_width(paintable)
		* (gsize)gdk_paintable_get_intrinsic_height(paintable);

	return pixels * PIXEL_SIZE * (CRIMSON_IS_ANIMATION(paintable) ? FRAMES : 1);
}


/* The widgets on screen keep what they show, so only pictures out of sight load again */
static void keep_paintable(MediaCache *cache, const char *request, GdkPaintable *paintable) {
	const gsize MOST_BYTES = 256 * 1024 * 1024;

	cache->bytes += measure_paintable(paintable);
	if (cache->bytes > MOST_BYTES) {
		g_hash_table_foreach_remove(cache->pictures, has_loaded, NULL);
		cache->bytes = measure_paintable(paintable);
	}
	g_hash_table_insert(cache->pictures, g_strdup(request), g_object_ref(paintable));
}


static void hand_over_paintable(MediaCache *cache, const char *request, GdkPaintable *paintable) {
	GPtrArray *pictures = g_hash_table_lookup(cache->waiting, request);

	for (guint index = 0; pictures && index < pictures->len; index++) {
		GtkWidget *picture = g_ptr_array_index(pictures, index);
		if (g_strcmp0(g_object_get_data(G_OBJECT(picture), PICTURE_REQUEST), request) == 0)
			show_paintable(picture, paintable);
	}
	g_hash_table_remove(cache->waiting, request);
}


static void wait_for_picture(MediaCache *cache, GtkWidget *picture, const char *request) {
	GPtrArray *pictures = g_hash_table_lookup(cache->waiting, request);
	if (!pictures) {
		pictures = g_ptr_array_new_with_free_func(g_object_unref);
		g_hash_table_insert(cache->waiting, g_strdup(request), pictures);
	}
	if (!g_ptr_array_find(pictures, picture, NULL))
		g_ptr_array_add(pictures, g_object_ref(picture));
	if (!g_hash_table_contains(cache->pictures, request)) {
		g_hash_table_insert(cache->pictures, g_strdup(request), NULL);
		load_media(cache->session, request);
	}
}


void show_cached_media(MediaCache *cache, GtkWidget *picture, const char *request) {
	GdkPaintable *paintable = g_hash_table_lookup(cache->pictures, request);

	g_object_set_data_full(G_OBJECT(picture), PICTURE_REQUEST, g_strdup(request), g_free);
	g_hash_table_remove(cache->failed, picture);
	show_paintable(picture, paintable);
	if (request[0] && !paintable)
		wait_for_picture(cache, picture, request);
}


void load_failed_pictures(MediaCache *cache) {
	g_autoptr(GPtrArray) pictures = g_hash_table_steal_all_keys(cache->failed);

	for (guint index = 0; index < pictures->len; index++) {
		GtkWidget *picture = g_ptr_array_index(pictures, index);
		/* One out of sight loads when it shows again */
		if (gtk_widget_get_root(picture))
			wait_for_picture(cache, picture, g_object_get_data(G_OBJECT(picture), PICTURE_REQUEST));
	}
}


gboolean show_media_over(MediaCache *cache, GtkWidget *picture, const char *request, const char *smaller) {
	GdkPaintable *small_paintable = g_hash_table_lookup(cache->pictures, smaller);

	show_cached_media(cache, picture, request);
	if (g_hash_table_lookup(cache->pictures, request))
		return TRUE;
	if (small_paintable)
		show_paintable(picture, small_paintable);
	return FALSE;
}


void follow_media_failure(GtkWidget *picture, void (*failed)(GtkWidget *picture, gpointer data), gpointer data) {
	FailureFollower *follower = g_new(FailureFollower, 1);

	*follower = (FailureFollower){failed, data};
	g_object_set_data_full(G_OBJECT(picture), FAILURE_FOLLOWER, follower, g_free);
}


/* A picture that did not load or decode is asked for again the next time a row shows it, or the server is back */
static void forget_request(MediaCache *cache, const char *request) {
	GPtrArray *pictures = g_hash_table_lookup(cache->waiting, request);

	for (guint index = 0; pictures && index < pictures->len; index++) {
		GtkWidget *picture = g_ptr_array_index(pictures, index);
		FailureFollower *follower = g_object_get_data(G_OBJECT(picture), FAILURE_FOLLOWER);
		if (g_strcmp0(g_object_get_data(G_OBJECT(picture), PICTURE_REQUEST), request) != 0)
			continue;
		g_hash_table_add(cache->failed, g_object_ref(picture));
		if (follower)
			follower->failed(picture, follower->data);
	}
	g_hash_table_remove(cache->pictures, request);
	g_hash_table_remove(cache->waiting, request);
}


/* GTK reads a picture as it lies in the file, while GdkPixbuf also reads how to turn it */
static GdkPaintable *read_turned(GBytes *bytes, GError **error) {
	g_autoptr(GInputStream) stream = g_memory_input_stream_new_from_bytes(bytes);
	g_autoptr(GdkPixbuf) whole = gdk_pixbuf_new_from_stream(stream, NULL, error);
	g_autoptr(GdkPixbuf) turned = whole ? gdk_pixbuf_apply_embedded_orientation(whole) : NULL;

	return turned ? GDK_PAINTABLE(make_texture(turned)) : NULL;
}


static GdkPaintable *read_picture(GBytes *bytes, gboolean stands_still, GError **error) {
	PictureKind kind = picture_inspect(bytes);

	if (kind == PICTURE_TOO_LARGE) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "it has too many pixels");
		return NULL;
	}
	if (kind == PICTURE_TURNED)
		return read_turned(bytes, error);
	GdkPaintable *moving = stands_still ? NULL : crimson_animation_new(bytes);
	return moving ? moving : (GdkPaintable *)gdk_texture_new_from_bytes(bytes, error);
}


static void decode_in_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable) {
	GError *error = NULL;
	Decoding *decoding = data;
	GdkPaintable *paintable = read_picture(decoding->bytes, picture_is_scaled(decoding->request), &error);

	if (paintable)
		g_task_return_pointer(task, paintable, g_object_unref);
	else
		g_task_return_error(task, error);
}


static void free_decoding(gpointer data) {
	Decoding *decoding = data;
	g_free(decoding->request);
	g_bytes_unref(decoding->bytes);
	g_free(decoding);
}


static void finish_decoding(GObject *source, GAsyncResult *result, gpointer data) {
	Decoding *decoding = g_task_get_task_data(G_TASK(result));
	g_autoptr(GError) error = NULL;
	g_autoptr(GdkPaintable) paintable = g_task_propagate_pointer(G_TASK(result), &error);

	if (error)
		g_message("a picture could not be read: %s", error->message);
	if (decoding->generation != decoding->cache->generation)
		return;
	if (!paintable) {
		forget_request(decoding->cache, decoding->request);
		return;
	}
	keep_paintable(decoding->cache, decoding->request, paintable);
	hand_over_paintable(decoding->cache, decoding->request, paintable);
}


void receive_media(MediaCache *cache, const char *request, GBytes *bytes) {
	hand_over_bytes(cache, request, bytes);
	if (!g_hash_table_contains(cache->pictures, request) || g_hash_table_lookup(cache->pictures, request))
		return;
	if (!bytes) {
		forget_request(cache, request);
		return;
	}
	Decoding *decoding = g_new(Decoding, 1);
	*decoding = (Decoding){cache, g_strdup(request), g_bytes_ref(bytes), cache->generation};
	g_autoptr(GTask) task = g_task_new(NULL, NULL, finish_decoding, NULL);
	g_task_set_task_data(task, decoding, free_decoding);
	g_task_run_in_thread(task, decode_in_thread);
}


void clear_media_cache(MediaCache *cache) {
	cache->generation++;
	cache->bytes = 0;
	g_hash_table_remove_all(cache->pictures);
	g_hash_table_remove_all(cache->waiting);
	g_hash_table_remove_all(cache->failed);
}


GtkWidget *create_icon_picture(MediaCache *cache, const char *request) {
	const int SIZE = 22;
	GtkWidget *overlay = gtk_overlay_new(), *picture = gtk_picture_new();

	gtk_widget_set_size_request(overlay, SIZE, SIZE);
	gtk_widget_set_halign(overlay, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), picture);
	show_cached_media(cache, picture, request);
	return overlay;
}
