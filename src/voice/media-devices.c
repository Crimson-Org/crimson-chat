#include <gst/gst.h>

#include "lang/en.h"
#include "voice/media-devices.h"

G_DEFINE_FINAL_TYPE(CrimsonMediaDevice, crimson_media_device, G_TYPE_OBJECT)

/* What the computer uses comes first, and stands for a device that is gone */
#define PLACE_OF_COMPUTER 0

static const char *const DEVICE_CLASSES[MEDIA_KINDS] = {
	[MEDIA_MICROPHONE] = "Audio/Source",
	[MEDIA_SPEAKERS] = "Audio/Sink",
	[MEDIA_CAMERA] = "Video/Source",
};
static GThread *starting;


static void finalize_device(GObject *object) {
	CrimsonMediaDevice *device = CRIMSON_MEDIA_DEVICE(object);
	g_free(device->name);
	g_free(device->title);
	g_clear_object(&device->found);
	G_OBJECT_CLASS(crimson_media_device_parent_class)->finalize(object);
}


static void crimson_media_device_class_init(CrimsonMediaDeviceClass *class) {
	G_OBJECT_CLASS(class)->finalize = finalize_device;
}


static void crimson_media_device_init(CrimsonMediaDevice *device) {
}


/* Takes over both texts */
static void add_device(GListStore *devices, char *name, char *title, GstDevice *found) {
	g_autoptr(CrimsonMediaDevice) device = g_object_new(CRIMSON_TYPE_MEDIA_DEVICE, NULL);

	device->name = name;
	device->title = title;
	g_set_object(&device->found, found);
	g_list_store_append(devices, device);
}


static guint find_place(GListStore *devices, const char *name) {
	guint count = g_list_model_get_n_items(G_LIST_MODEL(devices));

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonMediaDevice) device = g_list_model_get_item(G_LIST_MODEL(devices), index);
		if (g_str_equal(device->name, name))
			return index;
	}
	return PLACE_OF_COMPUTER;
}


/* What the sound server calls the device, which PipeWire and PulseAudio each tell in their own way, or the file of a camera
 * that PipeWire does not know. NULL for the sound of the speakers themselves, which PulseAudio lists as a microphone */
static char *read_name(GstDevice *found) {
	g_autoptr(GstStructure) properties = gst_device_get_properties(found);
	char *name = NULL;

	if (properties && g_strcmp0(gst_structure_get_string(properties, "device.class"), "monitor") == 0)
		return NULL;
	if (properties)
		name = g_strdup(gst_structure_get_string(properties, "node.name"));
	if (!name && g_object_class_find_property(G_OBJECT_GET_CLASS(found), "internal-name"))
		g_object_get(found, "internal-name", &name, NULL);
	if (!name && properties)
		name = g_strdup(gst_structure_get_string(properties, "device.path"));
	return name;
}


/* PipeWire adds the kind of driver to the name of a camera, except in its short one */
static char *read_title(GstDevice *found) {
	g_autoptr(GstStructure) properties = gst_device_get_properties(found);
	const char *nick = properties ? gst_structure_get_string(properties, "node.nick") : NULL;

	return nick && gst_device_has_classes(found, DEVICE_CLASSES[MEDIA_CAMERA]) ? g_strdup(nick)
		: gst_device_get_display_name(found);
}


/* Many laptops have a second camera for warmth, which only signs people in */
static gboolean is_infrared(GstDevice *found) {
	g_autoptr(GstCaps) offered = gst_device_get_caps(found);
	g_autoptr(GstCaps) gray = gst_caps_from_string("video/x-raw(ANY), format=GRAY8; image/jpeg, format=GRAY8");

	return offered && !gst_caps_is_empty(offered) && gst_caps_is_subset(offered, gray);
}


static GListStore *find_list(GstDevice *found, GListStore **lists) {
	for (MediaDeviceKind kind = 0; kind < MEDIA_KINDS; kind++) {
		if (gst_device_has_classes(found, DEVICE_CLASSES[kind]))
			return lists[kind];
	}
	return NULL;
}


static void list_device(GstDevice *found, GListStore **lists) {
	GListStore *devices = is_infrared(found) ? NULL : find_list(found, lists);
	g_autofree char *name = read_name(found);

	if (devices && name && find_place(devices, name) == PLACE_OF_COMPUTER)
		add_device(devices, g_steal_pointer(&name), read_title(found), found);
}


static void drop_device(GstDevice *lost, GListStore **lists) {
	GListStore *devices = find_list(lost, lists);
	g_autofree char *name = read_name(lost);

	if (devices && name && find_place(devices, name) != PLACE_OF_COMPUTER)
		g_list_store_remove(devices, find_place(devices, name));
}


