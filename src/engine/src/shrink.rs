//! Pictures as people send them: no larger than others need, turned the right way, and without what the camera noted, such
//! as where a photo was taken

use std::{io::{BufRead, Cursor, Seek}, path::Path, sync::{Mutex, PoisonError}};

use image::{
	DynamicImage, ImageDecoder, ImageEncoder, ImageError, ImageFormat, ImageReader, ImageResult, Limits,
	codecs::{jpeg::JpegEncoder, png::{PngDecoder, PngEncoder}, webp::WebPDecoder},
	imageops::FilterType,
};

pub struct Drawing {
	pub bytes: Vec<u8>,
	pub format: ImageFormat,
	pub width: u32,
	pub height: u32,
}

impl Drawing {
	/// The name of the file it came from, with the ending of its own format. "Holiday 12.05" has none to replace
	pub fn rename(&self, name: &str) -> String {
		let ending = self.format.extensions_str().first().copied().unwrap_or_default();

		match ImageFormat::from_path(name) {
			Ok(format) if format == self.format => name.to_owned(),
			Ok(_) => Path::new(name).with_extension(ending).to_string_lossy().into_owned(),
			Err(_) => format!("{name}.{ending}"),
		}
	}
}

/// How large a picture may be, by the side that counts
struct Size {
	pick_side: fn(u32, u32) -> u32,
	most: u32,
}

/// Colours that one can see through count as much as they show, or what is clear would darken the edges beside it
fn resize_see_through(picture: DynamicImage, width: u32, height: u32) -> DynamicImage {
	const FULL: u32 = u8::MAX as u32;
	let mut large = picture.into_rgba8();
	for pixel in large.pixels_mut() {
		let [colours @ .., alpha] = &mut pixel.0;
		for colour in colours {
			*colour = (u32::from(*colour) * u32::from(*alpha) / FULL) as u8;
		}
	}

	let mut small = DynamicImage::from(large).resize_exact(width, height, FilterType::CatmullRom).into_rgba8();
	for pixel in small.pixels_mut() {
		let [colours @ .., alpha] = &mut pixel.0;
		for colour in colours {
			*colour = (u32::from(*colour) * FULL / u32::from(*alpha).max(1)).min(FULL) as u8;
		}
	}
	small.into()
}

struct Pixels {
	picture: DynamicImage,
	/// What its colours mean, which a phone's photo looks pale without
	profile: Option<Vec<u8>>,
	is_see_through: bool,
}

impl Pixels {
	/// Upright, and no larger than the size
	fn read(bytes: &[u8], size: &Size) -> ImageResult<Self> {
		/// Photos up to this size, uncompressed, are few enough at once to fit in the memory, and larger ones take turns
		const MOST_BYTES_AT_ONCE: u64 = 80 << 20;
		static LARGE: Mutex<()> = Mutex::new(());
		let mut decoder = ImageReader::new(Cursor::new(bytes)).with_guessed_format()?.into_decoder()?;
		Limits::default().reserve(decoder.total_bytes())?;
		let _turn = (decoder.total_bytes() > MOST_BYTES_AT_ONCE).then(|| LARGE.lock().unwrap_or_else(PoisonError::into_inner));

		let orientation = decoder.orientation()?;
		let profile = decoder.icc_profile()?;
		let mut picture = DynamicImage::from_decoder(decoder)?;
		let is_see_through = picture.color().has_alpha() && picture.to_rgba8().pixels().any(|pixel| pixel.0[3] != u8::MAX);

		let side = (size.pick_side)(picture.width(), picture.height());
		if side > size.most {
			let scale = |length: u32| (u64::from(length) * u64::from(size.most) / u64::from(side)).max(1) as u32;
			let (width, height) = (scale(picture.width()), scale(picture.height()));
			picture = if is_see_through {
				resize_see_through(picture, width, height)
			} else {
				picture.resize_exact(width, height, FilterType::CatmullRom)
			};
		}
		picture.apply_orientation(orientation);
		Ok(Self { picture, profile, is_see_through })
	}

	/// The profile when it is about the same kind of colours, unlike that of a picture for print
	fn find_profile(&self) -> Option<&Vec<u8>> {
		const KIND: std::ops::Range<usize> = 16..20;
		let kind: &[u8] = if self.picture.color().has_color() { b"RGB " } else { b"GRAY" };

		self.profile.as_ref().filter(|profile| profile.get(KIND) == Some(kind))
	}

	fn write_with(&self, mut encoder: impl ImageEncoder) -> ImageResult<()> {
		if let Some(profile) = self.find_profile() {
			encoder.set_icc_profile(profile.clone()).map_err(ImageError::Unsupported)?;
		}
		self.picture.write_with_encoder(encoder)
	}

	fn write(&self, format: ImageFormat) -> ImageResult<Drawing> {
		const QUALITY: u8 = 87;
		let mut bytes = Vec::new();

		if format == ImageFormat::Jpeg {
			self.write_with(JpegEncoder::new_with_quality(&mut bytes, QUALITY))?;
		} else {
			self.write_with(PngEncoder::new(&mut bytes))?;
		}
		Ok(Drawing { bytes, format, width: self.picture.width(), height: self.picture.height() })
	}
}

/// A PNG with no side longer than this
pub fn draw(bytes: &[u8], longest_side: u32) -> ImageResult<Drawing> {
	Pixels::read(bytes, &Size { pick_side: u32::max, most: longest_side })?.write(ImageFormat::Png)
}

/// Whether it is a photo or a screenshot, rather than a picture that moves or a format that chats do not show
pub fn is_shrinkable(source: impl BufRead + Seek) -> bool {
	let Ok(reader) = ImageReader::new(source).with_guessed_format() else { return false };

	match reader.format() {
		Some(ImageFormat::Jpeg) => true,
		Some(ImageFormat::Png) => {
			PngDecoder::new(reader.into_inner()).and_then(|decoder| decoder.is_apng()).is_ok_and(|moves| !moves)
		}
		Some(ImageFormat::WebP) => WebPDecoder::new(reader.into_inner()).is_ok_and(|decoder| !decoder.has_animation()),
		_ => false,
	}
}

/// The picture to send in place of the file, drawn anew, so nothing of what the file notes goes along. None for a file
/// that only goes out as it is
pub fn shrink(bytes: &[u8]) -> ImageResult<Option<Drawing>> {
	/// A long picture, such as a screenshot of a whole page, stays readable, since only its shorter side counts
	const SIZE: Size = Size { pick_side: u32::min, most: 1920 };
	if !is_shrinkable(Cursor::new(bytes)) {
		return Ok(None);
	}

	let pixels = Pixels::read(bytes, &SIZE)?;
	if pixels.is_see_through {
		return pixels.write(ImageFormat::Png).map(Some);
	}
	let photo = pixels.write(ImageFormat::Jpeg);
	if image::guess_format(bytes)? != ImageFormat::Png {
		return photo.map(Some);
	}
	// Few colours are sharper as a PNG, and hardly larger. A JPEG also has no room for a very long side
	let sharp = pixels.write(ImageFormat::Png)?;
	Ok(Some(photo.ok().filter(|photo| photo.bytes.len() < sharp.bytes.len() / 4 * 3).unwrap_or(sharp)))
}
