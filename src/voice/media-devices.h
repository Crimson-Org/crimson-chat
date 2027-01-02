#pragma once

#include <gst/gst.h>

#include "app/preferences.h"

/* A microphone, speakers or a camera, where the first of a list stands for whatever the computer uses */
#define CRIMSON_TYPE_MEDIA_DEVICE (crimson_media_device_get_type())
G_DECLARE_FINAL_TYPE(CrimsonMediaDevice, crimson_media_device, CRIMSON, MEDIA_DEVICE, GObject)

struct _CrimsonMediaDevice {
	GObject parent_instance;
	/* As the preferences keep it */
	char *name;
	char *title;
	/* NULL for whatever the computer uses */
	GstDevice *found;
};

/* Looks for the devices ahead of time, which takes longer than anyone should wait for a window */
void prepare_media_devices(void);
/* The devices that are connected, of CrimsonMediaDevice, which follows those that come and go */
GListModel *get_media_devices(MediaDeviceKind kind);
/* The place of this name in the list, or of what the computer uses while that device is not connected */
guint find_media_place(MediaDeviceKind kind, const char *name);
/* The name of the one that the user picked, or NULL for what the computer uses, as while theirs is not connected */
const char *find_media_device(MediaDeviceKind kind);
/* The camera to use, which the caller frees, or NULL when none is connected */
GstDevice *find_camera(void);
gboolean has_media_device(MediaDeviceKind kind);
/* Whether the user picked one that can be used now */
gboolean is_media_ready(MediaDeviceKind kind);
