//! Waiting before asking again for something that did not come, and telling when that helps

use std::time::Duration;

use matrix_sdk::{
	Client, Error, HttpError,
	config::RequestConfig,
	reqwest::StatusCode,
	ruma::{UserId, api::client::profile::get_profile::v3::Request as ProfileRequest},
};

use crate::texts::gettext_f;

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

/// Adds to the failure that the server of the person is gone, when the user's own server hears nothing from it. An invite
/// to such a server never ends, and a chat made for one stays behind empty
pub async fn explain_silence(client: &Client, person: &UserId, failure: &str) -> Option<String> {
	const LONGEST_WAIT: Duration = Duration::from_secs(15);
	let hurried = RequestConfig::new().timeout(LONGEST_WAIT).disable_retry().force_auth();
	let answer = client.send(ProfileRequest::new(person.to_owned())).with_request_config(hurried).await;
	let error = Error::from(answer.err()?);
	let is_answered = error.as_client_api_error().is_some_and(|error| !error.status_code.is_server_error());

	if is_answered || is_unreached(&error) {
		return None;
	}
	Some(gettext_f("{failure}\n{server} is not answering.",
		&[("failure", failure.lines().next().unwrap_or_default()), ("server", person.server_name().as_str())]))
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
