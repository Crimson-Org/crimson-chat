//! Voice chat: the connections to the others, and the sound and pictures on their way from the user and to them

pub mod call;
mod cleaner;
pub mod desk;
mod gate;
mod limiter;
mod line;
mod meter;
mod mixer;
pub mod pictures;
pub mod presence;
pub mod ringing;
mod sound;
mod speech;

use std::ffi::c_char;

use glib::{Bytes, translate::{IntoGlibPtr, from_glib}};
use livekit::webrtc::video_frame::I420Buffer;

use crate::{Engine, read_text};
use cleaner::MessageCleaner;
use desk::lock;
pub use line::{Scene, Views};
use pictures::{Picture, copy_rows};
use sound::{Block, WideBlock};

/// # Safety
/// The engine must come from engine_new, and the samples must be VOICE_BLOCK ones that nothing else uses meanwhile
unsafe fn borrow<'a>(engine: *const Engine, samples: *mut i16) -> (&'a Engine, &'a mut Block) {
	// SAFETY: promised by the caller
	unsafe { (&*engine, &mut *samples.cast()) }
}

/// # Safety
/// As of borrow
#[unsafe(no_mangle)]
pub unsafe extern "C" fn voice_take_microphone(engine: *const Engine, samples: *mut i16) {
	// SAFETY: passed on from the caller
	let (engine, block) = unsafe { borrow(engine, samples) };
	engine.media.desk.take_microphone(block);
}

/// # Safety
/// The engine must come from engine_new, and the samples must be VOICE_BLOCK ones of each side
#[unsafe(no_mangle)]
pub unsafe extern "C" fn voice_take_computer(engine: *const Engine, samples: *const i16) {
	// SAFETY: promised by the caller
	let (engine, block) = unsafe { (&*engine, &*samples.cast::<WideBlock>()) };
	engine.media.desk.take_computer(block);
}

/// # Safety
/// As of borrow
#[unsafe(no_mangle)]
pub unsafe extern "C" fn voice_fill_speakers(engine: *const Engine, samples: *mut i16) {
	// SAFETY: passed on from the caller
	let (engine, block) = unsafe { borrow(engine, samples) };
	*block = engine.media.desk.fill_speakers();
}

/// # Safety
/// As of borrow
#[unsafe(no_mangle)]
pub unsafe extern "C" fn voice_clean_recording(engine: *const Engine, samples: *mut i16) {
	// SAFETY: passed on from the caller
	let (engine, block) = unsafe { borrow(engine, samples) };
	engine.media.desk.clean_recording(block);
}

#[unsafe(no_mangle)]
pub extern "C" fn message_cleaner_new(removes_noise: glib::ffi::gboolean, evens_level: glib::ffi::gboolean) -> *mut MessageCleaner {
	// SAFETY: both are only numbers
	let (removes_noise, evens_level) = unsafe { (from_glib(removes_noise), from_glib(evens_level)) };
	Box::into_raw(Box::new(MessageCleaner::new(removes_noise, evens_level)))
}

/// # Safety
/// The cleaner must come from message_cleaner_new, and nothing else may use it or the samples meanwhile
#[unsafe(no_mangle)]
pub unsafe extern "C" fn message_cleaner_clean(cleaner: *mut MessageCleaner, samples: *mut i16, count: usize) {
	// SAFETY: promised by the caller
	let (cleaner, samples) = unsafe { (&mut *cleaner, std::slice::from_raw_parts_mut(samples, count)) };
	cleaner.clean(samples);
}

/// # Safety
/// The cleaner must come from message_cleaner_new, and is gone afterwards
#[unsafe(no_mangle)]
pub unsafe extern "C" fn message_cleaner_free(cleaner: *mut MessageCleaner) {
	// SAFETY: promised by the caller
	drop(unsafe { Box::from_raw(cleaner) });
}

/// # Safety
/// The engine must come from engine_new
#[unsafe(no_mangle)]
pub unsafe extern "C" fn voice_set_key(engine: *const Engine, is_down: glib::ffi::gboolean) {
	// SAFETY: passed on from the caller
	unsafe { (*engine).media.desk.set_key(from_glib(is_down)) };
}

/// # Safety
/// The engine must come from engine_new, and the user must be null or end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn voice_get_loudness(engine: *const Engine, user: *const c_char) -> f32 {
	// SAFETY: passed on from the caller
	let desk = unsafe { &(*engine).media.desk };
	if user.is_null() {
		return desk.loudness();
	}
	// SAFETY: passed on from the caller
	lock(&desk.mixer).loudness(&unsafe { read_text(user) })
}

/// # Safety
/// The engine must come from engine_new, and each of the three planes must hold its stride times its rows
#[unsafe(no_mangle)]
pub unsafe extern "C" fn voice_send_picture(
	engine: *const Engine, is_screen: glib::ffi::gboolean, planes: *const *const u8, strides: *const i32, width: u32, height: u32,
) {
	// SAFETY: promised by the caller
	let (engine, is_screen, planes, strides) = unsafe {
		(&*engine, from_glib(is_screen), std::slice::from_raw_parts(planes, 3), std::slice::from_raw_parts(strides, 3))
	};
	let mut picture = I420Buffer::new(width, height);
	let (light_stride, blue_stride, red_stride) = picture.strides();
	let (half_width, half_height) = (picture.chroma_width(), picture.chroma_height());
	let (light, blue, red) = picture.data_mut();
	let parts = [
		(light, light_stride, width, height), (blue, blue_stride, half_width, half_height), (red, red_stride, half_width, half_height),
	];
	for ((plane, stride), (to, to_stride, width, height)) in planes.iter().zip(strides).zip(parts) {
		let stride = *stride as usize;
		// SAFETY: promised by the caller
		let from = unsafe { std::slice::from_raw_parts(*plane, stride * height as usize) };
		copy_rows(from, stride, to, to_stride as usize, width as usize);
	}
	engine.media.gallery.send(if is_screen { Scene::Screen } else { Scene::Camera }, picture);
}

/// # Safety
/// The engine must come from engine_new, the name must end in a zero byte, and the rest must point to an u32
#[unsafe(no_mangle)]
pub unsafe extern "C" fn voice_take_picture(
	engine: *const Engine, name: *const c_char, width: *mut u32, height: *mut u32, turns: *mut u32,
) -> *mut glib::ffi::GBytes {
	// SAFETY: passed on from the caller
	let (engine, name) = unsafe { (&*engine, read_text(name)) };
	let Some(Picture { pixels, width: picture_width, height: picture_height, turns: picture_turns }) =
		engine.media.gallery.take(&name) else { return std::ptr::null_mut() };
	// SAFETY: the caller passes places for the numbers
	unsafe { (*width, *height, *turns) = (picture_width, picture_height, picture_turns) };
	Bytes::from_owned(pixels).into_glib_ptr()
}
