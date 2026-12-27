#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "conversation/sound-row.h"
#include "conversation/upload-ring.h"
#include "lang/en.h"
#include "media/wave.h"

/* What the button shows, which it sets only when it changes */
typedef enum {
	SOUND_UNSET,
	SOUND_PAUSED,
	SOUND_LOADING,
	SOUND_PLAYING,
} SoundLook;

struct SoundRow {
	Player *player;
	GtkWidget *box, *ring, *button, *name, *wave, *time;
	CrimsonMessage *message;
	SoundLook look;
	gboolean is_uploading;
};


static void free_sound_row(gpointer data) {
	SoundRow *row = data;

	g_clear_object(&row->message);
	g_free(row);
}


static void click_play(GtkButton *button, SoundRow *row) {
	toggle_playing(row->player, row->message->media_file);
}


static void click_wave(GtkGestureClick *click, int presses, double x, double y, SoundRow *row) {
	seek_playing(row->player, row->message->media_file, CLAMP(x / gtk_widget_get_width(row->wave), 0, 1));
}


static gboolean press_wave_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state, SoundRow *row) {
	const double STEP_MILLISECONDS = 5000;
	PlayState playing = get_play_state(row->player, row->message->media_file);

	if ((key != GDK_KEY_Left && key != GDK_KEY_Right) || playing.duration <= 0)
		return GDK_EVENT_PROPAGATE;
	double place = (double)playing.position + (key == GDK_KEY_Right ? STEP_MILLISECONDS : -STEP_MILLISECONDS);
	seek_playing(row->player, row->message->media_file, CLAMP(place / (double)playing.duration, 0, 1));
	return GDK_EVENT_STOP;
}


SoundRow *create_sound_row(Player *player, GCallback stop_upload, gpointer data) {
	const int RING_SIZE = 34;
	SoundRow *row = g_new0(SoundRow, 1);
	GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_HAIRLINE);
	GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkGesture *click = gtk_gesture_click_new();

	row->player = player;
	row->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	row->button = gtk_button_new();
	gtk_widget_set_focus_on_click(row->button, FALSE);
	gtk_widget_add_css_class(row->button, "circular");
	gtk_widget_set_valign(row->button, GTK_ALIGN_CENTER);
	g_signal_connect(row->button, "clicked", G_CALLBACK(click_play), row);
	row->name = create_label("message-file-name");
	gtk_label_set_wrap(GTK_LABEL(row->name), FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(row->name), PANGO_ELLIPSIZE_MIDDLE);
	row->wave = create_wave();
	g_signal_connect(click, "released", G_CALLBACK(click_wave), row);
	gtk_widget_add_controller(row->wave, GTK_EVENT_CONTROLLER(click));
	gtk_widget_set_cursor_from_name(row->wave, "pointer");
	GtkEventController *keys = gtk_event_controller_key_new();
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_wave_key), row);
	gtk_widget_add_controller(row->wave, keys);
	row->time = create_label("message-file-size");
	gtk_widget_add_css_class(row->time, "numeric");
	gtk_label_set_wrap(GTK_LABEL(row->time), FALSE);
	gtk_box_append(GTK_BOX(line), row->wave);
	gtk_box_append(GTK_BOX(line), row->time);
	gtk_box_append(GTK_BOX(texts), row->name);
	gtk_box_append(GTK_BOX(texts), line);
	row->ring = create_upload_ring(RING_SIZE, stop_upload, data);
	gtk_box_append(GTK_BOX(row->box), row->ring);
	gtk_box_append(GTK_BOX(row->box), row->button);
	gtk_box_append(GTK_BOX(row->box), texts);
	gtk_widget_add_css_class(row->box, "message-file");
	gtk_widget_add_css_class(row->box, "upload-area");
	g_object_set_data_full(G_OBJECT(row->box), "sound-row", row, free_sound_row);
	return row;
}


GtkWidget *get_sound_widget(SoundRow *row) {
	return row->box;
}


static void show_look(SoundRow *row, SoundLook look) {
	if (row->look == look)
		return;
	row->look = look;
	if (look == SOUND_LOADING)
		gtk_button_set_child(GTK_BUTTON(row->button), create_loading_spinner());
	else
		gtk_button_set_icon_name(GTK_BUTTON(row->button),
			look == SOUND_PLAYING ? "media-playback-pause-symbolic" : "media-playback-start-symbolic");
	gtk_widget_set_tooltip_text(row->button, look == SOUND_PLAYING ? TEXT_PAUSE : TEXT_PLAY);
}


void refresh_sound(SoundRow *row) {
	PlayState state = get_play_state(row->player, row->message->media_file);
	gint64 duration = state.duration > 0 ? state.duration : row->message->media_duration;
	g_autofree char *time = describe_length(state.position > 0 ? state.position : duration);

	show_look(row, state.is_loading ? SOUND_LOADING : state.is_playing ? SOUND_PLAYING : SOUND_PAUSED);
	set_wave_progress(row->wave, duration > 0 ? (double)state.position / duration : 0);
	gtk_accessible_update_property(GTK_ACCESSIBLE(row->wave), GTK_ACCESSIBLE_PROPERTY_VALUE_MAX, (double)duration,
		GTK_ACCESSIBLE_PROPERTY_VALUE_NOW, (double)state.position, GTK_ACCESSIBLE_PROPERTY_VALUE_TEXT, time, -1);
	gtk_label_set_text(GTK_LABEL(row->time), time);
	gtk_widget_set_visible(row->time, duration > 0);
	/* A voice message is so small, and its bubble so narrow, that only the ring shows */
	if (!row->is_uploading || row->message->is_voice)
		return;
	g_autofree char *sent = describe_upload(row->message);
	gtk_label_set_text(GTK_LABEL(row->time), sent);
	gtk_widget_set_visible(row->time, TRUE);
}


void show_sound_upload(SoundRow *row, gboolean is_uploading) {
	row->is_uploading = is_uploading;
	gtk_widget_set_visible(row->ring, is_uploading);
	gtk_widget_set_visible(row->button, !is_uploading);
	if (is_uploading)
		set_upload_progress(row->ring, (double)row->message->upload_sent / (double)row->message->upload_total);
	refresh_sound(row);
}


void show_sound(SoundRow *row, CrimsonMessage *message) {
	g_set_object(&row->message, message);
	gtk_widget_set_sensitive(row->ring, TRUE);
	gtk_label_set_text(GTK_LABEL(row->name), message->media_name);
	gtk_widget_set_visible(row->name, !message->is_voice);
	set_wave_loudness(row->wave, (const double *)message->media_waveform->data, message->media_waveform->len);
	refresh_sound(row);
}
