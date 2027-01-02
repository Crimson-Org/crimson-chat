#pragma once

#include "session/engine.h"

/* Everything that other apps play, on its way to the engine until it is closed. This app stays out of it, so nobody in a voice
 * chat hears themselves */
typedef struct ComputerSound ComputerSound;

/* NULL when the computer has no PipeWire */
ComputerSound *open_computer_sound(Engine *engine);
void close_computer_sound(ComputerSound *sound);