static gboolean follow_devices(GstBus *bus, GstMessage *message, gpointer lists) {
	g_autoptr(GstDevice) device = NULL;

	switch (GST_MESSAGE_TYPE(message)) {
	case GST_MESSAGE_DEVICE_ADDED:
		gst_message_parse_device_added(message, &device);
		list_device(device, lists);
		break;
	case GST_MESSAGE_DEVICE_REMOVED:
		gst_message_parse_device_removed(message, &device);
		drop_device(device, lists);
		break;
	default:
		break;
	}
	return G_SOURCE_CONTINUE;
}


/* Gives a monitor that runs as long as the app, or NULL */
static gpointer start_monitor(gpointer data) {
	g_autoptr(GError) error = NULL;

	if (!gst_init_check(NULL, NULL, &error)) {
		g_warning("sound and cameras are not available: %s", error->message);
		return NULL;
	}
	GstDeviceMonitor *monitor = gst_device_monitor_new();
	for (MediaDeviceKind kind = 0; kind < MEDIA_KINDS; kind++)
		gst_device_monitor_add_filter(monitor, DEVICE_CLASSES[kind], NULL);
	if (!gst_device_monitor_start(monitor))
		g_warning("microphones, speakers and cameras cannot be listed");
	return monitor;
}


void prepare_media_devices(void) {
	starting = g_thread_new("media-devices", start_monitor, NULL);
}


static void watch_devices(GListStore **lists) {
	GstDeviceMonitor *monitor = g_thread_join(starting);

	if (!monitor)
		return;
	g_autoptr(GstBus) bus = gst_device_monitor_get_bus(monitor);
	gst_bus_add_watch(bus, follow_devices, lists);
	GList *found = gst_device_monitor_get_devices(monitor);
	for (GList *link = found; link; link = link->next)
		list_device(link->data, lists);
	g_list_free_full(found, gst_object_unref);
}


GListModel *get_media_devices(MediaDeviceKind kind) {
	static GListStore *lists[MEDIA_KINDS];

	if (!lists[kind]) {
		for (MediaDeviceKind each = 0; each < MEDIA_KINDS; each++) {
			lists[each] = g_list_store_new(CRIMSON_TYPE_MEDIA_DEVICE);
			add_device(lists[each], g_strdup(MEDIA_OF_COMPUTER), g_strdup(TEXT_MEDIA_OF_COMPUTER), NULL);
		}
		watch_devices(lists);
	}
	return G_LIST_MODEL(lists[kind]);
}


guint find_media_place(MediaDeviceKind kind, const char *name) {
	return find_place(G_LIST_STORE(get_media_devices(kind)), name);
}


const char *find_media_device(MediaDeviceKind kind) {
	const char *picked = get_preferences()->media_devices[kind];

	return find_media_place(kind, picked) == PLACE_OF_COMPUTER ? NULL : picked;
}


static gboolean is_first_choice(GstDevice *found) {
	g_autoptr(GstStructure) properties = gst_device_get_properties(found);
	gboolean is_default = FALSE;

	return properties && gst_structure_get_boolean(properties, "is-default", &is_default) && is_default;
}


GstDevice *find_camera(void) {
	GListModel *cameras = get_media_devices(MEDIA_CAMERA);
	guint count = g_list_model_get_n_items(cameras);
	guint picked = find_media_place(MEDIA_CAMERA, get_preferences()->media_devices[MEDIA_CAMERA]);

	for (guint index = PLACE_OF_COMPUTER + 1; picked == PLACE_OF_COMPUTER && index < count; index++) {
		g_autoptr(CrimsonMediaDevice) camera = g_list_model_get_item(cameras, index);
		if (is_first_choice(camera->found))
			picked = index;
	}
	g_autoptr(CrimsonMediaDevice) camera = g_list_model_get_item(cameras, MAX(picked, PLACE_OF_COMPUTER + 1));
	return camera ? g_object_ref(camera->found) : NULL;
}


gboolean has_media_device(MediaDeviceKind kind) {
	return g_list_model_get_n_items(get_media_devices(kind)) > PLACE_OF_COMPUTER + 1;
}


gboolean is_media_ready(MediaDeviceKind kind) {
	gboolean is_of_computer = g_str_equal(get_preferences()->media_devices[kind], MEDIA_OF_COMPUTER);

	return is_of_computer ? has_media_device(kind) : find_media_device(kind) != NULL;
}
