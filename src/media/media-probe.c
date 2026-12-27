#include <gst/gst.h>

#include "media/media-probe.h"

/* The largest preview that the Matrix specification names for a chat */
#define PREVIEW_WIDTH 800
#define PREVIEW_HEIGHT 600

/* A file that takes longer goes out without what it says */
#define LONGEST_WAIT (5 * GST_SECOND)


static GdkPixbuf *shrink(GdkPixbuf *whole) {
	int width = gdk_pixbuf_get_width(whole), height = gdk_pixbuf_get_height(whole);
	double scale = MIN(1.0, MIN((double)PREVIEW_WIDTH / width, (double)PREVIEW_HEIGHT / height));

	return gdk_pixbuf_scale_simple(whole, MAX(1, (int)(width * scale)), MAX(1, (int)(height * scale)),
		GDK_INTERP_BILINEAR);
}


/* Whether the camera was held sideways, as the Exif orientation that GdkPixbuf passes on tells */
static gboolean lies_on_side(GdkPixbuf *picture) {
	const gint64 FIRST_SIDEWAYS = 5;
	const char *orientation = gdk_pixbuf_get_option(picture, "orientation");

	return orientation && g_ascii_strtoll(orientation, NULL, 10) >= FIRST_SIDEWAYS;
}


/* As it lies in the file, which a loader reads faster at a smaller size */
static GdkPixbuf *read_shrunk(const char *path, int most_width, int most_height, GError **error) {
	int width = 0, height = 0;

	/* A file that is no picture has no size, and the reading then says what is wrong */
	gdk_pixbuf_get_file_info(path, &width, &height);
	if (width <= most_width && height <= most_height)
		return gdk_pixbuf_new_from_file(path, error);
	return gdk_pixbuf_new_from_file_at_scale(path, most_width, most_height, TRUE, error);
}


GdkPixbuf *read_upright_picture(const char *path, int most_width, int most_height, GError **error) {
	g_autoptr(GdkPixbuf) picture = read_shrunk(path, most_width, most_height, error);

	return picture ? gdk_pixbuf_apply_embedded_orientation(picture) : NULL;
}


GdkTexture *make_texture(GdkPixbuf *pixels) {
	gboolean has_alpha = gdk_pixbuf_get_has_alpha(pixels);
	/* The texture shares the pixels, which may be as many as fill a wall */
	g_autoptr(GBytes) bytes = g_bytes_new_with_free_func(gdk_pixbuf_read_pixels(pixels),
		gdk_pixbuf_get_byte_length(pixels), g_object_unref, g_object_ref(pixels));

	return gdk_memory_texture_new(gdk_pixbuf_get_width(pixels), gdk_pixbuf_get_height(pixels),
		has_alpha ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8, bytes, (gsize)gdk_pixbuf_get_rowstride(pixels));
}


static void probe_picture(const char *path, MediaFacts *facts) {
	g_autoptr(GError) error = NULL;
	int width = 0, height = 0;

	if (!gdk_pixbuf_get_file_info(path, &width, &height) || width <= 0 || height <= 0)
		return;
	g_autoptr(GdkPixbuf) picture = read_shrunk(path, PREVIEW_WIDTH, PREVIEW_HEIGHT, &error);
	gboolean is_sideways = picture && lies_on_side(picture);

	if (error)
		g_message("a picture to send has no preview: %s", error->message);
	facts->width = is_sideways ? height : width;
	facts->height = is_sideways ? width : height;
	facts->preview = picture ? gdk_pixbuf_apply_embedded_orientation(picture) : NULL;
}


static GdkPixbuf *read_frame(GstSample *sample) {
	const int COLORS = 3, BITS = 8;
	GstStructure *format = gst_caps_get_structure(gst_sample_get_caps(sample), 0);
	GstBuffer *buffer = gst_sample_get_buffer(sample);
	GstMapInfo map;
	int width = 0, height = 0;

	if (!gst_structure_get_int(format, "width", &width) || !gst_structure_get_int(format, "height", &height)
		|| !gst_buffer_map(buffer, &map, GST_MAP_READ))
		return NULL;
	/* GStreamer rounds each line of RGB up to whole words */
	g_autoptr(GBytes) pixels = g_bytes_new(map.data, map.size);
	gst_buffer_unmap(buffer, &map);
	return gdk_pixbuf_new_from_bytes(pixels, GDK_COLORSPACE_RGB, FALSE, BITS, width, height,
		GST_ROUND_UP_4(width * COLORS));
}


