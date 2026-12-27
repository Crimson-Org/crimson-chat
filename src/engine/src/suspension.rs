//! Whether the server suspended the account, which leaves the user reading but not writing. A server tells it only by
//! turning down what the user does

use std::{collections::HashSet, mem, sync::LazyLock};

use matrix_sdk::{
	Client,
	ruma::api::error::ErrorCode,
	send_queue::{LocalEchoContent, RoomSendQueueUpdate, SendQueueUpdate},
};
use serde_json::{Value, json};
use tokio::{sync::{broadcast::error::RecvError, watch}, task::JoinSet};

use crate::{events::EventSink, web::{fetch, web}};

/// What the server told last
struct Suspension;

impl Suspension {
	const KEY: &[u8] = b"crimson.suspended";

	fn state() -> &'static watch::Sender<bool> {
		static STATE: LazyLock<watch::Sender<bool>> = LazyLock::new(Default::default);
		&STATE
	}

	fn set(is_suspended: bool) {
		Self::state().send_if_modified(|known| mem::replace(known, is_suspended) != is_suspended);
	}

	async fn load(client: &Client, events: &EventSink) {
		let kept = client.state_store().get_custom_value(Self::KEY).await.unwrap_or_else(|error| {
			events.log(&format!("whether the account is suspended could not be read: {error}"));
			None
		});
		Self::set(kept.is_some());
	}

	async fn keep(client: &Client, is_suspended: bool, events: &EventSink) {
		let store = client.state_store();
		let result = if is_suspended {
			store.set_custom_value_no_read(Self::KEY, Vec::new()).await
		} else {
			store.remove_custom_value(Self::KEY).await.map(drop)
		};
		if let Err(error) = result {
			events.log(&format!("whether the account is suspended could not be kept: {error}"));
		}
	}
}

/// Whether the server turned something down since the account is suspended. The library wraps the server's answer in many
/// kinds of errors, and the text of each names the code
pub fn is_refusal(error: &str) -> bool {
	error.contains(ErrorCode::UserSuspended.as_str())
}

pub fn note_refusal() {
	Suspension::set(true);
}

/// The page or address where the server's admins say they can be reached
fn read_help(support: &Value) -> Option<String> {
	const FOR_SECURITY_FAULTS: &str = "m.role.security";
	let page = support["support_page"].as_str().filter(|page| page.starts_with("https://") || page.starts_with("http://"));
	let find_email = || {
		let contacts = support["contacts"].as_array()?.iter();
		contacts.filter(|contact| contact["role"] != FOR_SECURITY_FAULTS).find_map(|contact| contact["email_address"].as_str())
	};
	page.map(ToOwned::to_owned).or_else(|| find_email().map(|email| format!("mailto:{email}")))
}

/// The file belongs on the domain of the user's address, though some servers only have it where their chats are
async fn find_help(client: Client) -> Option<String> {
	const PATH: &str = "/.well-known/matrix/support";
	let domain = format!("https://{}{PATH}", client.user_id()?.server_name());
	let server = client.homeserver().join(PATH).ok()?.to_string();

	for address in [domain, server] {
		let Ok(support) = fetch(web().ok()?.get(address)).await else { continue };
		if let Some(help) = serde_json::from_slice(&support).ok().as_ref().and_then(read_help) {
			return Some(help);
		}
	}
	None
}

/// Tells the app now and at each change
pub async fn follow_suspension(client: Client, events: EventSink) {
	let mut updates = client.send_queue().subscribe();
	// A suspended user may still delete, so what these send proves nothing
	let mut deletions = HashSet::new();
	let mut help = JoinSet::new();
	let tell = |is_suspended: bool, help: Option<String>| {
		events.send(json!({"event": "suspension", "is-suspended": is_suspended, "help": help.unwrap_or_default()}));
	};

	match client.send_queue().local_echoes().await {
		Ok(waiting) => deletions.extend(waiting.into_values().flatten().filter_map(|echo| {
			matches!(echo.content, LocalEchoContent::Redaction { .. }).then_some(echo.transaction_id)
		})),
		Err(error) => events.log(&format!("the deletions that wait are unknown: {error}")),
	}
	Suspension::load(&client, &events).await;
	let mut states = Suspension::state().subscribe();
	states.mark_changed();
	loop {
		tokio::select! {
			Ok(()) = states.changed() => {
				let is_suspended = *states.borrow_and_update();
				Suspension::keep(&client, is_suspended, &events).await;
				tell(is_suspended, None);
				// The one before ends, with what it may have found already
				help = JoinSet::new();
				if is_suspended {
					help.spawn(find_help(client.clone()));
				}
			}
			Some(Ok(Some(address))) = help.join_next() => tell(true, Some(address)),
			update = updates.recv() => match update.map(|SendQueueUpdate { update, .. }| update) {
				Ok(RoomSendQueueUpdate::NewLocalEvent(echo)) if matches!(echo.content, LocalEchoContent::Redaction { .. }) => {
					deletions.insert(echo.transaction_id);
				}
				Ok(RoomSendQueueUpdate::SentEvent { transaction_id, .. }) if !deletions.remove(&transaction_id) => {
					Suspension::set(false);
				}
				Ok(RoomSendQueueUpdate::SendError { error, .. }) if is_refusal(&error.to_string()) => note_refusal(),
				Ok(_) | Err(RecvError::Lagged(_)) => {}
				Err(RecvError::Closed) => return,
			},
		}
	}
}
