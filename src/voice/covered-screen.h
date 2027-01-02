#pragma once

#include <gtk/gtk.h>

/* Finds the screen that the window in use covers all of, such as a game. Each kind of desktop tells of the windows of
 * other apps in its own way, and some not at all */

typedef struct {
	/* What a desktop that tells of windows this way offers on its Wayland connection */
	const char *sign;
	/* Runs once, and then report_covered_screen tells each change until the app quits */
	void (*watch)(void);
} WindowSource;

extern const WindowSource KWIN_WINDOWS, WLROOTS_WINDOWS;

typedef void (*CoveredEvent)(GdkMonitor *screen, gpointer data);

gboolean can_find_covered_screen(void);
/* Tells the screen now and after each change, or NULL for none */
void watch_covered_screen(CoveredEvent changed, gpointer data);
/* For the sources */
void report_covered_screen(GdkMonitor *screen);
