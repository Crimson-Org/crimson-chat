//! Keeps sound from clipping, however much it is boosted, without an audible change

use super::sound::BLOCK;

/// Looks one millisecond ahead, so the sound is already lower when a loud part comes
pub struct Limiter {
	waiting: [f32; Self::PIECE],
	waiting_peak: f32,
	gain: f32,
}

impl Limiter {
	const PIECE: usize = BLOCK / 10;
	const CEILING: f32 = 29_000.0;
	/// How fast the sound comes back after a loud part, for each piece
	const RECOVERY: f32 = 1.01;

	pub fn new() -> Self {
		Self { waiting: [0.0; Self::PIECE], waiting_peak: 0.0, gain: 1.0 }
	}

	pub fn limit(&mut self, samples: &mut [f32; BLOCK]) {
		for piece in samples.chunks_exact_mut(Self::PIECE) {
			let peak = piece.iter().fold(0.0, |peak: f32, sample| peak.max(sample.abs()));
			// Both pieces that touch this moment fit below the ceiling with it, so everything between two such moments does
			let fitting = Self::CEILING / self.waiting_peak.max(peak).max(Self::CEILING);
			let end = fitting.min(self.gain * Self::RECOVERY);
			for (place, (sample, waiting)) in piece.iter_mut().zip(&mut self.waiting).enumerate() {
				let gain = self.gain + (end - self.gain) * (place + 1) as f32 / Self::PIECE as f32;
				*sample = std::mem::replace(waiting, *sample) * gain;
			}
			(self.waiting_peak, self.gain) = (peak, end);
		}
	}
}
