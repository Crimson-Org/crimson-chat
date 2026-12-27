#pragma once

#include <glib-object.h>

/* Whether a person is around, one for each person for as long as the user is signed in. It emits "changed" */
#define CRIMSON_TYPE_STATUS (crimson_status_get_type())
G_DECLARE_FINAL_TYPE(CrimsonStatus, crimson_status, CRIMSON, STATUS, GObject)

struct _CrimsonStatus {
	GObject parent_instance;
	/* They typed, read or wrote something in the last seconds */
	gboolean is_active;
	/* Their app is open, where the server says so */
	gboolean is_online;
	/* Milliseconds since 1970, or 0 when nobody saw them yet or they are active */
	gint64 seen;
};

CrimsonStatus *crimson_status_new(void);
void change_status(CrimsonStatus *status, gboolean is_active, gboolean is_online, gint64 seen);
/* What a direct chat says about the other person, or NULL when nothing is known. The caller frees it */
char *describe_status(CrimsonStatus *status);
