#include <math.h>

#include <gst/controller/controller.h>
#include <gst/audio/audio.h>
#include <gst/gst.h>

#include "app/preferences.h"
#include "media/recorder.h"
#include "session/engine.h"
#include "voice/media-devices.h"

/* What the cleaner takes */
#define CLEANABLE "audio/x-raw,format=" GST_AUDIO_NE(S16) ",layout=interleaved,channels=1,rate=" G_STRINGIFY(VOICE_RATE)
/* How much of the newest sound waits before it is written, since a mouse button clicks before the app hears of it */
#define HELD_BACK (150 * GST_MSECOND)

struct Recorder {
	GstElement *pipeline;
	/* How strong the sound is along the way, from 0 to 1 */
	GstTimedValueControlSource *strength;
	guint watch;
	gboolean is_finishing;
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


/* A microphone may take a while to start, so the first sound tells where the recording begins */
static GstPadProbeReturn fade_in(GstPad *pad, GstPadProbeInfo *info, gpointer strength) {
	const GstClockTime FADE = RECORDER_FADE * GST_MSECOND;
	GstClockTime start = GST_BUFFER_PTS(GST_PAD_PROBE_INFO_BUFFER(info));

	gst_timed_value_control_source_set(strength, start, 0);
	gst_timed_value_control_source_set(strength, start + FADE / 2, 0);
	gst_timed_value_control_source_set(strength, start + FADE, 1);
	return GST_PAD_PROBE_REMOVE;
}


static GstTimedValueControlSource *control_volume(GstElement *pipeline) {
	g_autoptr(GstElement) volume = gst_bin_get_by_name(GST_BIN(pipeline), "volume");
	g_autoptr(GstPad) entry = gst_element_get_static_pad(volume, "sink");
	GstControlSource *strength = gst_interpolation_control_source_new();

	g_object_set(strength, "mode", GST_INTERPOLATION_MODE_LINEAR, NULL);
	gst_object_add_control_binding(GST_OBJECT(volume),
		gst_direct_control_binding_new_absolute(GST_OBJECT(volume), "volume", strength));
	gst_pad_add_probe(entry, GST_PAD_PROBE_TYPE_BUFFER, fade_in, gst_object_ref(strength), gst_object_unref);
	return GST_TIMED_VALUE_CONTROL_SOURCE(strength);
}


/* Runs on the thread of the microphone */
static GstPadProbeReturn clean_voice(GstPad *pad, GstPadProbeInfo *info, gpointer cleaner) {
	GstBuffer *buffer = gst_buffer_make_writable(GST_PAD_PROBE_INFO_BUFFER(info));
	GstMapInfo sound;

	GST_PAD_PROBE_INFO_DATA(info) = buffer;
	if (gst_buffer_map(buffer, &sound, GST_MAP_READWRITE)) {
		message_cleaner_clean(cleaner, (gint16 *)sound.data, sound.size / sizeof(gint16));
		gst_buffer_unmap(buffer, &sound);
	}
	return GST_PAD_PROBE_OK;
}


/* Before the user hears of how loud it is, and with the same choices as in a voice chat */
static void add_cleaner(GstElement *held) {
	const Preferences *preferences = get_preferences();
	g_autoptr(GstPad) entry = gst_element_get_static_pad(held, "sink");

	if (preferences->removes_noise || preferences->evens_voice)
		gst_pad_add_probe(entry, GST_PAD_PROBE_TYPE_BUFFER, clean_voice,
			message_cleaner_new(preferences->removes_noise, preferences->evens_voice), (GDestroyNotify)message_cleaner_free);
}


Recorder *start_recording(const char *path, const RecorderEvents *events, gpointer data) {
	g_autoptr(GError) error = NULL;

	if (!gst_init_check(NULL, NULL, &error)) {
		g_warning("recording is not available: %s", error->message);
		return NULL;
	}
	GstElement *pipeline = gst_parse_launch("pulsesrc name=microphone ! audioconvert ! audioresample ! " CLEANABLE " "
		"! queue name=held max-size-buffers=0 max-size-bytes=0 ! volume name=volume ! level name=level "
		"! opusenc audio-type=voice bitrate=32000 ! oggmux ! filesink name=file", &error);
	if (error) {
		g_warning("recording is not available: %s", error->message);
		g_clear_pointer(&pipeline, gst_object_unref);
		return NULL;
	}
	g_autoptr(GstElement) microphone = gst_bin_get_by_name(GST_BIN(pipeline), "microphone");
	g_autoptr(GstElement) file = gst_bin_get_by_name(GST_BIN(pipeline), "file");
	g_autoptr(GstElement) held = gst_bin_get_by_name(GST_BIN(pipeline), "held");
	g_autoptr(GstElement) level = gst_bin_get_by_name(GST_BIN(pipeline), "level");
	g_autoptr(GstBus) bus = gst_element_get_bus(pipeline);
	Recorder *recorder = g_new0(Recorder, 1);

	g_object_set(microphone, "device", find_media_device(MEDIA_MICROPHONE), NULL);
	g_object_set(file, "location", path, NULL);
	g_object_set(held, "min-threshold-time", HELD_BACK, NULL);
	g_object_set(level, "interval", RECORDER_INTERVAL * GST_MSECOND, NULL);
	add_cleaner(held);
	*recorder = (Recorder){pipeline, control_volume(pipeline), gst_bus_add_watch(bus, follow_pipeline, recorder), FALSE,
		events, data};
	/* A failure to start also arrives as an error on the bus */
	gst_element_set_state(pipeline, GST_STATE_PLAYING);
	return recorder;
}


void finish_recording(Recorder *recorder) {
	const GstClockTime FADE = 20 * GST_MSECOND;
	GstClockTime end = gst_element_get_current_running_time(recorder->pipeline) - HELD_BACK;

	if (recorder->is_finishing)
		return;
	recorder->is_finishing = TRUE;
	gst_timed_value_control_source_set(recorder->strength, end, 1);
	gst_timed_value_control_source_set(recorder->strength, end + FADE, 0);
	gst_element_send_event(recorder->pipeline, gst_event_new_eos());
}


void free_recorder(Recorder *recorder) {
	g_source_remove(recorder->watch);
	gst_element_set_state(recorder->pipeline, GST_STATE_NULL);
	gst_object_unref(recorder->pipeline);
	gst_object_unref(recorder->strength);
	g_free(recorder);
}
