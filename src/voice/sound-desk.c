#include <gst/app/app.h>
#include <gst/audio/audio.h>
#include <gst/base/base.h>

#include "session/engine.h"
#include "voice/sound-desk.h"
#include "voice/media-devices.h"
#include "voice/sound-test.h"

#define BLOCK_SIZE (VOICE_BLOCK * sizeof(gint16))
#define BLOCK_CAPS "caps=\"audio/x-raw,format=" GST_AUDIO_NE(S16) ",layout=interleaved,channels=1,rate=" \
	G_STRINGIFY(VOICE_RATE) "\""
/* In microseconds. The usual times are ten times as long, and people who talk would wait for each other */
#define SOON "buffer-time=20000 latency-time=10000"

static const char *const PIPELINES[] = {
	[MEDIA_MICROPHONE] = "pulsesrc name=device " SOON " ! audioconvert ! audioresample ! appsink name=blocks sync=false "
		BLOCK_CAPS,
	[MEDIA_SPEAKERS] = "appsrc name=blocks format=time " BLOCK_CAPS " ! pulsesink name=device " SOON,
};

/* The way of the sound from the microphone, or to the speakers */
typedef struct {
	MediaDeviceKind kind;
	Engine *engine;
	guint users;
	/* NULL while nobody uses it, and while it waits for the next try */
	GstElement *pipeline;
	/* The name of its device, or NULL for what the computer uses */
	char *device;
	guint watch, next_try;
	/* What the microphone heard after the last whole block */
	GstAdapter *rest;
} SoundWay;

static SoundWay ways[] = {
	[MEDIA_MICROPHONE] = {.kind = MEDIA_MICROPHONE},
	[MEDIA_SPEAKERS] = {.kind = MEDIA_SPEAKERS},
};

static void open_way(SoundWay *way);


/* Runs on the thread of the microphone */
static GstFlowReturn take_sound(GstAppSink *sink, gpointer data) {
	SoundWay *way = data;
	g_autoptr(GstSample) sample = gst_app_sink_pull_sample(sink);
	gint16 block[VOICE_BLOCK];

	if (!sample)
		return GST_FLOW_EOS;
	gst_adapter_push(way->rest, gst_buffer_ref(gst_sample_get_buffer(sample)));
	while (gst_adapter_available(way->rest) >= BLOCK_SIZE) {
		gst_adapter_copy(way->rest, block, 0, BLOCK_SIZE);
		gst_adapter_flush(way->rest, BLOCK_SIZE);
		hear_for_sound_test(block);
		voice_take_microphone(way->engine, block);
	}
	return GST_FLOW_OK;
}


/* Runs on the thread of the speakers, each time they ran out */
static void give_sound(GstAppSrc *source, guint size, gpointer data) {
	SoundWay *way = data;
	gint16 *block = g_new(gint16, VOICE_BLOCK);

	voice_fill_speakers(way->engine, block);
	fill_from_sound_test(way->engine, block);
	gst_app_src_push_buffer(source, gst_buffer_new_wrapped(block, BLOCK_SIZE));
}


static void close_way(SoundWay *way) {
	g_clear_handle_id(&way->next_try, g_source_remove);
	g_clear_handle_id(&way->watch, g_source_remove);
	/* Returns once the thread of the sound has ended */
	if (way->pipeline)
		gst_element_set_state(way->pipeline, GST_STATE_NULL);
	g_clear_object(&way->pipeline);
	g_clear_object(&way->rest);
	g_clear_pointer(&way->device, g_free);
}


static gboolean try_again(gpointer way) {
	((SoundWay *)way)->next_try = 0;
	open_way(way);
	return G_SOURCE_REMOVE;
}


/* The sound server may be starting anew, or there is no device at all */
static gboolean follow_way(GstBus *bus, GstMessage *message, gpointer data) {
	const guint NEXT_TRY = 1;
	SoundWay *way = data;
	g_autoptr(GError) error = NULL;

	if (GST_MESSAGE_TYPE(message) != GST_MESSAGE_ERROR)
		return G_SOURCE_CONTINUE;
	gst_message_parse_error(message, &error, NULL);
	g_message("the sound of voice chat stopped: %s", error->message);
	close_way(way);
	way->next_try = g_timeout_add_seconds(NEXT_TRY, try_again, way);
	return G_SOURCE_CONTINUE;
}


static void connect_blocks(SoundWay *way) {
	g_autoptr(GstElement) blocks = gst_bin_get_by_name(GST_BIN(way->pipeline), "blocks");

	if (way->kind == MEDIA_MICROPHONE) {
		GstAppSinkCallbacks callbacks = {.new_sample = take_sound};
		way->rest = gst_adapter_new();
		gst_app_sink_set_callbacks(GST_APP_SINK(blocks), &callbacks, way, NULL);
	} else {
		GstAppSrcCallbacks callbacks = {.need_data = give_sound};
		gst_app_src_set_callbacks(GST_APP_SRC(blocks), &callbacks, way, NULL);
	}
}


static void open_way(SoundWay *way) {
	g_autoptr(GError) error = NULL;

	if (!gst_init_check(NULL, NULL, &error) || !(way->pipeline = gst_parse_launch(PIPELINES[way->kind], &error)) || error) {
		g_warning("voice chat has no sound: %s", error->message);
		g_clear_object(&way->pipeline);
		return;
	}
	g_autoptr(GstElement) device = gst_bin_get_by_name(GST_BIN(way->pipeline), "device");
	g_autoptr(GstBus) bus = gst_element_get_bus(way->pipeline);
	way->device = g_strdup(find_media_device(way->kind));
	g_object_set(device, "device", way->device, NULL);
	connect_blocks(way);
	way->watch = gst_bus_add_watch(bus, follow_way, way);
	/* A failure to start also arrives as an error on the bus */
	gst_element_set_state(way->pipeline, GST_STATE_PLAYING);
}


void move_sound(MediaDeviceKind kind) {
	SoundWay *way = &ways[kind];

	if (!way->pipeline || g_strcmp0(way->device, find_media_device(kind)) == 0)
		return;
	close_way(way);
	open_way(way);
}


static void follow_list(GListModel *devices, guint position, guint removed, guint added, gpointer way) {
	move_sound(((SoundWay *)way)->kind);
}


void open_sound(Session *session, MediaDeviceKind kind) {
	SoundWay *way = &ways[kind];

	if (way->users++ > 0)
		return;
	way->engine = session->engine;
	g_signal_connect(get_media_devices(kind), "items-changed", G_CALLBACK(follow_list), way);
	open_way(way);
}


void close_sound(MediaDeviceKind kind) {
	SoundWay *way = &ways[kind];

	if (--way->users > 0)
		return;
	g_signal_handlers_disconnect_by_data(get_media_devices(kind), way);
	close_way(way);
}
