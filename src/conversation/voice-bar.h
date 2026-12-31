#pragma once

#include "conversation/sound-controls.h"
#include "media/media-cache.h"
#include "session/session.h"

/* Around one line, it makes the message box as high as the buttons beside it. The voice bar has it too, so the box can
 * give way to it without a jump */
#define COMPOSER_TEXT_MARGIN 11

typedef struct {
	/* The file of the recording, named by its path, is no longer the bar's */
	void (*send)(const Sound *recording, gpointer data);
	/* The recording is over, sent or not, and the reason says what went wrong, or is NULL */
	void (*ended)(const char *problem, gpointer data);
} VoiceEvents;

/* Records a voice message, and shows how long and how loud it is. Once the user stops, they can listen to it and send it,
 * and they can drop it at any time */
typedef struct VoiceBar VoiceBar;

VoiceBar *create_voice_bar(Session *session, MediaCache *media, const VoiceEvents *events, gpointer data);
void free_voice_bar(VoiceBar *bar);
GtkWidget *get_voice_widget(VoiceBar *bar);
void start_voice(VoiceBar *bar);
/* The user holds the button that started the recording. Letting go of it ends the recording, and sends it when the
 * pointer is still over the bar */
void hold_voice(VoiceBar *bar, gboolean is_over_bar);
void let_go_of_voice(VoiceBar *bar);
/* Drops the recording, if there is one */
void drop_voice(VoiceBar *bar);
