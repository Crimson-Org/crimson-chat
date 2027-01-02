//! Takes the noise out of a voice and evens how loud it is

use std::collections::VecDeque;

use livekit::webrtc::native::apm::AudioProcessingModule;
use nnnoiseless::DenoiseState;

use super::sound::{BLOCK, Block, RATE, measure_loudness, to_sample};

/// A part of the library's sound processing, which takes one block at a time
pub fn make_processing(removes_echo: bool, evens_level: bool) -> AudioProcessingModule {
	let (cuts_rumble, removes_noise) = (removes_echo, false);

	AudioProcessingModule::new(removes_echo, evens_level, cuts_rumble, removes_noise)
}

/// The library only refuses a block of another size or rate, and then leaves it as it was
pub fn process(processing: &mut AudioProcessingModule, block: &mut Block) {
	let _ = processing.process_stream(block, RATE as i32, 1);
}

pub struct Cleaner {
	noise: Box<DenoiseState<'static>>,
	level: AudioProcessingModule,
}

impl Cleaner {
	pub fn new() -> Self {
		Self { noise: DenoiseState::new(), level: make_processing(false, true) }
	}

	/// Returns how loud the voice was before it was evened, so a limit for it stays where the user put it
	pub fn clean(&mut self, block: &mut Block, removes_noise: bool, evens_level: bool) -> f32 {
		if removes_noise {
			let mut clean = [0.0; BLOCK];
			self.noise.process_frame(&mut clean, &block.map(f32::from));
			*block = clean.map(to_sample);
		}
		let loudness = measure_loudness(block);
		if evens_level {
			process(&mut self.level, block);
		}
		loudness
	}
}

/// Cleans a voice message while it is recorded, whose sound comes in pieces of any size and leaves one block later
pub struct MessageCleaner {
	cleaner: Cleaner,
	removes_noise: bool,
	evens_level: bool,
	waiting: Vec<i16>,
	cleaned: VecDeque<i16>,
}

impl MessageCleaner {
	pub fn new(removes_noise: bool, evens_level: bool) -> Self {
		Self { cleaner: Cleaner::new(), removes_noise, evens_level, waiting: Vec::new(), cleaned: [0; BLOCK].into() }
	}

	pub fn clean(&mut self, samples: &mut [i16]) {
		self.waiting.extend_from_slice(samples);
		let whole = self.waiting.len() / BLOCK * BLOCK;
		for mut block in self.waiting.drain(..whole).as_slice().as_chunks::<BLOCK>().0.iter().copied() {
			self.cleaner.clean(&mut block, self.removes_noise, self.evens_level);
			self.cleaned.extend(block);
		}
		// One block waits from the start, so there is always enough
		for (cleaned, sample) in self.cleaned.drain(..samples.len()).zip(samples) {
			*sample = cleaned;
		}
	}
}
