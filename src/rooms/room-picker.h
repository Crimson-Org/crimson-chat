#pragma once

#include "window/window.h"

/* The rooms a server lists, busiest first, to tick several and join them at once or to type one that is not
 * listed, with a well known network's default rooms first and ticked for a new server; the page closes its dialog
 * once the rooms are joined */
AdwNavigationPage *create_room_picker_page(Window *window, CrimsonNetwork *network, AdwDialog *dialog,
	gboolean is_new_server);
void show_room_picker(Window *window, CrimsonNetwork *network);
