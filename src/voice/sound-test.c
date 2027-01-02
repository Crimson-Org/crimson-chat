#include <string.h>

#include "voice/sound-test.h"

#define MILLISECONDS_PER_BLOCK 10
/* In blocks */
#define LONGEST (15 * 1000 / MILLISECONDS_PER_BLOCK)

/* Shared between the window and the two threads of the sound */
static struct {
	GMutex lock;
	SoundTestStage stage;
	/* Room for the longest recording, or NULL */
	gint16 (*blocks)[VOICE_BLOCK];
	guint recorded, played;
} test;


SoundTestStage get_sound_test_stage(void) {
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&test.lock);

	return test.stage;
}


gint64 get_sound_test_time(void) {
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&test.lock);

	return (gint64)(test.stage == SOUND_TEST_PLAYING ? test.played : test.recorded) * MILLISECONDS_PER_BLOCK;
}


void record_sound_test(void) {
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&test.lock);

	if (!test.blocks)
		test.blocks = g_malloc_n(LONGEST, sizeof(*test.blocks));
	test.recorded = 0;
	test.stage = SOUND_TEST_RECORDING;
}


void play_sound_test(void) {
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&test.lock);

	test.played = 0;
	test.stage = SOUND_TEST_PLAYING;
}


void stop_sound_test(void) {
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&test.lock);

	test.stage = test.recorded > 0 ? SOUND_TEST_READY : SOUND_TEST_EMPTY;
}


void forget_sound_test(void) {
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&test.lock);

	test.stage = SOUND_TEST_EMPTY;
	test.recorded = 0;
	g_clear_pointer(&test.blocks, g_free);
}


void hear_for_sound_test(gint16 *block) {
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&test.lock);

	if (test.stage == SOUND_TEST_PLAYING)
		memset(block, 0, sizeof(*test.blocks));
	if (test.stage != SOUND_TEST_RECORDING)
		return;
	memcpy(test.blocks[test.recorded++], block, sizeof(*test.blocks));
	if (test.recorded == LONGEST)
		test.stage = SOUND_TEST_READY;
}


void fill_from_sound_test(Engine *engine, gint16 *block) {
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&test.lock);

	if (test.stage != SOUND_TEST_PLAYING)
		return;
	memcpy(block, test.blocks[test.played++], sizeof(*test.blocks));
	voice_clean_recording(engine, block);
	if (test.played == test.recorded)
		test.stage = SOUND_TEST_READY;
}
