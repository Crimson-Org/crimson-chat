#include "session/device.h"

G_DEFINE_FINAL_TYPE(CrimsonDevice, crimson_device, G_TYPE_OBJECT)


static void finalize_device(GObject *object) {
	CrimsonDevice *device = CRIMSON_DEVICE(object);
	g_free(device->id);
	g_free(device->name);
	G_OBJECT_CLASS(crimson_device_parent_class)->finalize(object);
}


static void crimson_device_class_init(CrimsonDeviceClass *class) {
	G_OBJECT_CLASS(class)->finalize = finalize_device;
}


static void crimson_device_init(CrimsonDevice *device) {
}


CrimsonDevice *crimson_device_new(GVariant *fields) {
	CrimsonDevice *device = g_object_new(CRIMSON_TYPE_DEVICE, NULL);

	g_variant_lookup(fields, "id", "s", &device->id);
	g_variant_lookup(fields, "name", "s", &device->name);
	g_variant_lookup(fields, "seen", "x", &device->seen);
	g_variant_lookup(fields, "is-this", "b", &device->is_this);
	g_variant_lookup(fields, "is-verified", "b", &device->is_verified);
	g_variant_lookup(fields, "can-verify", "b", &device->can_verify);
	return device;
}
