#include "rooms/asked-room.h"


AskedRoom *create_asked_room(Session *session, const char *room_id) {
	AskedRoom *asked = g_new(AskedRoom, 1);

	*asked = (AskedRoom){session, g_strdup(room_id)};
	return asked;
}


void free_asked_room(gpointer asked) {
	g_free(((AskedRoom *)asked)->room_id);
	g_free(asked);
}
