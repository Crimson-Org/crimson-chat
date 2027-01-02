#include "voice/camera.h"
#include "voice/film.h"
#include "voice/media-devices.h"

/* As large as the others get it, and as often */
#define MOST_WIDTH 1280
#define MOST_HEIGHT 720
#define PICTURES_PER_SECOND 30
#define JPEG "image/jpeg"

static struct {
	Session *session;
	guint users;
	/* NULL while nobody uses it, and while it is missing or failed */
	Film *film;
	GstDevice *device;
	/* How many formats it offers, and how many of them did not work */
	guint formats, tried;
	guint report, retry;
	CameraState state;
} camera;


static gboolean report_camera(gpointer data) {
	camera.report = 0;
	report_call(camera.session);
	return G_SOURCE_REMOVE;
}


static void set_state(CameraState state) {
	camera.state = state;
	if (!camera.report)
		camera.report = g_idle_add(report_camera, NULL);
}


/* Keeps the device, to try the same one again */
static void stop_film(void) {
	g_clear_handle_id(&camera.retry, g_source_remove);
	g_clear_pointer(&camera.film, close_film);
}


static void stop_camera(void) {
	stop_film();
	g_clear_object(&camera.device);
}


static void start_camera(void);


static gboolean retry_camera(gpointer data) {
	camera.retry = 0;
	start_camera();
	return G_SOURCE_REMOVE;
}


/* Some cameras offer what they or the decoder cannot do, so each format gets a try. When none works, another app most
 * often has the camera, and it starts once that app lets go of it */
static void fail_camera(gpointer data) {
	const guint RETRY_MILLISECONDS = 2000;
	gboolean is_last = camera.tried + 1 >= camera.formats;

	stop_film();
	camera.tried = is_last ? 0 : camera.tried + 1;
	camera.retry = g_timeout_add(is_last ? RETRY_MILLISECONDS : 0, retry_camera, NULL);
	if (is_last)
		set_state(CAMERA_FAILED);
}


static void follow_first_picture(gpointer data) {
	set_state(CAMERA_RUNNING);
}


/* How much of it the others would see, where the smaller of two that are both large enough takes less work */
static double rate_format(const GstStructure *format) {
	int width = 0, height = 0, count = 0, each = 1;

	gst_structure_get_int(format, "width", &width);
	gst_structure_get_int(format, "height", &height);
	gst_structure_get_fraction(format, "framerate", &count, &each);
	double area = (double)width * height;
	double seen = MIN(area, MOST_WIDTH * MOST_HEIGHT) * MIN((double)count / each, PICTURES_PER_SECOND);
	/* Each only tells two apart that are equal before it */
	return seen - area / 1000 - gst_structure_has_name(format, JPEG);
}


/* A camera may give its colors in another way than it offers, so only what picks the format counts */
static GstCaps *name_format(const GstStructure *format) {
	static const char *const FIELDS[] = {"format", "width", "height", "framerate"};
	GstCaps *named = gst_caps_new_empty_simple(gst_structure_get_name(format));

	for (guint index = 0; index < G_N_ELEMENTS(FIELDS); index++) {
		if (gst_structure_has_field(format, FIELDS[index]))
			gst_caps_set_value(named, FIELDS[index], gst_structure_get_value(format, FIELDS[index]));
	}
	return named;
}


/* What the pixels are, such as YUY2, or JPEG */
static const char *name_kind(const GstStructure *format) {
	const char *pixels = gst_structure_get_string(format, "format");

	return pixels ? pixels : gst_structure_get_name(format);
}


static gboolean is_same_kind(gconstpointer format, gconstpointer other) {
	return g_str_equal(name_kind(format), name_kind(other));
}


static int compare_formats(gconstpointer first, gconstpointer second) {
	double lead = rate_format(second) - rate_format(first);

	return lead > 0 ? 1 : lead < 0 ? -1 : 0;
}


