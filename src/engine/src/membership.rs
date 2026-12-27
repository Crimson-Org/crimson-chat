//! The chats, invites and requests to join that end, whoever ends them, such as another person or another device of the
//! user. What ended while the app was closed is told once it is back

use std::collections::HashMap;

use matrix_sdk::{
	Client, Room, RoomState,
	ruma::{OwnedRoomId, events::room::member::MembershipState},
};
use serde_json::json;
use tokio::sync::broadcast::error::RecvError;

use crate::{events::EventSink, markup, people::name_member, room_names::name_room};

/// How someone else took the user out of a chat
#[derive(Default)]
struct Removal {
	by: String,
	reason: String,
	is_ban: bool,
}

/// None when the user left on their own
async fn find_removal(room: &Room) -> Option<Removal> {
	let own = room.get_member_no_sync(room.own_user_id()).await.ok().flatten()?;
	let event = own.event();
	let is_out = matches!(own.membership(), MembershipState::Leave | MembershipState::Ban);
	if !is_out || event.sender() == own.user_id() {
		return None;
	}
	let by = room.get_member_no_sync(event.sender()).await.ok().flatten();

	Some(Removal {
		by: name_member(by.as_ref(), event.sender()),
		reason: markup::to_line(event.reason().unwrap_or_default()),
		is_ban: own.membership() == &MembershipState::Ban,
	})
}

/// Tells that the user is out of the room, or no longer waits for it
async fn tell_change(room: &Room, before: RoomState, events: &EventSink) {
	let id = room.room_id().as_str();
	let lost = match (before, room.state()) {
		(RoomState::Joined, _) => "chat",
		(RoomState::Invited, RoomState::Joined) => return events.send(json!({"event": "seen", "room": id, "thread": ""})),
		(RoomState::Invited, _) => "invite",
		(RoomState::Knocked, RoomState::Left | RoomState::Banned) => "request",
		_ => return,
	};
	let removal = find_removal(room).await.unwrap_or_default();
	let name = name_room(room);

	events.send(json!({"event": "chat-lost", "room": id, "name": name, "lost": lost, "by": removal.by,
		"reason": removal.reason, "is-banned": removal.is_ban}));
}

/// Starts from the rooms as they are now, so call it before the sync brings news
pub fn follow_membership(client: Client, events: EventSink) -> impl Future<Output = ()> {
	let mut updates = client.room_info_notable_update_receiver();
	let mut known: HashMap<OwnedRoomId, RoomState> =
		client.rooms().iter().map(|room| (room.room_id().to_owned(), room.state())).collect();

	async move {
		loop {
			let changed = match updates.recv().await {
				Ok(update) => client.get_room(&update.room_id).into_iter().collect(),
				Err(RecvError::Lagged(_)) => client.rooms(),
				Err(RecvError::Closed) => return,
			};
			for room in changed {
				let state = room.state();
				let before = known.insert(room.room_id().to_owned(), state);
				if let Some(before) = before.filter(|before| *before != state) {
					tell_change(&room, before, &events).await;
				}
			}
		}
	}
}
