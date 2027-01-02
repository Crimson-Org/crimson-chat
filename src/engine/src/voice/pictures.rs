//! The pictures of cameras and shared screens on their way to the user, of each only the newest, and those that the user
//! sends

use std::{
	collections::HashMap,
	sync::Mutex,
};

use livekit::webrtc::{
	video_frame::{I420Buffer, VideoBuffer, VideoFormatType, VideoFrame, VideoRotation},
	video_source::{VideoResolution, native::NativeVideoSource},
};
use serde_json::json;

use super::{desk::lock, line::{Scene, Views}};
use crate::events::EventSink;

pub struct Picture {
	/// Red, green, blue and a byte without meaning
	pub pixels: Vec<u8>,
	pub width: u32,
	pub height: u32,
	/// How many quarter turns to the right it still needs, since a phone sends its pictures as the camera sits in it
	pub turns: u32,
}

/// What the user shows on its way to the others
struct Outlet {
	source: NativeVideoSource,
	is_open: bool,
}

/// A "picture" event names each camera or screen with a new picture, once until the app takes it
pub struct Gallery {
	events: EventSink,
	newest: Mutex<HashMap<String, Picture>>,
	views: Mutex<Views>,
	/// Each made once it is needed
	outlets: Mutex<HashMap<Scene, Outlet>>,
}

impl Gallery {
	pub fn new(events: EventSink) -> Self {
		Self { events, newest: Mutex::default(), views: Mutex::default(), outlets: Mutex::default() }
	}

	/// Those that show nowhere take no work
	pub fn set_views(&self, views: Views) {
		lock(&self.newest).retain(|name, _| views.contains_key(name));
		*lock(&self.views) = views;
	}

	/// Lets the pictures of the user through to the others, or not any more
	pub fn share(&self, scene: Scene, is_shared: bool) -> Option<NativeVideoSource> {
		const SCREEN: VideoResolution = VideoResolution { width: 1920, height: 1080 };
		let mut outlets = lock(&self.outlets);
		if !is_shared {
			if let Some(outlet) = outlets.get_mut(&scene) {
				outlet.is_open = false;
			}
			return None;
		}
		let outlet = outlets.entry(scene).or_insert_with(|| {
			let is_screen = scene == Scene::Screen;
			let size = if is_screen { SCREEN } else { VideoResolution::default() };
			Outlet { source: NativeVideoSource::new(size, is_screen), is_open: true }
		});
		outlet.is_open = true;
		Some(outlet.source.clone())
	}

	pub fn end_sharing(&self) {
		lock(&self.outlets).values_mut().for_each(|outlet| outlet.is_open = false);
	}

	pub fn show(&self, name: &str, picture: &(impl VideoBuffer + ?Sized), rotation: VideoRotation) {
		if !lock(&self.views).contains_key(name) {
			return;
		}
		const PIXEL: u32 = 4;
		const QUARTER: u32 = 90;
		let (width, height) = (picture.width(), picture.height());
		let mut pixels = vec![0; (width * height * PIXEL) as usize];
		picture.to_argb(VideoFormatType::ABGR, &mut pixels, width * PIXEL, width as i32, height as i32);
		let shown = Picture { pixels, width, height, turns: rotation as u32 / QUARTER };
		if lock(&self.newest).insert(name.to_owned(), shown).is_none() {
			self.events.send(json!({"event": "picture", "name": name}));
		}
	}

	pub fn take(&self, name: &str) -> Option<Picture> {
		lock(&self.newest).remove(name)
	}

	/// Shows the user what they send, no larger than it needs to be
	fn show_own(&self, name: &str, picture: &mut I420Buffer) {
		let Some((width, height)) = lock(&self.views).get(name).copied() else { return };
		let (across, down) = (f64::from(picture.width()), f64::from(picture.height()));
		let scale = (f64::from(width) / across).max(f64::from(height) / down);
		if scale < 1.0 {
			let small = picture.scale((across * scale).ceil() as i32, (down * scale).ceil() as i32);
			self.show(name, &small, VideoRotation::VideoRotation0);
		} else {
			self.show(name, picture, VideoRotation::VideoRotation0);
		}
	}

	/// Shows a picture from the user to themselves, and to the others while they share it
	pub fn send(&self, scene: Scene, mut picture: I420Buffer) {
		if let Some(name) = scene.get_own_name() {
			self.show_own(name, &mut picture);
		}
		let source = lock(&self.outlets).get(&scene).filter(|outlet| outlet.is_open).map(|outlet| outlet.source.clone());
		if let Some(source) = source {
			source.capture_frame(&VideoFrame::new(VideoRotation::VideoRotation0, picture));
		}
	}
}

/// Copies the rows of a picture, which lie further apart than they are wide in some
pub fn copy_rows(from: &[u8], from_stride: usize, to: &mut [u8], to_stride: usize, width: usize) {
	for (source, target) in from.chunks(from_stride).zip(to.chunks_mut(to_stride)) {
		target[..width].copy_from_slice(&source[..width]);
	}
}
