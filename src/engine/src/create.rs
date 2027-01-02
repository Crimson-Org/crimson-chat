//! New groups and spaces. A group made in a space joins it, where everyone in the space may join the group. None is
//! encrypted until the user turns that on, since most people who join later could then not read the older messages

use matrix_sdk::{
	Client,
	ruma::{
		OwnedRoomId, RoomId,
		api::client::room::create_room::v3::{CreationContent, Request, RoomPreset},
		events::{
			InitialStateEvent,
			room::{
				join_rules::{AllowRule, JoinRule, Restricted, RoomJoinRulesEventContent},
			},
			space::{child::SpaceChildEventContent, parent::SpaceParentEventContent},
		},
		room::RoomType,
		serde::Raw,
	},
};
use serde_json::json;

use crate::{events::EventSink, levels::{self, Right, Role}, texts::gettext};

/// Answers with a "room-created" event that names the new room, or an empty room and the reason
pub async fn create_room(client: Client, name: String, is_space: bool, space: String, events: EventSink) {
	let mut request = Request::new();
	request.name = Some(name);
	request.preset = Some(RoomPreset::PrivateChat);
	if is_space {
		let mut creation = CreationContent::new();
		creation.room_type = Some(RoomType::Space);
		request.creation_content = Raw::new(&creation).ok();
	}
	let space = RoomId::parse(&space).ok();
	// The servers that know the space, which the group names as the way to it
	let via: Vec<_> = client.user_id().map(|user| user.server_name().to_owned()).into_iter().collect();
	if let (Some(space), false) = (&space, is_space) {
		let rule = JoinRule::Restricted(Restricted::new(vec![AllowRule::room_membership(space.clone())]));
		request.initial_state.push(InitialStateEvent::with_empty_state_key(RoomJoinRulesEventContent::new(rule)).to_raw_any());
		let parent = SpaceParentEventContent::new(via.clone());
		request.initial_state.push(InitialStateEvent::new(space.clone(), parent).to_raw_any());
	}
	let room = match client.create_room(request).await {
		Ok(room) => room,
		Err(error) => {
			let message = events.explain(gettext("It could not be created."), error);
			return events.send(json!({"event": "room-created", "room": "", "message": message}));
		}
	};
	// Without this only its admins could join a voice chat
	if !is_space && let Err(error) = levels::change(&room, |levels| Right::Talk.give(levels, Role::Member)).await {
		events.log(&format!("voice chat in the new room is only for its admins: {error}"));
	}
	let room_id: OwnedRoomId = room.room_id().to_owned();
	let parent = space.as_ref().map(|space| space.to_string()).unwrap_or_default();
	if let Some(space) = space.and_then(|space| client.get_room(&space)) {
		if let Err(error) = space.send_state_event_for_key(&room_id, SpaceChildEventContent::new(via)).await {
			events.notice_failure(gettext("The room was created, but it could not be added to the space."), error);
		}
	}
	events.send(json!({"event": "room-created", "room": room_id.as_str(), "is-space": is_space, "space": parent}));
}
