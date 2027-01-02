#include <adwaita.h>

#include "common/widgets/loading.h"
#include "lang/en.h"
#include "voice/camera-view.h"
#include "voice/full-picture.h"
#include "widgets/setting-rows.h"

typedef struct {
	GtkWindow *window;
	GtkWidget *frame, *close;
	guint hiding;
	double x, y;
} FullPicture;


static void free_full_picture(gpointer data) {
	FullPicture *full = data;

	g_clear_handle_id(&full->hiding, g_source_remove);
	g_free(full);
}


static void click_close(GtkButton *button, FullPicture *full) {
	gtk_window_destroy(full->window);
}


static gboolean press_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType modifiers, FullPicture *full) {
	if (key != GDK_KEY_Escape)
		return GDK_EVENT_PROPAGATE;
	gtk_window_destroy(full->window);
	return GDK_EVENT_STOP;
}


static void hide_way_out(gpointer data) {
	FullPicture *full = data;

	full->hiding = 0;
	gtk_widget_set_cursor_from_name(full->frame, "none");
	gtk_widget_set_visible(full->close, FALSE);
}


/* The pointer and the button only cover the picture while the pointer moves */
static void show_way_out(FullPicture *full) {
	const guint STILL_MILLISECONDS = 2000;

	g_clear_handle_id(&full->hiding, g_source_remove);
	full->hiding = g_timeout_add_once(STILL_MILLISECONDS, hide_way_out, full);
	gtk_widget_set_cursor(full->frame, NULL);
	gtk_widget_set_visible(full->close, TRUE);
}


/* The pointer stands where the window opened under it */
static void follow_arrival(GtkEventControllerMotion *motion, double x, double y, FullPicture *full) {
	full->x = x;
	full->y = y;
}


/* GTK also tells of a pointer that stands still, when something under it changes */
static void follow_pointer(GtkEventControllerMotion *motion, double x, double y, FullPicture *full) {
	if (x == full->x && y == full->y)
		return;
	full->x = x;
	full->y = y;
	show_way_out(full);
}


static void add_input(FullPicture *full) {
	GtkGesture *click = gtk_gesture_click_new();
	GtkEventController *keys = gtk_event_controller_key_new(), *motion = gtk_event_controller_motion_new();

	g_signal_connect_swapped(click, "released", G_CALLBACK(gtk_window_destroy), full->window);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_key), full);
	g_signal_connect(motion, "enter", G_CALLBACK(follow_arrival), full);
	g_signal_connect(motion, "motion", G_CALLBACK(follow_pointer), full);
	gtk_widget_add_controller(full->frame, GTK_EVENT_CONTROLLER(click));
	gtk_widget_add_controller(full->frame, motion);
	gtk_widget_add_controller(GTK_WIDGET(full->window), keys);
}


void open_full_picture(GtkWidget *tile, Session *session, const char *name) {
	FullPicture *full = g_new0(FullPicture, 1);

	full->window = GTK_WINDOW(adw_window_new());
	full->frame = gtk_overlay_new();
	full->close = create_icon_button("window-close-symbolic", TEXT_CLOSE, G_CALLBACK(click_close), full);
	gtk_widget_add_css_class(full->close, "viewer-button");
	gtk_widget_set_halign(full->close, GTK_ALIGN_END);
	gtk_widget_set_valign(full->close, GTK_ALIGN_START);
	gtk_overlay_set_child(GTK_OVERLAY(full->frame), create_camera_view(session, name, TRUE));
	gtk_overlay_add_overlay(GTK_OVERLAY(full->frame), full->close);
	gtk_widget_add_css_class(full->frame, "full-picture");
	add_input(full);
	show_way_out(full);
	g_object_set_data_full(G_OBJECT(full->window), "full-picture", full, free_full_picture);
	g_signal_connect_object(tile, "destroy", G_CALLBACK(gtk_window_destroy), full->window, G_CONNECT_SWAPPED);
	adw_window_set_content(ADW_WINDOW(full->window), full->frame);
	gtk_window_set_transient_for(full->window, GTK_WINDOW(gtk_widget_get_root(tile)));
	gtk_window_set_destroy_with_parent(full->window, TRUE);
	gtk_window_fullscreen(full->window);
	fade_in_widget(full->frame);
	gtk_window_present(full->window);
}
