//! Puts the sound of everyone in a voice chat together, each at the volume that the user gave them

use std::collections::VecDeque;

use super::{
	limiter::Limiter,
	sound::{BLOCK, Block, SILENCE, measure_loudness, to_sample},
};

/// The sound of one device of a person
struct Voice {
	id: u64,
	user: String,
	waiting: VecDeque<Block>,
	/// Of what plays now, before the volume
	loudness: f32,
	/// Whether enough waited to begin, so the next late block does not leave a gap
	is_flowing: bool,
	/// What the last block ended with
	volume: f32,
	wanted_volume: f32,
	limiter: Limiter,
}

impl Voice {
	const USUAL: usize = 2;
	const MOST: usize = 6;
	const QUIET: f32 = -60.0;

	/// The speakers and the sender never run at exactly the same speed, so the pauses in speech get a block more or less
	fn take(&mut self) -> Option<Block> {
		self.is_flowing |= self.waiting.len() >= Self::USUAL;
		if !self.is_flowing {
			return None;
		}
		let is_pause = self.waiting.front().is_some_and(|next| measure_loudness(next) < Self::QUIET);
		if is_pause && self.waiting.len() < Self::USUAL {
			return None;
		}
		if is_pause && self.waiting.len() > Self::USUAL {
			self.waiting.pop_front();
		}
		let block = self.waiting.pop_front();
		self.is_flowing = block.is_some();
		block
	}
}

pub struct Mixer {
	voices: Vec<Voice>,
	last_id: u64,
	limiter: Limiter,
}

impl Mixer {
	pub fn new() -> Self {
		Self { voices: Vec::new(), last_id: 0, limiter: Limiter::new() }
	}

	pub fn add(&mut self, user: String, volume: f32) -> u64 {
		self.last_id += 1;
		self.voices.push(Voice {
			id: self.last_id,
			user,
			waiting: VecDeque::with_capacity(Voice::MOST),
			loudness: SILENCE,
			is_flowing: false,
			volume,
			wanted_volume: volume,
			limiter: Limiter::new(),
		});
		self.last_id
	}

	pub fn remove(&mut self, id: u64) {
		self.voices.retain(|voice| voice.id != id);
	}

	fn find(&mut self, id: u64) -> Option<&mut Voice> {
		self.voices.iter_mut().find(|voice| voice.id == id)
	}

	/// How loud a person is now, in decibels below the loudest sound there is
	pub fn loudness(&self, user: &str) -> f32 {
		self.voices.iter().filter(|voice| voice.user == user).map(|voice| voice.loudness).fold(SILENCE, f32::max)
	}

	/// 1 leaves the sound as it is
	pub fn set_volume(&mut self, id: u64, volume: f32) {
		if let Some(voice) = self.find(id) {
			voice.wanted_volume = volume;
		}
	}

	/// Takes the next block of a voice. The oldest one goes when the speakers stand still
	pub fn push(&mut self, id: u64, block: Block) {
		if let Some(voice) = self.find(id) {
			if voice.waiting.len() == Voice::MOST {
				voice.waiting.pop_front();
			}
			voice.waiting.push_back(block);
		}
	}

	/// What the speakers play next
	pub fn mix(&mut self) -> Block {
		let mut sum = [0.0; BLOCK];
		for voice in &mut self.voices {
			let block = voice.take().unwrap_or([0; BLOCK]);
			voice.loudness = measure_loudness(&block);
			let (start, change) = (voice.volume, voice.wanted_volume - voice.volume);
			let mut sound: [f32; BLOCK] = std::array::from_fn(|place| {
				f32::from(block[place]) * (start + change * (place + 1) as f32 / BLOCK as f32)
			});
			voice.volume = voice.wanted_volume;
			voice.limiter.limit(&mut sound);
			for (sum, sample) in sum.iter_mut().zip(sound) {
				*sum += sample;
			}
		}
		self.limiter.limit(&mut sum);
		sum.map(to_sample)
	}
}
