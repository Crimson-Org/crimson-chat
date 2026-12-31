#include <glib/gstdio.h>

#include "common/storage/key-store.h"
#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "conversation/voice-bar.h"
#include "lang/en.h"
#include "media/recorder.h"
#include "media/wave.h"
#include "widgets/css-class.h"

struct VoiceBar {
	const VoiceEvents *events;
	gpointer data;
	GtkWidget *box, *stop_button;
	/* Holds the button to send, or the sign that it records */
	GtkWidget *end, *send_button, *recording_sign;
	Player *player;
	SoundControls *controls;
	/* NULL while nothing records */
	Recorder *recorder;
	/* The recording, or NULL while there is none */
	char *path;
	/* It goes out as soon as its file is whole, since the user holds it, and letting go sends it */
	gboolean is_sending;
	/* The key that is down, since one that stays down repeats, or 0 */
	guint pressed_key;
	/* The loudness each time the recorder told it, as doubles */
	GArray *loudness;
};


/* The file goes too, unless the message takes it */
static void forget_recording(VoiceBar *bar, gboolean is_sent) {
	g_clear_pointer(&bar->recorder, free_recorder);
	if (bar->path && !is_sent)
		g_unlink(bar->path);
	g_clear_pointer(&bar->path, g_free);
	g_array_set_size(bar->loudness, 0);
	bar->is_sending = FALSE;
}


/* The bar fades out, and a click on it meanwhile would act on a recording that is gone */
static void end_voice(VoiceBar *bar, gboolean is_sent, const char *problem) {
	gtk_widget_set_can_target(bar->box, FALSE);
	stop_playing(bar->player);
	forget_recording(bar, is_sent);
	bar->events->ended(problem, bar->data);
}


void drop_voice(VoiceBar *bar) {
	if (bar->path)
		end_voice(bar, FALSE, NULL);
}


static Sound describe_recording(VoiceBar *bar) {
	guint count = bar->loudness->len;

	return (Sound){bar->path, (gint64)count * RECORDER_INTERVAL, (const double *)bar->loudness->data, count};
}


/* The button that stops the recording gives its place to the one that plays it, and only then can it be sent. The
 * button to send also shows while letting go of the recording sends it */
static void show_stage(VoiceBar *bar) {
	GtkWidget *wave = get_sound_wave(bar->controls);
	gboolean is_recording = bar->recorder != NULL;

	gtk_widget_set_visible(bar->stop_button, is_recording);
	gtk_widget_set_visible(get_play_button(bar->controls), !is_recording);
	gtk_stack_set_visible_child(GTK_STACK(bar->end),
		is_recording && !bar->is_sending ? bar->recording_sign : bar->send_button);
	gtk_widget_set_can_target(bar->send_button, !is_recording);
	gtk_widget_set_focusable(bar->send_button, !is_recording);
	set_css_class(wave, "error", is_recording);
	set_css_class(get_sound_time(bar->controls), "error", is_recording);
	gtk_widget_set_can_target(wave, !is_recording);
	gtk_widget_set_focusable(wave, !is_recording);
}


/* The bars run in from the end, so the newest moment is always in sight */
static void show_recording(VoiceBar *bar) {
	const guint SHOWN_MOMENTS = 200;
	guint shown = MIN(SHOWN_MOMENTS, bar->loudness->len);
	g_autofree double *moments = g_new0(double, SHOWN_MOMENTS);
	GtkWidget *wave = get_sound_wave(bar->controls), *time = get_sound_time(bar->controls);
	g_autofree char *length = describe_length(describe_recording(bar).duration);

	for (guint index = 0; index < shown; index++)
		moments[SHOWN_MOMENTS - shown + index] = g_array_index(bar->loudness, double, bar->loudness->len - shown + index);
	set_wave_loudness(wave, moments, SHOWN_MOMENTS);
	set_wave_progress(wave, 1);
	gtk_label_set_text(GTK_LABEL(time), length);
	gtk_widget_set_visible(time, TRUE);
}


