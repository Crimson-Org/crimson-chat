#pragma once

#include <gio/gio.h>

/* One thing that the desktop only lets an app do when the user agrees, such as to use a key that works everywhere. It lasts
 * as long as the app */
typedef struct Portal Portal;

typedef enum {
	PORTAL_STARTING,
	PORTAL_READY,
	/* The desktop does not offer it */
	PORTAL_MISSING,
	/* As ready, but the desktop knows an app by its ID only when it is installed, and some things need that */
	PORTAL_UNKNOWN_APP,
} PortalState;

typedef struct {
	/* The state changed, and the desktop forgot everything that was asked before */
	void (*changed)(gpointer data);
	/* NULL for one without signals */
	void (*heard)(const char *signal, GVariant *values, gpointer data);
	/* The desktop or the user ended what it gave the path to. NULL when that does not matter */
	void (*closed)(const char *path, gpointer data);
} PortalEvents;

/* Gets what came back, or NULL when the user said no or it failed */
typedef void (*PortalAnswer)(GVariantDict *results, gpointer data);
/* Gets a file that the caller closes, or -1 when it failed */
typedef void (*PortalFile)(int file, gpointer data);

/* The name is the last part of its interface, such as "GlobalShortcuts" */
Portal *open_portal(const char *name, const PortalEvents *events, gpointer data);
PortalState get_portal_state(const Portal *portal);
/* One of the numbers that the desktop tells about it, such as "version", or 0 */
guint get_portal_number(const Portal *portal, const char *name);
/* A name that nothing else has, which some options need */
char *make_portal_token(void);
/* Calls a method whose last value is its options, and waits for the user if it has to. The other values come first */
void ask_portal(Portal *portal, const char *method, GVariant *const *values, gsize count, GVariantDict *options,
	PortalAnswer answered, gpointer data);
/* Calls a method that answers with a file */
void ask_portal_file(Portal *portal, const char *method, GVariant *values, PortalFile answered, gpointer data);
/* Calls a method that has no answer */
void tell_portal(Portal *portal, const char *method, GVariant *values);
/* Ends what the portal gave a path to */
void close_portal_session(Portal *portal, const char *path);
