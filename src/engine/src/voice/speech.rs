//! Whether someone talks, from how loud each block of their sound is

/// Talking starts at a limit, and goes on through the short pauses between words
#[derive(Default)]
pub struct Speech {
	is_on: bool,
	quiet_blocks: u32,
}

impl Speech {
	/// LiveKit tells other apps who talks by the same limit, which is above the noise of most microphones
	pub const USUAL_LIMIT: f32 = -35.0;
	const LONGEST_PAUSE: u32 = 30;
	/// How far below the limit talking may fall, so a voice around the limit does not start and stop all the time
	const SLACK: f32 = 3.0;

	pub fn hear(&mut self, loudness: f32, limit: f32) -> bool {
		if loudness >= limit || (self.is_on && loudness >= limit - Self::SLACK) {
			(self.is_on, self.quiet_blocks) = (true, 0);
		} else {
			self.quiet_blocks += 1;
			self.is_on &= self.quiet_blocks < Self::LONGEST_PAUSE;
		}
		self.is_on
	}
}
