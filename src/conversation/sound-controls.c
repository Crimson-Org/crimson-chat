#include "common/widgets/loading.h"
#include "conversation/labels.h"
#include "conversation/sound-controls.h"
#include "lang/en.h"
#include "media/wave.h"

/* What the button shows, which it sets only when it changes */
typedef enum {
	SOUND_UNSET,
	SOUND_PAUSED,
	SOUND_LOADING,
	SOUND_PLAYING,
} SoundLook;

struct SoundControls {
	Player *player;
	GtkWidget *button, *wave, *time;
	char *file;
	gint64 duration;
	SoundLook look;
};


static void click_play(GtkButton *button, SoundControls *controls) {
	toggle_playing(controls->player, controls->file);
}


static void click_wave(GtkGestureClick *click, int presses, double x, double y, SoundControls *controls) {
	seek_playing(controls->player, controls->file, CLAMP(x / gtk_widget_get_width(controls->wave), 0, 1));
}


static gboolean press_wave_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state,
	SoundControls *controls) {
	const double STEP_MILLISECONDS = 5000;
	PlayState playing = get_play_state(controls->player, controls->file);

	if ((key != GDK_KEY_Left && key != GDK_KEY_Right) || playing.duration <= 0)
		return GDK_EVENT_PROPAGATE;
	double place = (double)playing.position + (key == GDK_KEY_Right ? STEP_MILLISECONDS : -STEP_MILLISECONDS);
	seek_playing(controls->player, controls->file, CLAMP(place / (double)playing.duration, 0, 1));
	return GDK_EVENT_STOP;
}


SoundControls *create_sound_controls(Player *player) {
	SoundControls *controls = g_new0(SoundControls, 1);
	GtkGesture *click = gtk_gesture_click_new();
	GtkEventController *keys = gtk_event_controller_key_new();

	controls->player = player;
	controls->button = gtk_button_new();
	gtk_widget_set_focus_on_click(controls->button, FALSE);
	gtk_widget_add_css_class(controls->button, "circular");
	gtk_widget_set_valign(controls->button, GTK_ALIGN_CENTER);
	g_signal_connect(controls->button, "clicked", G_CALLBACK(click_play), controls);
	controls->wave = create_wave();
	g_signal_connect(click, "released", G_CALLBACK(click_wave), controls);
	gtk_widget_add_controller(controls->wave, GTK_EVENT_CONTROLLER(click));
	gtk_widget_set_cursor_from_name(controls->wave, "pointer");
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_wave_key), controls);
	gtk_widget_add_controller(controls->wave, keys);
	controls->time = create_label("message-file-size");
	gtk_widget_add_css_class(controls->time, "numeric");
	gtk_label_set_wrap(GTK_LABEL(controls->time), FALSE);
	return controls;
}


void free_sound_controls(SoundControls *controls) {
	g_free(controls->file);
	g_free(controls);
}


GtkWidget *get_play_button(SoundControls *controls) {
	return controls->button;
}


GtkWidget *get_sound_wave(SoundControls *controls) {
	return controls->wave;
}


GtkWidget *get_sound_time(SoundControls *controls) {
	return controls->time;
}


static void show_look(SoundControls *controls, SoundLook look) {
	if (controls->look == look)
		return;
	controls->look = look;
	if (look == SOUND_LOADING)
		gtk_button_set_child(GTK_BUTTON(controls->button), create_loading_spinner());
	else
		gtk_button_set_icon_name(GTK_BUTTON(controls->button),
			look == SOUND_PLAYING ? "media-playback-pause-symbolic" : "media-playback-start-symbolic");
	gtk_widget_set_tooltip_text(controls->button, look == SOUND_PLAYING ? TEXT_PAUSE : TEXT_PLAY);
}


void refresh_sound_controls(SoundControls *controls) {
	PlayState state = get_play_state(controls->player, controls->file);
	gint64 duration = state.duration > 0 ? state.duration : controls->duration;
	g_autofree char *time = describe_length(state.position > 0 ? state.position : duration);

	show_look(controls, state.is_loading ? SOUND_LOADING : state.is_playing ? SOUND_PLAYING : SOUND_PAUSED);
	set_wave_progress(controls->wave, duration > 0 ? (double)state.position / (double)duration : 0);
	gtk_accessible_update_property(GTK_ACCESSIBLE(controls->wave), GTK_ACCESSIBLE_PROPERTY_VALUE_MAX, (double)duration,
		GTK_ACCESSIBLE_PROPERTY_VALUE_NOW, (double)state.position, GTK_ACCESSIBLE_PROPERTY_VALUE_TEXT, time, -1);
	gtk_label_set_text(GTK_LABEL(controls->time), time);
	gtk_widget_set_visible(controls->time, duration > 0);
}


void show_sound_controls(SoundControls *controls, const Sound *sound) {
	g_set_str(&controls->file, sound->file);
	controls->duration = sound->duration;
	set_wave_loudness(controls->wave, sound->loudness, sound->count);
	refresh_sound_controls(controls);
}
