#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "conversation/sound-controls.h"
#include "conversation/sound-row.h"
#include "conversation/upload-ring.h"

struct SoundRow {
	SoundControls *controls;
	GtkWidget *box, *ring, *name;
	CrimsonMessage *message;
	gboolean is_uploading;
};


static void free_sound_row(gpointer data) {
	SoundRow *row = data;

	free_sound_controls(row->controls);
	g_clear_object(&row->message);
	g_free(row);
}


SoundRow *create_sound_row(Player *player, GCallback stop_upload, gpointer data) {
	const int RING_SIZE = 34;
	SoundRow *row = g_new0(SoundRow, 1);
	GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_HAIRLINE);
	GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	row->controls = create_sound_controls(player);
	row->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	row->name = create_label("message-file-name");
	gtk_label_set_wrap(GTK_LABEL(row->name), FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(row->name), PANGO_ELLIPSIZE_MIDDLE);
	gtk_box_append(GTK_BOX(line), get_sound_wave(row->controls));
	gtk_box_append(GTK_BOX(line), get_sound_time(row->controls));
	gtk_box_append(GTK_BOX(texts), row->name);
	gtk_box_append(GTK_BOX(texts), line);
	row->ring = create_upload_ring(RING_SIZE, stop_upload, data);
	gtk_box_append(GTK_BOX(row->box), row->ring);
	gtk_box_append(GTK_BOX(row->box), get_play_button(row->controls));
	gtk_box_append(GTK_BOX(row->box), texts);
	gtk_widget_add_css_class(row->box, "message-file");
	gtk_widget_add_css_class(row->box, "upload-area");
	g_object_set_data_full(G_OBJECT(row->box), "sound-row", row, free_sound_row);
	return row;
}


GtkWidget *get_sound_widget(SoundRow *row) {
	return row->box;
}


void refresh_sound(SoundRow *row) {
	GtkWidget *time = get_sound_time(row->controls);

	refresh_sound_controls(row->controls);
	/* A voice message is so small, and its bubble so narrow, that only the ring shows */
	if (!row->is_uploading || row->message->is_voice)
		return;
	g_autofree char *sent = describe_upload(row->message);
	gtk_label_set_text(GTK_LABEL(time), sent);
	gtk_widget_set_visible(time, TRUE);
}


void show_sound_upload(SoundRow *row, gboolean is_uploading) {
	row->is_uploading = is_uploading;
	gtk_widget_set_visible(row->ring, is_uploading);
	gtk_widget_set_visible(get_play_button(row->controls), !is_uploading);
	if (is_uploading)
		set_upload_progress(row->ring, (double)row->message->upload_sent / (double)row->message->upload_total);
	refresh_sound(row);
}


void show_sound(SoundRow *row, CrimsonMessage *message) {
	g_set_object(&row->message, message);
	gtk_widget_set_sensitive(row->ring, TRUE);
	gtk_label_set_text(GTK_LABEL(row->name), message->media_name);
	gtk_widget_set_visible(row->name, !message->is_voice);
	show_sound_controls(row->controls, &(Sound){message->media_file, message->media_duration,
		(const double *)message->media_waveform->data, message->media_waveform->len});
	refresh_sound(row);
}