static void hear(double loudness, gpointer data) {
	VoiceBar *bar = data;

	g_array_append_val(bar->loudness, loudness);
	if (describe_recording(bar).duration == RECORDER_FADE)
		gtk_widget_set_sensitive(bar->stop_button, TRUE);
	show_recording(bar);
}


static void send_voice(VoiceBar *bar) {
	Sound recording = describe_recording(bar);

	bar->events->send(&recording, bar->data);
	end_voice(bar, TRUE, NULL);
}


static void follow_end(gpointer data) {
	VoiceBar *bar = data;
	Sound recording = describe_recording(bar);

	g_clear_pointer(&bar->recorder, free_recorder);
	if (bar->is_sending) {
		send_voice(bar);
		return;
	}
	show_sound_controls(bar->controls, &recording);
	show_stage(bar);
}


static void follow_failure(gpointer data) {
	end_voice(data, FALSE, TEXT_NO_MICROPHONE);
}


void start_voice(VoiceBar *bar) {
	static const RecorderEvents EVENTS = {hear, follow_end, follow_failure};
	const guint RECORDING_KEPT_DAYS = 1;
	g_autofree char *folder = get_cache_file_path("recorded");
	g_autofree char *name = g_strdup_printf("voice-message-%" G_GINT64_FORMAT ".ogg", g_get_real_time());

	drop_voice(bar);
	stop_sound();
	remove_old_files(folder, RECORDING_KEPT_DAYS);
	bar->path = g_build_filename(folder, name, NULL);
	bar->recorder = make_private_folder(folder) ? start_recording(bar->path, &EVENTS, bar) : NULL;
	if (!bar->recorder) {
		end_voice(bar, FALSE, TEXT_CANNOT_RECORD);
		return;
	}
	gtk_widget_set_can_target(bar->box, TRUE);
	bar->pressed_key = 0;
	/* Before the first sound there is nothing to stop */
	gtk_widget_set_sensitive(bar->stop_button, FALSE);
	show_stage(bar);
	show_recording(bar);
	gtk_widget_grab_focus(bar->box);
}


/* The file is whole a moment later, and the keyboard would leave the bar with the button */
static void stop_voice(VoiceBar *bar) {
	if (!gtk_widget_get_sensitive(bar->stop_button))
		return;
	gtk_widget_grab_focus(bar->box);
	finish_recording(bar->recorder);
}


void hold_voice(VoiceBar *bar, gboolean is_over_bar) {
	/* Escape or a key that stops it can end it before the button is let go */
	if (!bar->recorder)
		return;
	bar->is_sending = is_over_bar;
	show_stage(bar);
}


void let_go_of_voice(VoiceBar *bar) {
	if (bar->recorder && describe_recording(bar).duration < RECORDER_FADE)
		drop_voice(bar);
	else if (bar->recorder)
		stop_voice(bar);
}


/* A button that has the keyboard keeps Enter and Space for itself */
static gboolean press_voice_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	VoiceBar *bar) {
	gboolean is_enter = key == GDK_KEY_Return || key == GDK_KEY_KP_Enter;
	gboolean is_repeated = key == bar->pressed_key;

	bar->pressed_key = key;
	if (key == GDK_KEY_Escape) {
		drop_voice(bar);
		return GDK_EVENT_STOP;
	}
	if (!gtk_widget_is_focus(bar->box) || (!is_enter && key != GDK_KEY_space))
		return GDK_EVENT_PROPAGATE;
	if (is_repeated)
		return GDK_EVENT_STOP;
	if (bar->recorder) {
		bar->is_sending = FALSE;
		stop_voice(bar);
	} else if (is_enter)
		send_voice(bar);
	else
		toggle_playing(bar->player, bar->path);
	return GDK_EVENT_STOP;
}


static void release_voice_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	VoiceBar *bar) {
	bar->pressed_key = 0;
}


static void follow_player(gpointer data) {
	refresh_sound_controls(((VoiceBar *)data)->controls);
}


