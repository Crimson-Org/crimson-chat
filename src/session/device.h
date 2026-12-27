#pragma once

#include <glib-object.h>

/* A device the account is signed in on */
#define CRIMSON_TYPE_DEVICE (crimson_device_get_type())
G_DECLARE_FINAL_TYPE(CrimsonDevice, crimson_device, CRIMSON, DEVICE, GObject)

struct _CrimsonDevice {
	GObject parent_instance;
	char *id, *name;
	/* Milliseconds since 1970 of its latest use, or 0 */
	gint64 seen;
	/* The one the app runs on */
	gboolean is_this;
	/* Proven to be the user's own, and whether it can be */
	gboolean is_verified, can_verify;
};

/* Reads the a{sv} the engine sends for a device */
CrimsonDevice *crimson_device_new(GVariant *fields);
