//! What GTK does not tell about a picture: how large it is and how the camera was held, before it is decoded, and the
//! frames of one that moves, since GTK reads only the first

use std::{collections::VecDeque, io::Cursor};

use glib::{Bytes, translate::{ToGlibPtr, from_glib_none}};
use image::{
	AnimationDecoder, Frame, Frames, ImageDecoder, ImageError, ImageFormat, ImageReader, ImageResult, Limits,
	codecs::{gif::GifDecoder, png::PngDecoder, webp::WebPDecoder},
	metadata::Orientation,
};

/// A stranger names the size of a picture, and each frame takes four bytes for a pixel
fn limited<D: ImageDecoder>(mut decoder: D) -> ImageResult<D> {
	const LONGEST_SIDE: u32 = 4096;
	let mut limits = Limits::default();
	limits.max_image_width = Some(LONGEST_SIDE);
	limits.max_image_height = Some(LONGEST_SIDE);
	decoder.set_limits(limits)?;
	Ok(decoder)
}

fn read_frames(bytes: &Bytes) -> Option<Frames<'static>> {
	let reader = Cursor::new(bytes.clone());
	match image::guess_format(bytes).ok()? {
		ImageFormat::Gif => Some(GifDecoder::new(reader).and_then(limited).ok()?.into_frames()),
		ImageFormat::Png => Some(PngDecoder::new(reader).and_then(limited).ok()?.apng().ok()?.into_frames()),
		ImageFormat::WebP => Some(WebPDecoder::new(reader).and_then(limited).ok()?.into_frames()),
		_ => None,
	}
}

/// What to know about a picture before GTK decodes it
#[repr(C)]
#[derive(Debug, PartialEq, Eq)]
pub enum PictureKind {
	Plain,
	/// The camera was held sideways, which only the file's notes say
	Turned,
	/// A small file can hold a picture that fills the memory
	TooLarge,
}

/// A picture of another format is plain, since GTK leaves those to loaders with limits of their own
pub fn inspect_picture(bytes: Bytes) -> PictureKind {
	const MOST_PIXELS: u64 = 100_000_000;
	let Ok(reader) = ImageReader::new(Cursor::new(bytes)).with_guessed_format() else { return PictureKind::Plain };
	let mut decoder = match reader.into_decoder() {
		Ok(decoder) => decoder,
		Err(ImageError::Limits(_)) => return PictureKind::TooLarge,
		Err(_) => return PictureKind::Plain,
	};
	let (width, height) = decoder.dimensions();
	if u64::from(width) * u64::from(height) > MOST_PIXELS {
		return PictureKind::TooLarge;
	}
	match decoder.orientation() {
		Ok(Orientation::NoTransforms) | Err(_) => PictureKind::Plain,
		Ok(_) => PictureKind::Turned,
	}
}

/// # Safety
/// The bytes must be a GBytes
#[unsafe(no_mangle)]
pub unsafe extern "C" fn picture_inspect(bytes: *mut glib::ffi::GBytes) -> PictureKind {
	// SAFETY: the caller passes a GBytes, which this takes a reference to
	inspect_picture(unsafe { from_glib_none(bytes) })
}

/// Reads one frame after the other and starts over at the end, so only the frames in use take memory
pub struct Animation {
	bytes: Bytes,
	/// Read to learn that there is more than one, and not shown yet
	first: VecDeque<Frame>,
	frames: Frames<'static>,
}

impl Animation {
	/// None for a picture that stands still
	pub fn open(bytes: Bytes) -> Option<Self> {
		const FEWEST_FRAMES: usize = 2;
		let mut frames = read_frames(&bytes)?;
		let first: VecDeque<Frame> = frames.by_ref().take(FEWEST_FRAMES).map_while(Result::ok).collect();
		(first.len() == FEWEST_FRAMES).then_some(Self { bytes, first, frames })
	}

	pub fn read_next(&mut self) -> Option<Frame> {
		if let Some(frame) = self.first.pop_front() {
			return Some(frame);
		}
		if let Some(Ok(frame)) = self.frames.next() {
			return Some(frame);
		}
		// The end, or a file cut short, which then repeats what it has
		self.frames = read_frames(&self.bytes)?;
		self.frames.next()?.ok()
	}
}

/// Browsers show a frame that names next to no time for this long, and people make their pictures for that
fn read_milliseconds(frame: &Frame) -> u32 {
	const LEAST: u32 = 10;
	const INSTEAD: u32 = 100;
	let (numerator, denominator) = frame.delay().numer_denom_ms();
	Some(numerator / denominator.max(1)).filter(|&milliseconds| milliseconds > LEAST).unwrap_or(INSTEAD)
}

/// Opens the picture in the bytes, or gives NULL for one that stands still
///
/// # Safety
/// The bytes must be a GBytes
#[unsafe(no_mangle)]
pub unsafe extern "C" fn animation_open(bytes: *mut glib::ffi::GBytes) -> *mut Animation {
	// SAFETY: the caller passes a GBytes, which this takes a reference to
	let bytes: Bytes = unsafe { from_glib_none(bytes) };
	Animation::open(bytes).map_or(std::ptr::null_mut(), |animation| Box::into_raw(Box::new(animation)))
}

/// Gives the pixels of the next frame, four bytes of red, green, blue and alpha each, or NULL when it cannot be read
///
/// # Safety
/// The animation must come from animation_open and be in use on no other thread, and the rest must point to an u32
#[unsafe(no_mangle)]
pub unsafe extern "C" fn animation_read_next(
	animation: *mut Animation, width: *mut u32, height: *mut u32, milliseconds: *mut u32,
) -> *mut glib::ffi::GBytes {
	// SAFETY: the caller passes an animation that only it uses now
	let Some(frame) = unsafe { &mut *animation }.read_next() else {
		return std::ptr::null_mut();
	};
	// SAFETY: the caller passes places for the numbers
	unsafe {
		*width = frame.buffer().width();
		*height = frame.buffer().height();
		*milliseconds = read_milliseconds(&frame);
	}
	Bytes::from_owned(frame.into_buffer().into_raw()).to_glib_full()
}

/// # Safety
/// The animation must come from animation_open, and is gone afterwards
#[unsafe(no_mangle)]
pub unsafe extern "C" fn animation_free(animation: *mut Animation) {
	if !animation.is_null() {
		// SAFETY: the caller passes an animation from animation_open and never uses it again
		drop(unsafe { Box::from_raw(animation) });
	}
}
