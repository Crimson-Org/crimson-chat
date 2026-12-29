#pragma once

#include <gtk/gtk.h>

/* Around one line, it makes the message box as high as the buttons beside it. The voice bar has it too, so the box can
 * give way to it without a jump */
#define COMPOSER_TEXT_MARGIN 11

/* A finished recording: its file, its length in milliseconds and its loudness along the way, from 0 to 1 */
typedef struct {
	const char *path;
	gint64 duration;
	const double *loudness;
	guint count;
} VoiceRecording;

typedef struct {
	void (*send)(const VoiceRecording *recording, gpointer data);
	/* The recording is over, sent or not, and the reason says what went wrong, or is NULL */
	void (*ended)(const char *problem, gpointer data);
} VoiceEvents;

/* Records a voice message, and shows how long and how loud it is, with a way to send it and one to drop it */
typedef struct VoiceBar VoiceBar;

VoiceBar *create_voice_bar(const VoiceEvents *events, gpointer data);
void free_voice_bar(VoiceBar *bar);
GtkWidget *get_voice_widget(VoiceBar *bar);
void start_voice(VoiceBar *bar);
/* Drops the recording, if there is one */
void drop_voice(VoiceBar *bar);