static gboolean is_readable(const GstStructure *format, const GstCapsFeatures *features) {
	return gst_caps_features_is_equal(features, GST_CAPS_FEATURES_MEMORY_SYSTEM_MEMORY)
		&& (gst_structure_has_name(format, "video/x-raw") || gst_structure_has_name(format, JPEG));
}


/* The best of each kind that the camera offers, as GstStructure with the best first. Many cameras are only quick enough at
 * this size when they send JPEG */
static GPtrArray *list_formats(GstDevice *device) {
	g_autoptr(GstCaps) offered = gst_device_get_caps(device);
	GPtrArray *formats = g_ptr_array_new_with_free_func((GDestroyNotify)gst_structure_free);

	for (guint index = 0; offered && index < gst_caps_get_size(offered); index++) {
		const GstStructure *each = gst_caps_get_structure(offered, index);
		guint known;
		if (!is_readable(each, gst_caps_get_features(offered, index)))
			continue;
		GstStructure *format = gst_structure_copy(each);
		gst_structure_fixate_field_nearest_int(format, "width", MOST_WIDTH);
		gst_structure_fixate_field_nearest_int(format, "height", MOST_HEIGHT);
		gst_structure_fixate_field_nearest_fraction(format, "framerate", PICTURES_PER_SECOND, 1);
		gst_structure_fixate(format);
		if (g_ptr_array_find_with_equal_func(formats, format, is_same_kind, &known)) {
			gboolean is_better = compare_formats(format, formats->pdata[known]) < 0;
			g_ptr_array_add(formats, format);
			/* The last one takes the place of the one that goes */
			g_ptr_array_remove_index_fast(formats, is_better ? known : formats->len - 1);
		} else {
			g_ptr_array_add(formats, format);
		}
	}
	g_ptr_array_sort_values(formats, compare_formats);
	return formats;
}


static void start_camera(void) {
	g_autoptr(GPtrArray) formats = list_formats(camera.device);
	GstElement *source = camera.tried < formats->len ? gst_device_create_element(camera.device, NULL) : NULL;

	camera.formats = formats->len;
	if (source) {
		const GstStructure *picked = formats->pdata[camera.tried];
		g_autoptr(GstCaps) format = name_format(picked);
		camera.film = open_film(camera.session->engine, &(FilmPlan){
			.source = source,
			.format = format,
			.step = gst_structure_has_name(picked, JPEG) ? "jpegdec" : NULL,
			.most_width = MOST_WIDTH,
			.most_height = MOST_HEIGHT,
			.started = follow_first_picture,
			.ended = fail_camera,
		});
	}
	if (!camera.film) {
		fail_camera(NULL);
		return;
	}
	/* One that failed shows as such until it works */
	if (camera.state != CAMERA_FAILED)
		set_state(CAMERA_STARTING);
}


static void start_picked(void) {
	camera.device = find_camera();
	camera.tried = 0;
	camera.state = CAMERA_CLOSED;
	if (camera.device)
		start_camera();
	else
		set_state(CAMERA_MISSING);
}


void move_camera(void) {
	if (camera.users == 0)
		return;
	stop_camera();
	start_picked();
}


/* One that just came may be the first. Nobody moves to another by themselves when theirs is gone, since that one may look
 * somewhere else */
static void follow_list(GListModel *cameras, guint position, guint removed, guint added, gpointer data) {
	if (camera.state != CAMERA_RUNNING && added > 0)
		move_camera();
}


void open_camera(Session *session) {
	if (camera.users++ > 0)
		return;
	camera.session = session;
	g_signal_connect(get_media_devices(MEDIA_CAMERA), "items-changed", G_CALLBACK(follow_list), &camera);
	start_picked();
}


void close_camera(void) {
	if (--camera.users > 0)
		return;
	g_signal_handlers_disconnect_by_data(get_media_devices(MEDIA_CAMERA), &camera);
	stop_camera();
	camera.state = CAMERA_CLOSED;
}


CameraState get_camera_state(void) {
	return camera.state;
}
