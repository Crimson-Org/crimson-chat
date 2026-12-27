#pragma once

#include <glib.h>

/* Records the microphone to an Opus file */
typedef struct Recorder Recorder;

typedef struct {
	/* How loud it is now, from 0 to 1, many times a second */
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
