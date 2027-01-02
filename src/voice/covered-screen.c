#include <gdk/wayland/gdkwayland.h>

#include "voice/covered-screen.h"

static struct {
	CoveredEvent changed;
	gpointer data;
} watcher;


static const WindowSource *find_source(void) {
	const WindowSource *const SOURCES[] = {&KWIN_WINDOWS, &WLROOTS_WINDOWS};
	GdkDisplay *display = gdk_display_get_default();

	for (guint index = 0; GDK_IS_WAYLAND_DISPLAY(display) && index < G_N_ELEMENTS(SOURCES); index++) {
		if (gdk_wayland_display_query_registry(display, SOURCES[index]->sign))
			return SOURCES[index];
	}
	return NULL;
}


gboolean can_find_covered_screen(void) {
	return find_source() != NULL;
}


void report_covered_screen(GdkMonitor *screen) {
	watcher.changed(screen, watcher.data);
}


void watch_covered_screen(CoveredEvent changed, gpointer data) {
	watcher.changed = changed;
	watcher.data = data;
	find_source()->watch();
}
