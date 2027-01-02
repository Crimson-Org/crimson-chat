//! All sound between the microphone, the speakers and the voice chat

use std::sync::{
	LazyLock, Mutex, MutexGuard, PoisonError,
	atomic::{AtomicBool, AtomicU32, Ordering},
};

use futures_util::FutureExt;
use livekit::webrtc::{
	audio_frame::AudioFrame,
	audio_source::{AudioSourceOptions, native::NativeAudioSource},
	native::apm::AudioProcessingModule,
};
use serde::Deserialize;
use tokio::sync::watch;

use super::{
	cleaner::{Cleaner, make_processing, process},
	gate::{Gate, Way},
	mixer::Mixer,
	sound::{BLOCK, Block, RATE, SIDES, SILENCE, WideBlock},
};

#[derive(Clone, Copy, Default, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub struct Choices {
	removes_noise: bool,
	evens_level: bool,
	way: Way,
	/// How loud a voice opens the microphone, in decibels below the loudest sound there is
	limit: f32,
}

/// The microphone and the speakers each have a thread of their own in the app, which brings one block after the other.
/// Everything here is quick enough for them, and no lock is held for longer than the work on one block
pub struct Desk {
	choices: Mutex<Choices>,
	is_key_down: AtomicBool,
	echo: Mutex<AudioProcessingModule>,
	microphone: Mutex<(Cleaner, Gate)>,
	recording: Mutex<Cleaner>,
	pub mixer: Mutex<Mixer>,
	/// What the others hear of the user, and of what the computer plays
	source: NativeAudioSource,
	computer: NativeAudioSource,
	loudness: AtomicU32,
	is_heard: watch::Sender<bool>,
}

/// Made only once sound is needed, since it takes a while and most people start without
pub type LazyDesk = LazyLock<Desk>;

/// Everything here stays whole when a thread ends in the middle
pub fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
	mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

fn send(source: &NativeAudioSource, samples: &[i16], channels: usize) {
	let (num_channels, samples_per_channel) = (channels as u32, BLOCK as u32);
	let frame = AudioFrame { data: samples.into(), sample_rate: RATE, num_channels, samples_per_channel };
	// Without a queue it is done at once, and it only fails for a block of another size
	let _ = source.capture_frame(&frame).now_or_never();
}

impl Desk {
	pub fn new() -> Self {
		const USUAL_DELAY_MS: i32 = 50;
		let mut echo = make_processing(true, false);
		// From the speakers back to the microphone. The library only starts with it and then measures, so it may fail
		let _ = echo.set_stream_delay_ms(USUAL_DELAY_MS);
		Self {
			choices: Mutex::default(),
			is_key_down: AtomicBool::default(),
			echo: Mutex::new(echo),
			microphone: Mutex::new((Cleaner::new(), Gate::default())),
			recording: Mutex::new(Cleaner::new()),
			mixer: Mutex::new(Mixer::new()),
			// Without a queue, so each block goes out at once
			source: NativeAudioSource::new(AudioSourceOptions::default(), RATE, 1, 0),
			computer: NativeAudioSource::new(AudioSourceOptions::default(), RATE, SIDES as u32, 0),
			loudness: AtomicU32::new(SILENCE.to_bits()),
			is_heard: watch::Sender::new(false),
		}
	}

	pub fn choose(&self, choices: Choices) {
		*lock(&self.choices) = choices;
	}

	pub fn set_key(&self, is_down: bool) {
		self.is_key_down.store(is_down, Ordering::Relaxed);
	}

	pub fn source(&self) -> NativeAudioSource {
		self.source.clone()
	}

	pub fn computer(&self) -> NativeAudioSource {
		self.computer.clone()
	}

	/// How loud the microphone is now, as the limit counts it
	pub fn loudness(&self) -> f32 {
		f32::from_bits(self.loudness.load(Ordering::Relaxed))
	}

	/// Whether the user talks and the others hear it
	pub fn watch_heard(&self) -> watch::Receiver<bool> {
		self.is_heard.subscribe()
	}

	/// Sends a block of the microphone to the voice chat, if there is one
	pub fn take_microphone(&self, block: &mut Block) {
		let Choices { removes_noise, evens_level, way, limit } = *lock(&self.choices);
		process(&mut lock(&self.echo), block);
		let (cleaner, gate) = &mut *lock(&self.microphone);
		let loudness = cleaner.clean(block, removes_noise, evens_level);
		let is_heard = gate.pass(block, loudness, way, limit, self.is_key_down.load(Ordering::Relaxed));
		self.loudness.store(loudness.to_bits(), Ordering::Relaxed);
		self.is_heard.send_if_modified(|was_heard| std::mem::replace(was_heard, is_heard) != is_heard);
		send(&self.source, &block[..], 1);
	}

	/// Sends a block of what the computer plays to the voice chat, as it is
	pub fn take_computer(&self, block: &WideBlock) {
		send(&self.computer, block, SIDES);
	}

	/// What the speakers play next, which the microphone then leaves out
	pub fn fill_speakers(&self) -> Block {
		let block = lock(&self.mixer).mix();
		// As with the microphone, only a block of another size fails
		let _ = lock(&self.echo).process_reverse_stream(&mut block.clone(), RATE as i32, 1);
		block
	}

	/// Cleans a block of a recording of the microphone while it plays, by what the user chose
	pub fn clean_recording(&self, block: &mut Block) {
		let Choices { removes_noise, evens_level, .. } = *lock(&self.choices);
		lock(&self.recording).clean(block, removes_noise, evens_level);
	}
}
