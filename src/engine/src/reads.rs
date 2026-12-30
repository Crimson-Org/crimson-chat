//! Whether somebody else has read the user's latest message in a chat, which its row in the chat list shows

use std::collections::HashMap;

use matrix_sdk::{
	Client, Room,
	latest_events::LatestEventValue,
	ruma::{
		OwnedEventId,
		events::{
			receipt::{ReceiptThread, ReceiptType, SyncReceiptEvent},
			relation::RelationType,
		},
	},
};
use matrix_sdk_common::serde_helpers::extract_relation;
use tokio::sync::{broadcast::error::RecvError, mpsc::unbounded_channel};

use crate::{arrivals, events::EventSink, rooms::list_anew};

/// The latest message when it is the user's own and the server has it. Of an edited one this is the message as it was
/// sent, since that is what the others read
fn find_own_latest(room: &Room) -> Option<OwnedEventId> {
	let LatestEventValue::Remote(event) = room.latest_event() else { return None };
	if event.sender()? != room.own_user_id() {
		return None;
	}
	match extract_relation(event.raw()) {
		Some((RelationType::Replacement, original)) => Some(original),
		_ => event.event_id().map(ToOwned::to_owned),
	}
}

/// A receipt stands at the newest event that a person read, which may be one after the message that the list does not
/// show, and whoever did something after the message has read it too, as the open chat also counts it
async fn has_reader(room: &Room, message: OwnedEventId) -> matrix_sdk::Result<bool> {
	let own_user = room.own_user_id();
	let mut read = Vec::new();
	let mut is_followed = false;

	if let Some(cache) = room.client().event_cache() {
		let (cache, _handles) = cache.room(room.room_id()).await?;
		cache.rfind_map_event_in_memory_by(|event| {
			let id = event.event_id()?;
			if *id == *message {
				return Some(());
			}
			is_followed |= event.sender().is_some_and(|sender| sender != own_user);
			read.push(id.to_owned());
			None
		}).await?;
	}
	if is_followed {
		return Ok(true);
	}
	read.push(message);
	for event in &read {
		for place in [ReceiptThread::Main, ReceiptThread::Unthreaded] {
			let receipts = room.load_event_receipts(ReceiptType::Read, &place, event).await?;
			if receipts.iter().any(|(person, _)| person != own_user) {
				return Ok(true);
			}
		}
	}
	Ok(false)
}

pub async fn is_latest_read(room: &Room) -> matrix_sdk::Result<bool> {
	match find_own_latest(room) {
		Some(message) => has_reader(room, message).await,
		None => Ok(false),
	}
}

/// Has the list describe a chat again once somebody read the user's latest message there, or came or went while nobody
/// writes, which the library tells only an open chat
pub async fn follow_rows(client: Client, events: EventSink) {
	let Some(cache) = client.event_cache() else { return };
	let mut changes = cache.subscribe_to_room_generic_updates();
	let (heard, mut receipts) = unbounded_channel();
	let mut read = HashMap::new();

	client.add_event_handler(move |_: SyncReceiptEvent, room: Room| {
		// After the session ended nobody listens, and nobody has to
		let _ = heard.send(room);
		std::future::ready(())
	});
	loop {
		let rooms = tokio::select! {
			Some(room) = receipts.recv() => vec![room],
			change = changes.recv() => match change {
				Ok(change) => client.get_room(&change.room_id).into_iter().collect(),
				Err(RecvError::Lagged(_)) => client.joined_rooms(),
				Err(RecvError::Closed) => return,
			},
		};
		for room in rooms {
			if arrivals::find_listed(&room).is_some() {
				list_anew(&room).await;
				continue;
			}
			let Some(message) = find_own_latest(&room) else { continue };
			if read.get(room.room_id()) == Some(&message) {
				continue;
			}
			match has_reader(&room, message.clone()).await {
				Ok(true) => {
					read.insert(room.room_id().to_owned(), message);
					list_anew(&room).await;
				}
				Ok(false) => {}
				Err(error) => events.log(&format!("nobody knows whether {} was read: {error}", room.room_id())),
			}
		}
	}
}
