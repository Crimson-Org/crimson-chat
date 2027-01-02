//! When the microphone is open, by voice or by a key

use serde::Deserialize;

use super::{
	sound::{BLOCK, Block, to_sample},
	speech::Speech,
};

#[derive(Clone, Copy, Debug, Default, PartialEq, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Way {
	/// While the voice is louder than the limit
	#[default]
	Voice,
	HoldToTalk,
	HoldToMute,
	/// Until the user mutes it, which the key does too
	Always,
}

#[derive(Default)]
pub struct Gate {
	speech: Speech,
	is_open: bool,
}

impl Gate {
	/// Lets the block through or silences it, and says whether the others hear the user now. The loudness is that of the
	/// cleaned voice
	pub fn pass(&mut self, block: &mut Block, loudness: f32, way: Way, limit: f32, is_key_down: bool) -> bool {
		let is_talking = self.speech.hear(loudness, if way == Way::Voice { limit } else { Speech::USUAL_LIMIT });
		let was_open = self.is_open;
		self.is_open = match way {
			Way::Voice => is_talking,
			Way::HoldToTalk => is_key_down,
			Way::HoldToMute => !is_key_down,
			Way::Always => true,
		};
		// An edge in the sound would click, so the block where it changes fades
		for (place, sample) in block.iter_mut().enumerate() {
			let done = (place + 1) as f32 / BLOCK as f32;
			let share = match (was_open, self.is_open) {
				(true, true) => 1.0,
				(false, true) => done,
				(true, false) => 1.0 - done,
				(false, false) => 0.0,
			};
			*sample = to_sample(f32::from(*sample) * share);
		}
		self.is_open && is_talking
	}
}