/* The first moment is often black, so this looks a little further in, as GStreamer's own snapshot example does */
static void probe_frame(GstElement *pipeline, MediaFacts *facts) {
	const gint64 PARTS = 20;
	g_autoptr(GstElement) sink = gst_bin_get_by_name(GST_BIN(pipeline), "sink");
	g_autoptr(GstSample) sample = NULL;

	gst_element_seek_simple(pipeline, GST_FORMAT_TIME, GST_SEEK_FLAG_KEY_UNIT | GST_SEEK_FLAG_FLUSH,
		facts->duration * GST_MSECOND / PARTS);
	g_signal_emit_by_name(sink, "try-pull-preroll", (guint64)LONGEST_WAIT, &sample);
	g_autoptr(GdkPixbuf) frame = sample ? read_frame(sample) : NULL;
	if (!frame)
		return;
	facts->width = gdk_pixbuf_get_width(frame);
	facts->height = gdk_pixbuf_get_height(frame);
	facts->preview = shrink(frame);
}


/* The pipeline names its source "source", and that of a video ends in a "sink" that keeps the frame */
static void probe_stream(const char *path, const char *description, gboolean is_video, MediaFacts *facts) {
	g_autoptr(GError) error = NULL;
	g_autofree char *uri = gst_init_check(NULL, NULL, &error) ? gst_filename_to_uri(path, &error) : NULL;
	GstElement *pipeline = uri ? gst_parse_launch(description, &error) : NULL;
	gint64 duration = 0;

	if (error)
		g_message("a file to send could not be looked into: %s", error->message);
	if (!pipeline)
		return;
	g_autoptr(GstElement) source = gst_bin_get_by_name(GST_BIN(pipeline), "source");
	if (source)
		g_object_set(source, "uri", uri, NULL);
	gst_element_set_state(pipeline, GST_STATE_PAUSED);
	if (!error && gst_element_get_state(pipeline, NULL, NULL, LONGEST_WAIT) == GST_STATE_CHANGE_SUCCESS) {
		if (gst_element_query_duration(pipeline, GST_FORMAT_TIME, &duration) && duration > 0)
			facts->duration = duration / GST_MSECOND;
		if (is_video)
			probe_frame(pipeline, facts);
	}
	gst_element_set_state(pipeline, GST_STATE_NULL);
	gst_object_unref(pipeline);
}


MediaFacts probe_media(const char *path, const char *mime) {
	MediaFacts facts = {0};

	if (g_str_has_prefix(mime, "image/"))
		probe_picture(path, &facts);
	else if (g_str_has_prefix(mime, "video/"))
		probe_stream(path, "uridecodebin name=source ! videoconvert ! videoscale "
			"! video/x-raw,format=RGB,pixel-aspect-ratio=1/1 ! videoflip video-direction=auto ! appsink name=sink",
			TRUE, &facts);
	else if (g_str_has_prefix(mime, "audio/"))
		probe_stream(path, "uridecodebin name=source ! audioconvert ! fakesink", FALSE, &facts);
	return facts;
}


GBytes *encode_preview(GdkPixbuf *preview, const char **mime) {
	/* A picture one can see through stays so */
	gboolean has_alpha = gdk_pixbuf_get_has_alpha(preview);
	g_autoptr(GError) error = NULL;
	char *data = NULL;
	gsize size = 0;

	*mime = has_alpha ? "image/png" : "image/jpeg";
	if (!gdk_pixbuf_save_to_buffer(preview, &data, &size, has_alpha ? "png" : "jpeg", &error, NULL)) {
		g_warning("the preview of a file to send could not be made: %s", error->message);
		return NULL;
	}
	return g_bytes_new_take(data, size);
}
