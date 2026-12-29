//! The one way the engine speaks to the app: a callback that receives each event as an `a{sv}` GVariant.

use std::{ffi::c_void, panic::Location, sync::Arc};

use glib::translate::ToGlibPtr;
use serde_json::{Value, json};

use crate::{suspension::{is_refusal, note_refusal}, texts::{gettext, gettext_f}, variant::to_variant};

/// Called from the engine's own threads with an event that is only lent for the call, so the app takes a reference
/// and moves it to its main loop itself
pub type EventCallback = unsafe extern "C" fn(event: *mut glib::ffi::GVariant, data: *mut c_void);

#[derive(Clone)]
pub struct EventSink {
	inner: Arc<Receiver>,
}

struct Receiver {
	callback: EventCallback,
	data: usize,
}

impl EventSink {
	pub fn new(callback: EventCallback, data: *mut c_void) -> Self {
		Self { inner: Arc::new(Receiver { callback, data: data as usize }) }
	}

	pub fn send(&self, event: Value) {
		self.send_variant(&to_variant(&event));
	}

	/// For an event that JSON cannot hold, such as one with the bytes of a picture
	pub fn send_variant(&self, event: &glib::Variant) {
		// SAFETY: the app keeps the callback and its data alive until engine_free has returned
		unsafe { (self.inner.callback)(event.to_glib_none().0, self.inner.data as *mut c_void) };
	}

	pub fn log(&self, message: &str) {
		self.send(json!({"event": "log", "message": message}));
	}

	/// Shows the text to the user for a moment
	pub fn notice(&self, text: String) {
		self.send(json!({"event": "notice", "message": text}));
	}

	/// The plain sentence the user sees for a failure, while the log keeps the error behind it and where it was met, since
	/// the sentence may be in any language
	#[track_caller]
	pub fn plain(&self, message: String, error: impl std::fmt::Display) -> String {
		let error = error.to_string();

		self.log(&format!("{}: {error}", Location::caller()));
		if !is_refusal(&error) {
			return message;
		}
		note_refusal();
		// The first line says what failed, and the others give advice that does not help here
		gettext_f("{failure}\nYour account is suspended.", &[("failure", message.lines().next().unwrap_or_default())])
	}

	/// What failed, with what stood in the way. The library wraps the server's answer in many kinds of errors, and the text
	/// of each names the status
	#[track_caller]
	pub fn explain(&self, failure: String, error: impl std::fmt::Display) -> String {
		const FORBIDDEN: &str = "[403 / ";
		let error = error.to_string();
		let reason = if error.contains(FORBIDDEN) {
			gettext("Your server does not allow this.")
		} else {
			gettext("Check your connection.")
		};
		self.plain(format!("{failure}\n{reason}"), error)
	}

	#[track_caller]
	pub fn notice_failure(&self, message: String, error: impl std::fmt::Display) {
		self.notice(self.plain(message, error));
	}
}
