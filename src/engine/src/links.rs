//! What web pages say about themselves. The user's server reads the pages, so no page ever sees the user

use std::time::Duration;

use matrix_sdk::{
	Client, EncryptionState, HttpError, Room,
	config::RequestConfig,
	ruma::{MxcUri, api::{client::authenticated_media::get_media_preview::v1::Request, error::ErrorKind}},
};
use serde_json::{Value, json};
use tokio::sync::{Semaphore, watch};

use crate::{events::EventSink, markup::to_line, media::describe_avatar, shown_rows::Shown};

/// Where the previews of links show
#[derive(Clone, Copy, Default)]
pub struct LinkPreviews {
	/// In the chats that the server can read anyway
	pub in_open: bool,
	pub in_encrypted: bool,
	/// A GIF shows in place of its address
	pub shows_gifs: bool,
	/// A place shows as a map in place of a link to one
	pub shows_maps: bool,
	/// The server reads no pages
	pub is_refused: bool,
}

impl LinkPreviews {
	/// A chat counts as encrypted until it is known not to be, so no link in it reaches the server by mistake
	pub fn show_in(self, room: &Room) -> bool {
		let is_open = matches!(room.encryption_state(), EncryptionState::NotEncrypted);

		!self.is_refused && if is_open { self.in_open } else { self.in_encrypted }
	}
}

async fn ask(client: &Client, url: &str) -> Result<Value, HttpError> {
	const LONGEST_WAIT: Duration = Duration::from_secs(30);
	let patient = RequestConfig::new().timeout(LONGEST_WAIT).disable_retry();
	let answer = client.send(Request::new(url.to_owned())).with_request_config(patient).await?;

	Ok(answer.data.and_then(|page| serde_json::from_str(page.get()).ok()).unwrap_or_default())
}

/// Whether the server may read no pages at all, although it also forbids single ones this way
fn is_refusal(error: &HttpError) -> bool {
	matches!(error.client_api_error_kind(), Some(ErrorKind::Forbidden { .. } | ErrorKind::Unrecognized))
}

/// Finds out whether the server reads pages at all, since one that does finds another fault with an empty address
pub async fn check_server(client: Client, shown: watch::Sender<Shown>, events: EventSink) {
	let is_refused = ask(&client, "").await.is_err_and(|error| is_refusal(&error));

	if is_refused {
		events.log("the server previews no links");
	}
	shown.send_if_modified(|shown| std::mem::replace(&mut shown.links.is_refused, is_refused) != is_refused);
}

fn read_line(page: &Value, key: &str) -> String {
	to_line(page[key].as_str().unwrap_or_default())
}

/// Sends what the page says in a "link" event, which is empty for a page that the server could not read, and lost when
/// the server gave no answer
pub async fn load(client: Client, url: String, shown: watch::Sender<Shown>, events: EventSink) {
	static ASKED: Semaphore = Semaphore::const_new(4);
	// The semaphore never closes, so a permit always comes
	let _permit = ASKED.acquire().await;
	let (page, is_lost) = match ask(&client, &url).await {
		Ok(page) => (page, false),
		Err(error) => {
			if is_refusal(&error) {
				check_server(client.clone(), shown, events.clone()).await;
			}
			let kind = error.client_api_error_kind();
			(Value::Null, error.as_client_api_error().is_none() || matches!(kind, Some(ErrorKind::LimitExceeded { .. })))
		}
	};
	let picture = page["og:image"].as_str().map(<&MxcUri>::from);

	events.send(json!({"event": "link", "url": url, "is-lost": is_lost, "title": read_line(&page, "og:title"),
		"description": read_line(&page, "og:description"), "picture": describe_avatar(picture)}));
}
