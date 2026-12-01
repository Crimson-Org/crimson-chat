#pragma once

#include <glib.h>
#include "irc/protocol.h"
#include "session/session.h"

/* The usual IRC port without encryption */
#define PLAIN_PORT 6667

/* Where the server guide lists a network: behind the modern or legacy servers row */
typedef enum {
	KNOWN_MODERN,
	KNOWN_LEGACY,
} KnownNetworkGroup;

/* A well known room, with the picture built into the app that shows when the server offers none */
typedef struct {
	const char *name, *picture;
} KnownRoom;

/* A well known network the server guide offers, with the logo built into the app and the rooms its room picker
 * leads with, ending with an empty room */
typedef struct {
	const char *name, *host, *about, *picture;
	KnownNetworkGroup group;
	int port;
	gboolean uses_tls;
	const KnownRoom *default_rooms;
} KnownNetwork;

extern const KnownNetwork KNOWN_NETWORKS[];
extern const guint KNOWN_NETWORK_COUNT;

const KnownNetwork *find_known_network(CrimsonNetwork *network);
const KnownRoom *find_known_room(CrimsonNetwork *network, const char *name);
