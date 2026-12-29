#include <glib/gstdio.h>

#include "common/storage/key-store.h"
#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "conversation/voice-bar.h"
#include "lang/en.h"
#include "media/recorder.h"
#include "media/wave.h"

struct VoiceBar {
	const VoiceEvents *events;
	gpointer data;
	GtkWidget *box, *time, *wave, *send_button;
	/* NULL while nothing records */
	Recorder *recorder;
	char *path;
	/* The loudness each time the recorder told it, as doubles */
	GArray *loudness;
	/* The monotonic time of the first sound, or 0 before it */
	gint64 started;
	gint64 duration;
};


/* The file goes too, unless the message takes it */
static void end_recorder(VoiceBar *bar, gboolean is_sent) {
	g_clear_pointer(&bar->recorder, free_recorder);
	if (bar->path && !is_sent)
		g_unlink(bar->path);
	g_clear_pointer(&bar->path, g_free);
	g_array_set_size(bar->loudness, 0);
	bar->started = 0;
	bar->duration = 0;
}


static void fail(const char *problem, VoiceBar *bar) {
	end_recorder(bar, FALSE);
	bar->events->ended(problem, bar->data);
}


void drop_voice(VoiceBar *bar) {
	if (bar->recorder)
		fail(NULL, bar);
}


/* The bars run in from the end, so the newest moment is always in sight */
static void show_recording(VoiceBar *bar) {
	const guint SHOWN_MOMENTS = 200;
	guint shown = MIN(SHOWN_MOMENTS, bar->loudness->len);
	double *moments = g_new0(double, SHOWN_MOMENTS);
	g_autofree char *time = describe_length(bar->duration);

	for (guint index = 0; index < shown; index++)
		moments[SHOWN_MOMENTS - shown + index] = g_array_index(bar->loudness, double, bar->loudness->len - shown + index);
	set_wave_loudness(bar->wave, moments, SHOWN_MOMENTS);
	gtk_label_set_text(GTK_LABEL(bar->time), time);
	g_free(moments);
}


static void hear(double loudness, gpointer data) {
	const gint64 MILLISECOND = 1000;
	VoiceBar *bar = data;

	if (!bar->started)
		bar->started = g_get_monotonic_time();
	bar->duration = (g_get_monotonic_time() - bar->started) / MILLISECOND;
	g_array_append_val(bar->loudness, loudness);
	gtk_widget_set_sensitive(bar->send_button, TRUE);
	show_recording(bar);
}


static void send_finished(gpointer data) {
	VoiceBar *bar = data;

	bar->events->send(&(VoiceRecording){bar->path, bar->duration, (const double *)bar->loudness->data,
		bar->loudness->len}, bar->data);
	end_recorder(bar, TRUE);
	bar->events->ended(NULL, bar->data);
}


static void follow_failure(gpointer data) {
	fail(TEXT_NO_MICROPHONE, data);
}


void start_voice(VoiceBar *bar) {
	static const RecorderEvents EVENTS = {hear, send_finished, follow_failure};
	const guint RECORDING_KEPT_DAYS = 1;
	g_autofree char *folder = get_cache_file_path("recorded");
	g_autofree char *name = g_strdup_printf("voice-message-%" G_GINT64_FORMAT ".ogg", g_get_real_time());

	drop_voice(bar);
	remove_old_files(folder, RECORDING_KEPT_DAYS);
	bar->path = g_build_filename(folder, name, NULL);
	bar->recorder = make_private_folder(folder) ? start_recording(bar->path, &EVENTS, bar) : NULL;
	if (!bar->recorder) {
		fail(TEXT_CANNOT_RECORD, bar);
		return;
	}
	gtk_widget_set_sensitive(bar->send_button, FALSE);
	show_recording(bar);
	gtk_widget_grab_focus(bar->box);
}


static void click_send_voice(GtkButton *button, VoiceBar *bar) {
	gtk_widget_set_sensitive(bar->send_button, FALSE);
	finish_recording(bar->recorder);
}


static gboolean press_voice_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	VoiceBar *bar) {
	if (key == GDK_KEY_Escape)
		drop_voice(bar);
	else if ((key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) && gtk_widget_get_sensitive(bar->send_button))
		click_send_voice(NULL, bar);
	else
		return GDK_EVENT_PROPAGATE;
	return GDK_EVENT_STOP;
}


VoiceBar *create_voice_bar(const VoiceEvents *events, gpointer data) {
	VoiceBar *bar = g_new0(VoiceBar, 1);
	GtkWidget *drop = gtk_button_new_from_icon_name("user-trash-symbolic");
	GtkEventController *keys = gtk_event_controller_key_new();

	bar->events = events;
	bar->data = data;
	bar->loudness = g_array_new(FALSE, FALSE, sizeof(double));
	bar->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL);
	gtk_widget_set_focusable(bar->box, TRUE);
	gtk_widget_set_tooltip_text(drop, TEXT_DROP_RECORDING);
	gtk_widget_add_css_class(drop, "flat");
	gtk_widget_add_css_class(drop, "circular");
	gtk_widget_add_css_class(drop, "composer-attach");
	g_signal_connect_swapped(drop, "clicked", G_CALLBACK(drop_voice), bar);
	bar->time = create_label("numeric");
	gtk_label_set_wrap(GTK_LABEL(bar->time), FALSE);
	gtk_widget_set_margin_top(bar->time, COMPOSER_TEXT_MARGIN);
	gtk_widget_set_margin_bottom(bar->time, COMPOSER_TEXT_MARGIN);
	gtk_widget_set_valign(bar->time, GTK_ALIGN_CENTER);
	bar->wave = create_wave();
	set_wave_progress(bar->wave, 1);
	gtk_widget_set_hexpand(bar->wave, TRUE);
	gtk_widget_set_valign(bar->wave, GTK_ALIGN_CENTER);
	bar->send_button = gtk_button_new_from_icon_name("crimson-send-symbolic");
	gtk_widget_set_tooltip_text(bar->send_button, TEXT_SEND);
	gtk_widget_add_css_class(bar->send_button, "circular");
	gtk_widget_add_css_class(bar->send_button, "suggested-action");
	gtk_widget_set_valign(bar->send_button, GTK_ALIGN_CENTER);
	g_signal_connect(bar->send_button, "clicked", G_CALLBACK(click_send_voice), bar);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_voice_key), bar);
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	gtk_widget_add_controller(bar->box, keys);
	gtk_box_append(GTK_BOX(bar->box), drop);
	gtk_box_append(GTK_BOX(bar->box), bar->time);
	gtk_box_append(GTK_BOX(bar->box), bar->wave);
	gtk_box_append(GTK_BOX(bar->box), bar->send_button);
	gtk_widget_add_css_class(bar->box, "composer-bar");
	return bar;
}


GtkWidget *get_voice_widget(VoiceBar *bar) {
	return bar->box;
}


void free_voice_bar(VoiceBar *bar) {
	end_recorder(bar, FALSE);
	g_array_unref(bar->loudness);
	g_free(bar);
}
