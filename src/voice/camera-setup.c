#include "app/preferences.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "voice/camera.h"
#include "voice/camera-setup.h"
#include "voice/camera-view.h"
#include "voice/media-devices.h"
#include "voice/voice-page.h"
#include "voice/voice-setup.h"
#include "widgets/pill-button.h"
#include "widgets/setting-rows.h"
#include "widgets/wrapped-label.h"

#define SEEN_WIDTH 320
#define SEEN_HEIGHT 180


static void show_camera_state(GtkStack *stack) {
	static const char *const PAGES[] = {
		[CAMERA_CLOSED] = "waiting",
		[CAMERA_MISSING] = "missing",
		[CAMERA_STARTING] = "waiting",
		[CAMERA_RUNNING] = "picture",
		[CAMERA_FAILED] = "failed",
	};

	gtk_stack_set_visible_child_name(stack, PAGES[get_camera_state()]);
}


static gboolean follow_camera_state(GtkWidget *stack, GdkFrameClock *clock, gpointer data) {
	show_camera_state(GTK_STACK(stack));
	return G_SOURCE_CONTINUE;
}


static void open_with_picture(GtkWidget *widget, Session *session) {
	open_camera(session);
}


static void close_with_picture(GtkWidget *widget, gpointer data) {
	close_camera();
}


static GtkWidget *create_note(const char *text) {
	GtkWidget *note = create_wrapped_label(text);

	gtk_widget_set_valign(note, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_start(note, SPACING_NORMAL);
	gtk_widget_set_margin_end(note, SPACING_NORMAL);
	return note;
}


/* How the others see the user, or why they do not */
static GtkWidget *create_own_picture(Session *session) {
	GtkWidget *stack = gtk_stack_new(), *frame = gtk_aspect_frame_new(0.5, 0.5, (float)SEEN_WIDTH / SEEN_HEIGHT, FALSE);

	gtk_stack_add_named(GTK_STACK(stack), create_loading_spinner(), "waiting");
	gtk_stack_add_named(GTK_STACK(stack), create_note(TEXT_NO_CAMERA), "missing");
	gtk_stack_add_named(GTK_STACK(stack), create_note(TEXT_CAMERA_FAILED), "failed");
	gtk_stack_add_named(GTK_STACK(stack), create_camera_view(session, OWN_CAMERA, FALSE), "picture");
	gtk_widget_add_css_class(stack, "camera-picture");
	gtk_widget_set_overflow(stack, GTK_OVERFLOW_HIDDEN);
	gtk_widget_set_size_request(stack, SEEN_WIDTH, SEEN_HEIGHT);
	gtk_aspect_frame_set_child(GTK_ASPECT_FRAME(frame), stack);
	g_signal_connect(stack, "map", G_CALLBACK(open_with_picture), session);
	g_signal_connect(stack, "unmap", G_CALLBACK(close_with_picture), NULL);
	gtk_widget_add_tick_callback(stack, follow_camera_state, NULL, NULL);
	return frame;
}


gboolean needs_camera_page(void) {
	return !is_media_ready(MEDIA_CAMERA);
}


static GtkWidget *wrap_in_group(GtkWidget *child) {
	GtkWidget *group = adw_preferences_group_new();

	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), child);
	return group;
}


/* Nobody would see anything else */
static gboolean follow_readiness(GtkWidget *button, GdkFrameClock *clock, gpointer data) {
	gtk_widget_set_sensitive(button, get_camera_state() == CAMERA_RUNNING);
	return G_SOURCE_CONTINUE;
}


/* Whoever goes on with the camera that shows wants that one */
static void keep_camera(GtkButton *button, gpointer data) {
	if (!needs_camera_page())
		return;
	g_set_str(&get_preferences()->media_devices[MEDIA_CAMERA], MEDIA_OF_COMPUTER);
	save_preferences();
}


AdwNavigationPage *create_camera_page(Session *session, GCallback clicked, gpointer data) {
	GtkWidget *content = adw_preferences_page_new(), *start = create_pill_button(TEXT_SHOW_CAMERA, "suggested-action");
	GtkWidget *groups[] = {wrap_in_group(create_own_picture(session)),
		wrap_in_group(create_device_row(TEXT_CAMERA, MEDIA_CAMERA))};

	for (guint index = 0; index < G_N_ELEMENTS(groups); index++)
		adw_preferences_page_add(ADW_PREFERENCES_PAGE(content), ADW_PREFERENCES_GROUP(groups[index]));
	gtk_widget_add_tick_callback(start, follow_readiness, NULL, NULL);
	g_signal_connect(start, "clicked", G_CALLBACK(keep_camera), NULL);
	g_signal_connect(start, "clicked", clicked, data);
	return create_voice_page(TEXT_YOUR_CAMERA, NULL, content, start);
}


static void follow_picture_switch(GtkToggleButton *button, GParamSpec *spec, GtkWidget *picture) {
	gtk_widget_set_visible(picture, gtk_toggle_button_get_active(button));
}


static void turn_off(GtkWidget *row, GtkToggleButton *button) {
	gtk_toggle_button_set_active(button, FALSE);
}


GtkWidget *create_camera_group(Session *session) {
	GtkWidget *group = adw_preferences_group_new(), *row = adw_action_row_new(), *button = gtk_toggle_button_new();
	GtkWidget *picture = create_own_picture(session);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_SEE_YOURSELF);
	gtk_button_set_icon_name(GTK_BUTTON(button), "crimson-camera-symbolic");
	gtk_widget_set_tooltip_text(button, TEXT_SEE_YOURSELF);
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
	adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), button);
	gtk_widget_set_visible(picture, FALSE);
	gtk_widget_set_margin_top(picture, SPACING_NORMAL);
	g_signal_connect(button, "notify::active", G_CALLBACK(follow_picture_switch), picture);
	g_signal_connect(row, "unmap", G_CALLBACK(turn_off), button);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), create_device_row(TEXT_CAMERA, MEDIA_CAMERA));
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), picture);
	return group;
}
