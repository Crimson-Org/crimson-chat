//! What sound is made of here: blocks of 10 ms at the one rate that everything takes, with one channel unless they are wide

pub const RATE: u32 = 48_000;
pub const BLOCK: usize = 480;
/// How loud silence counts, in decibels below the loudest sound there is
pub const SILENCE: f32 = -100.0;

/// Left and right
pub const SIDES: usize = 2;

pub type Block = [i16; BLOCK];
/// Each sample of the left is before one of the right
pub type WideBlock = [i16; BLOCK * SIDES];

/// In decibels below the loudest sound there is, which is 0
pub fn measure_loudness(block: &Block) -> f32 {
	let power = block.iter().map(|sample| f32::from(*sample).powi(2)).sum::<f32>() / BLOCK as f32;

	(20.0 * (power.sqrt() / f32::from(i16::MAX)).log10()).max(SILENCE)
}

pub fn to_sample(value: f32) -> i16 {
	// A float too large for the type becomes its largest number
	value as i16
}
