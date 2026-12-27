#include "lang/en.h"
#include "rooms/room.h"
#include "rooms/status.h"

G_DEFINE_FINAL_TYPE(CrimsonStatus, crimson_status, G_TYPE_OBJECT)

static guint changed_signal;


static void crimson_status_class_init(CrimsonStatusClass *class) {
	changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(class), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
		G_TYPE_NONE, 0);
}


static void crimson_status_init(CrimsonStatus *status) {
}


CrimsonStatus *crimson_status_new(void) {
	return g_object_new(CRIMSON_TYPE_STATUS, NULL);
}


void change_status(CrimsonStatus *status, gboolean is_active, gboolean is_online, gint64 seen) {
	status->is_active = is_active;
	status->is_online = is_online;
	status->seen = seen;
	g_signal_emit(status, changed_signal, 0);
}


char *describe_status(CrimsonStatus *status) {
	if (status->is_active)
		return g_strdup(TEXT_ACTIVE);
	if (status->is_online)
		return g_strdup(TEXT_ONLINE);
	return status->seen > 0 ? describe_seen(status->seen) : NULL;
}
