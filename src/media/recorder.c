#include <math.h>

#include <gst/gst.h>

#include "media/recorder.h"

struct Recorder {
	GstElement *pipeline;
	guint watch;
	const RecorderEvents *events;
	gpointer data;
};


/* The level element tells the peak of each channel in decibels, where 0 is the loudest */
static double read_loudness(const GstStructure *structure) {
	const double DECIBELS_PER_TENFOLD = 20;
	const GValue *peaks = gst_structure_get_value(structure, "peak");

	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	const GValueArray *channels = peaks ? g_value_get_boxed(peaks) : NULL;
	const GValue *peak = channels && channels->n_values > 0 ? &channels->values[0] : NULL;
	G_GNUC_END_IGNORE_DEPRECATIONS
	return peak ? pow(10, g_value_get_double(peak) / DECIBELS_PER_TENFOLD) : 0;
}


static void log_failure(GstMessage *message) {
	g_autoptr(GError) error = NULL;

	gst_message_parse_error(message, &error, NULL);
	g_message("the recording failed: %s", error->message);
}


/* The events may free the recorder, so each comes last */
static gboolean follow_pipeline(GstBus *bus, GstMessage *message, gpointer data) {
	Recorder *recorder = data;

	switch (GST_MESSAGE_TYPE(message)) {
	case GST_MESSAGE_ELEMENT:
		if (gst_message_has_name(message, "level"))
			recorder->events->heard(read_loudness(gst_message_get_structure(message)), recorder->data);
		break;
	case GST_MESSAGE_EOS:
		recorder->events->finished(recorder->data);
		break;
	case GST_MESSAGE_ERROR:
		log_failure(message);
		recorder->events->failed(recorder->data);
		break;
	default:
		break;
	}
	return G_SOURCE_CONTINUE;
}


Recorder *start_recording(const char *path, const RecorderEvents *events, gpointer data) {
	g_autoptr(GError) error = NULL;

	if (!gst_init_check(NULL, NULL, &error)) {
		g_warning("recording is not available: %s", error->message);
		return NULL;
	}
	GstElement *pipeline = gst_parse_launch("autoaudiosrc ! audioconvert ! audioresample ! audio/x-raw,channels=1 "
		"! level interval=50000000 ! opusenc audio-type=voice bitrate=32000 ! oggmux ! filesink name=file", &error);
	if (error) {
		g_warning("recording is not available: %s", error->message);
		g_clear_pointer(&pipeline, gst_object_unref);
		return NULL;
	}
	g_autoptr(GstElement) file = gst_bin_get_by_name(GST_BIN(pipeline), "file");
	g_autoptr(GstBus) bus = gst_element_get_bus(pipeline);
	Recorder *recorder = g_new0(Recorder, 1);

	g_object_set(file, "location", path, NULL);
	*recorder = (Recorder){pipeline, gst_bus_add_watch(bus, follow_pipeline, recorder), events, data};
	/* A failure to start also arrives as an error on the bus */
	gst_element_set_state(pipeline, GST_STATE_PLAYING);
	return recorder;
}


void finish_recording(Recorder *recorder) {
	gst_element_send_event(recorder->pipeline, gst_event_new_eos());
}


void free_recorder(Recorder *recorder) {
	g_source_remove(recorder->watch);
	gst_element_set_state(recorder->pipeline, GST_STATE_NULL);
	gst_object_unref(recorder->pipeline);
	g_free(recorder);
}
