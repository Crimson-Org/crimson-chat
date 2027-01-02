#include <gst/app/app.h>
#include <gst/video/video.h>

#include "voice/film.h"

struct Film {
	Engine *engine;
	GstElement *pipeline;
	gboolean is_screen;
	void (*started)(gpointer data);
	void (*ended)(gpointer data);
	gpointer data;
	guint watch;
	/* Guards whether the pictures are still wanted, which the thread of the source looks at too */
	GMutex lock;
	gboolean is_closed;
	/* Only for the thread of the source */
	gboolean has_started;
};

typedef struct {
	Film *film;
	GstState state;
} StateChange;


/* Runs on the thread of the source */
static GstFlowReturn take_picture(GstAppSink *sink, gpointer data) {
	Film *film = data;
	g_autoptr(GstSample) sample = gst_app_sink_pull_sample(sink);
	GstVideoInfo info;
	GstVideoFrame frame;

	if (!sample)
		return GST_FLOW_EOS;
	if (!gst_video_info_from_caps(&info, gst_sample_get_caps(sample))
		|| !gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ))
		return GST_FLOW_ERROR;
	g_mutex_lock(&film->lock);
	if (!film->is_closed)
		voice_send_picture(film->engine, film->is_screen, (const guint8 *const *)frame.data, frame.info.stride,
			(guint)GST_VIDEO_FRAME_WIDTH(&frame), (guint)GST_VIDEO_FRAME_HEIGHT(&frame));
	g_mutex_unlock(&film->lock);
	gst_video_frame_unmap(&frame);
	if (!film->has_started)
		gst_element_post_message(GST_ELEMENT(sink),
			gst_message_new_application(GST_OBJECT(sink), gst_structure_new_empty("started")));
	film->has_started = TRUE;
	return GST_FLOW_OK;
}


static void change_state(gpointer data, gpointer nothing) {
	StateChange *change = data;
	Film *film = change->film;

	gst_element_set_state(film->pipeline, change->state);
	if (change->state == GST_STATE_NULL) {
		gst_object_unref(film->pipeline);
		g_mutex_clear(&film->lock);
		g_free(film);
	}
	g_free(change);
}


/* A camera takes a third of a second to start or stop, which would hold up the window. They wait for each other, since the
 * camera must be free before it starts again */
static void ask_for_state(Film *film, GstState state) {
	static GThreadPool *changes;
	StateChange *change = g_new(StateChange, 1);

	if (!changes)
		changes = g_thread_pool_new(change_state, NULL, 1, FALSE, NULL);
	*change = (StateChange){film, state};
	g_thread_pool_push(changes, change, NULL);
}


static gboolean follow_film(GstBus *bus, GstMessage *message, gpointer data) {
	Film *film = data;
	g_autoptr(GError) error = NULL;
	g_autofree char *details = NULL;

	switch (GST_MESSAGE_TYPE(message)) {
	case GST_MESSAGE_APPLICATION:
		film->started(film->data);
		return G_SOURCE_CONTINUE;
	case GST_MESSAGE_ERROR:
		gst_message_parse_error(message, &error, &details);
		g_message("the %s stopped: %s (%s)", film->is_screen ? "screen" : "camera", error->message, details);
		break;
	case GST_MESSAGE_EOS:
		break;
	default:
		return G_SOURCE_CONTINUE;
	}
	film->watch = 0;
	film->ended(film->data);
	return G_SOURCE_REMOVE;
}


static GstElement *create_pipeline(const FilmPlan *plan) {
	g_autoptr(GError) error = NULL;
	/* Each has square pixels, and some cameras tell a shape that no converter takes */
	g_autofree char *steps = g_strdup_printf("capsfilter name=format ! %s%s"
		"capssetter caps=video/x-raw,pixel-aspect-ratio=(fraction)1/1 ! videoconvertscale ! "
		"video/x-raw,format=I420,colorimetry=bt601,pixel-aspect-ratio=1/1,width=[1,%d],height=[1,%d] ! "
		"appsink name=pictures sync=false max-buffers=1 drop=true", plan->step ? plan->step : "",
		plan->step ? " ! " : "", plan->most_width, plan->most_height);
	GstElement *pipeline = gst_parse_launch(steps, &error);

	if (error) {
		g_warning("the pictures cannot be shown: %s", error->message);
		gst_object_unref(plan->source);
		g_clear_object(&pipeline);
		return NULL;
	}
	g_autoptr(GstElement) filter = gst_bin_get_by_name(GST_BIN(pipeline), "format");
	g_object_set(filter, "caps", plan->format, NULL);
	gst_bin_add(GST_BIN(pipeline), plan->source);
	if (!gst_element_link(plan->source, filter)) {
		g_message("the source does not give the format that it offers");
		g_clear_object(&pipeline);
	}
	return pipeline;
}


Film *open_film(Engine *engine, const FilmPlan *plan) {
	GstElement *pipeline = create_pipeline(plan);
	Film *film;

	if (!pipeline)
		return NULL;
	film = g_new0(Film, 1);
	film->engine = engine;
	film->pipeline = pipeline;
	film->is_screen = plan->is_screen;
	film->started = plan->started;
	film->ended = plan->ended;
	film->data = plan->data;
	g_mutex_init(&film->lock);
	g_autoptr(GstElement) pictures = gst_bin_get_by_name(GST_BIN(pipeline), "pictures");
	g_autoptr(GstBus) bus = gst_element_get_bus(pipeline);
	GstAppSinkCallbacks callbacks = {.new_sample = take_picture};
	gst_app_sink_set_callbacks(GST_APP_SINK(pictures), &callbacks, film, NULL);
	film->watch = gst_bus_add_watch(bus, follow_film, film);
	/* A failure to start also arrives as an error on the bus */
	ask_for_state(film, GST_STATE_PLAYING);
	return film;
}


void close_film(Film *film) {
	g_clear_handle_id(&film->watch, g_source_remove);
	g_mutex_lock(&film->lock);
	film->is_closed = TRUE;
	g_mutex_unlock(&film->lock);
	ask_for_state(film, GST_STATE_NULL);
}
