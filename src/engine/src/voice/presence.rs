//! Voice chats as they show from outside: who is in the one of a room, and whether the user's server offers any

use matrix_sdk::{Client, Room, ruma::events::StateEventType};
use serde_json::{Value, json};
use vermiculatum::{
	MatrixClient, Slot,
	room_state::{EVENT_TYPE, has_owned_state_keys, state_key},
};
use vermiculatum_matrix_sdk::SdkClient;

use crate::{directory::describe_person, events::EventSink, patience::Patience};

/// What each device puts in the room while it is in the voice chat there
pub fn membership_type() -> StateEventType {
	EVENT_TYPE.into()
}

/// Everyone in the voice chat of the room, whoever has been there longest first
pub async fn list_people(room: &Room) -> Vec<Value> {
	let mut users = Vec::new();
	for user in room.active_room_call_participants() {
		if !users.contains(&user) {
			users.push(user);
		}
	}
	let mut people = Vec::with_capacity(users.len());
	for user in &users {
		let member = room.get_member_no_sync(user).await.ok().flatten();
		let (name, avatar) = member.as_ref().map(|member| (member.display_name(), member.avatar_url())).unwrap_or_default();
		people.push(describe_person(user, name, avatar));
	}
	people
}

/// Tells whether the user's server has a voice server, once it answers
pub async fn tell_offer(client: Client, events: EventSink) {
	let Some(server) = SdkClient::new(client) else { return };
	let mut patience = Patience::new();
	loop {
		match server.rtc_transports().await {
			Ok(transports) => {
				let is_offered = vermiculatum::livekit::select(&transports).is_some();
				return events.send(json!({"event": "voice-offer", "is-offered": is_offered}));
			}
			Err(error) => events.log(&format!("the server did not say whether it has voice chat: {error}")),
		}
		patience.wait().await;
	}
}

/// Takes the user out of the voice chats that this device was in when it stopped without a word, such as in a power cut.
/// Others would see them there for hours
pub async fn leave_forgotten(client: Client, events: EventSink) {
	let (Some(user), Some(device)) = (client.user_id(), client.device_id()) else { return };
	for room in client.joined_rooms().into_iter().filter(|room| room.is_device_in_active_room_call(user, device)) {
		let owns_keys = room.version().is_some_and(|version| has_owned_state_keys(version.as_str()));
		let key = state_key(user.as_str(), device.as_str(), &Slot::room_call(), owns_keys);
		let mut patience = Patience::new();
		while let Err(error) = room.send_state_event_raw(EVENT_TYPE, &key, json!({})).await {
			events.log(&format!("a voice chat from before is not left yet: {error}"));
			patience.wait().await;
		}
	}
}