VoiceBar *create_voice_bar(Session *session, MediaCache *media, const VoiceEvents *events, gpointer data) {
	VoiceBar *bar = g_new0(VoiceBar, 1);
	GtkWidget *drop = gtk_button_new_from_icon_name("user-trash-symbolic"), *wave, *time;
	GtkEventController *keys = gtk_event_controller_key_new();

	bar->events = events;
	bar->data = data;
	bar->loudness = g_array_new(FALSE, FALSE, sizeof(double));
	bar->player = create_player(session, media, follow_player, bar);
	bar->controls = create_sound_controls(bar->player);
	wave = get_sound_wave(bar->controls);
	time = get_sound_time(bar->controls);
	bar->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL);
	gtk_widget_set_focusable(bar->box, TRUE);
	gtk_widget_set_tooltip_text(drop, TEXT_DROP_RECORDING);
	gtk_widget_add_css_class(drop, "flat");
	gtk_widget_add_css_class(drop, "circular");
	gtk_widget_add_css_class(drop, "composer-attach");
	g_signal_connect_swapped(drop, "clicked", G_CALLBACK(drop_voice), bar);
	bar->stop_button = gtk_button_new_from_icon_name("media-playback-stop-symbolic");
	gtk_widget_set_tooltip_text(bar->stop_button, TEXT_STOP_RECORDING);
	gtk_widget_set_focus_on_click(bar->stop_button, FALSE);
	gtk_widget_add_css_class(bar->stop_button, "circular");
	gtk_widget_set_valign(bar->stop_button, GTK_ALIGN_CENTER);
	g_signal_connect_swapped(bar->stop_button, "clicked", G_CALLBACK(stop_voice), bar);
	gtk_widget_set_margin_top(time, COMPOSER_TEXT_MARGIN);
	gtk_widget_set_margin_bottom(time, COMPOSER_TEXT_MARGIN);
	gtk_widget_set_valign(time, GTK_ALIGN_CENTER);
	gtk_widget_set_hexpand(wave, TRUE);
	gtk_widget_set_valign(wave, GTK_ALIGN_CENTER);
	bar->send_button = gtk_button_new_from_icon_name("crimson-send-symbolic");
	gtk_widget_set_tooltip_text(bar->send_button, TEXT_SEND);
	gtk_widget_add_css_class(bar->send_button, "circular");
	gtk_widget_add_css_class(bar->send_button, "suggested-action");
	gtk_widget_set_valign(bar->send_button, GTK_ALIGN_CENTER);
	g_signal_connect_swapped(bar->send_button, "clicked", G_CALLBACK(send_voice), bar);
	bar->recording_sign = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_add_css_class(bar->recording_sign, "recording-sign");
	gtk_widget_set_halign(bar->recording_sign, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(bar->recording_sign, GTK_ALIGN_CENTER);
	bar->end = gtk_stack_new();
	gtk_stack_add_child(GTK_STACK(bar->end), bar->send_button);
	gtk_stack_add_child(GTK_STACK(bar->end), bar->recording_sign);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_voice_key), bar);
	g_signal_connect(keys, "key-released", G_CALLBACK(release_voice_key), bar);
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	gtk_widget_add_controller(bar->box, keys);
	gtk_box_append(GTK_BOX(bar->box), drop);
	gtk_box_append(GTK_BOX(bar->box), bar->stop_button);
	gtk_box_append(GTK_BOX(bar->box), get_play_button(bar->controls));
	gtk_box_append(GTK_BOX(bar->box), wave);
	gtk_box_append(GTK_BOX(bar->box), time);
	gtk_box_append(GTK_BOX(bar->box), bar->end);
	gtk_widget_add_css_class(bar->box, "composer-bar");
	return bar;
}


GtkWidget *get_voice_widget(VoiceBar *bar) {
	return bar->box;
}


void free_voice_bar(VoiceBar *bar) {
	free_player(bar->player);
	forget_recording(bar, FALSE);
	free_sound_controls(bar->controls);
	g_array_unref(bar->loudness);
	g_free(bar);
}
