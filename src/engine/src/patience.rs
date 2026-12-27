//! Waiting before asking again for something that did not come, and telling when that helps

use std::time::Duration;

use matrix_sdk::{Error, HttpError, reqwest::StatusCode};

/// Whether the server turned something down for good
pub fn is_final(error: &Error) -> bool {
	error.as_client_api_error().is_some_and(|error| {
		let is_passing = matches!(error.status_code, StatusCode::REQUEST_TIMEOUT | StatusCode::TOO_MANY_REQUESTS);
		error.status_code.is_client_error() && !is_passing
	})
}

/// Whether nothing reached the server at all, as without a network
pub fn is_unreached(error: &Error) -> bool {
	matches!(error, Error::Http(error) if matches!(&**error, HttpError::Reqwest(error) if error.is_connect()))
}

/// Waits before each new try, twice as long each time
pub struct Patience {
	next: Duration,
	longest: Duration,
}

impl Patience {
	const FIRST: Duration = Duration::from_secs(2);

	pub fn new() -> Self {
		Self::up_to(Duration::from_secs(60))
	}

	pub fn up_to(longest: Duration) -> Self {
		Self { next: Self::FIRST, longest }
	}

	pub fn take_next(&mut self) -> Duration {
		let next = self.next;
		self.next = (next * 2).min(self.longest);
		next
	}

	pub async fn wait(&mut self) {
		tokio::time::sleep(self.take_next()).await;
	}
}
