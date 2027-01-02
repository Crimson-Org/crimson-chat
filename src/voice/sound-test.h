#pragma once

#include "session/engine.h"

/* A few words that the user records to hear how they sound. They never leave the memory of the app */
typedef enum {
	SOUND_TEST_EMPTY,
	SOUND_TEST_RECORDING,
	SOUND_TEST_READY,
	SOUND_TEST_PLAYING,
} SoundTestStage;

/* Stops recording by itself after a while, and playing at the end */
SoundTestStage get_sound_test_stage(void);
/* How much is recorded, or is played while it plays, in milliseconds */
gint64 get_sound_test_time(void);
/* Takes the place of the one before. The microphone has to be open */
void record_sound_test(void);
/* The speakers have to be open */
void play_sound_test(void);
/* Ends the recording or the playing */
void stop_sound_test(void);
void forget_sound_test(void);

/* For the thread of the microphone, before the sound is cleaned. Nothing is heard while the recording plays, or the others
 * would hear it too */
void hear_for_sound_test(gint16 *block);
/* For the thread of the speakers. The recording is cleaned while it plays, so each choice about that is heard at once */
void fill_from_sound_test(Engine *engine, gint16 *block);
