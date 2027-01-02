#include <gdk/wayland/gdkwayland.h>

#include "voice/covered-screen.h"
#include "wlr-foreign-toplevel-management.h"

/* A window of any app on a desktop such as Sway, Hyprland or niri */
typedef struct {
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	struct wl_output *output;
	gboolean covers_screen;
} Window;

/* Of Window */
static GPtrArray *windows;


static GdkMonitor *find_screen(const struct wl_output *output) {
	GListModel *screens = gdk_display_get_monitors(gdk_display_get_default());

	for (guint index = 0; index < g_list_model_get_n_items(screens); index++) {
		g_autoptr(GdkMonitor) screen = g_list_model_get_item(screens, index);
		if (gdk_wayland_monitor_get_wl_output(screen) == output)
			return screen;
	}
	return NULL;
}


static void report_windows(void) {
	GdkMonitor *covered = NULL;

	for (guint index = 0; index < windows->len && !covered; index++) {
		const Window *window = windows->pdata[index];
		covered = window->covers_screen ? find_screen(window->output) : NULL;
	}
	report_covered_screen(covered);
}


static void follow_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, const char *title) {}


static void follow_app(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, const char *app) {}


static void follow_arrival(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output) {
	Window *window = data;

	window->output = output;
}


static void follow_departure(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output) {
	Window *window = data;

	if (window->output == output)
		window->output = NULL;
}


static void follow_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_array *states) {
	Window *window = data;
	const guint32 *state = states->data;
	gboolean is_in_use = FALSE, is_full = FALSE;

	for (gsize index = 0; index < states->size / sizeof *state; index++) {
		is_in_use |= state[index] == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED;
		is_full |= state[index] == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN;
	}
	window->covers_screen = is_in_use && is_full;
}


static void follow_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle) {
	report_windows();
}


static void follow_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle) {
	g_ptr_array_remove_fast(windows, data);
	report_windows();
}


static void free_window(gpointer data) {
	Window *window = data;

	zwlr_foreign_toplevel_handle_v1_destroy(window->handle);
	g_free(window);
}


static void follow_window(void *data, struct zwlr_foreign_toplevel_manager_v1 *manager,
	struct zwlr_foreign_toplevel_handle_v1 *handle) {
	static const struct zwlr_foreign_toplevel_handle_v1_listener EVENTS = {
		.title = follow_title,
		.app_id = follow_app,
		.output_enter = follow_arrival,
		.output_leave = follow_departure,
		.state = follow_state,
		.done = follow_done,
		.closed = follow_closed,
	};
	Window *window = g_new0(Window, 1);

	window->handle = handle;
	g_ptr_array_add(windows, window);
	zwlr_foreign_toplevel_handle_v1_add_listener(handle, &EVENTS, window);
}


static void follow_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *manager) {
	zwlr_foreign_toplevel_manager_v1_destroy(manager);
}


static void follow_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
	/* The first one that tells whether a window is full screen */
	const guint32 USED_VERSION = 2;
	static const struct zwlr_foreign_toplevel_manager_v1_listener EVENTS = {
		.toplevel = follow_window,
		.finished = follow_finished,
	};

	if (!g_str_equal(interface, zwlr_foreign_toplevel_manager_v1_interface.name) || version < USED_VERSION)
		return;
	zwlr_foreign_toplevel_manager_v1_add_listener(
		wl_registry_bind(registry, name, &zwlr_foreign_toplevel_manager_v1_interface, USED_VERSION), &EVENTS, NULL);
}


static void follow_global_removal(void *data, struct wl_registry *registry, uint32_t name) {}


static void watch_wlroots(void) {
	static const struct wl_registry_listener EVENTS = {.global = follow_global, .global_remove = follow_global_removal};
	struct wl_display *display = gdk_wayland_display_get_wl_display(gdk_display_get_default());

	windows = g_ptr_array_new_with_free_func(free_window);
	wl_registry_add_listener(wl_display_get_registry(display), &EVENTS, NULL);
}


const WindowSource WLROOTS_WINDOWS = {.sign = "zwlr_foreign_toplevel_manager_v1", .watch = watch_wlroots};
