#pragma once

#include <glib.h>

/* How often a recorder tells how loud it is, in milliseconds */
#define RECORDER_INTERVAL 50
/* How long the sound fades in, in milliseconds. A recording that ends before that has no sound to keep */
#define RECORDER_FADE 200

/* Records the microphone to an Opus file. The sound fades in and out, so neither the click that starts or stops it nor
 * the pop of a microphone that wakes up is heard */
typedef struct Recorder Recorder;

typedef struct {
	/* How loud the next stretch of RECORDER_INTERVAL is, from 0 to 1 */
	void (*heard)(double loudness, gpointer data);
	/* The file is whole, after finish_recording */
	void (*finished)(gpointer data);
	/* There is no microphone, or it stopped */
	void (*failed)(gpointer data);
} RecorderEvents;

/* NULL when the system cannot record at all */
Recorder *start_recording(const char *path, const RecorderEvents *events, gpointer data);
void finish_recording(Recorder *recorder);
/* Stops at once, and tells no more */
void free_recorder(Recorder *recorder);
