//! How many chats wait to be read in each space and in the chats in no space, over every chat, since the
//! chat list shows only one of them at a time. A mention, a direct message or an invite waits for the user alone,
//! which also marks the tray.

use std::collections::HashMap;

use matrix_sdk::{
	Client, Room, RoomState,
	notification_settings::{NotificationSettings, RoomNotificationMode},
	ruma::OwnedRoomId,
};
use serde_json::{Value, json};
use tokio::sync::{broadcast::error::{RecvError, TryRecvError}, watch};

use crate::{events::EventSink, just_read, rooms::{RoomFilter, is_low_priority}};

#[derive(Clone, Copy, Default, PartialEq)]
struct Badge {
	unread: i64,
	is_wanted: bool,
}

/// Whether the chat list shows the chat that this one moved to in its place
pub fn is_left_behind(room: &Room) -> bool {
	let next = room.successor_room().and_then(|next| room.client().get_room(&next.room_id));

	next.is_some_and(|next| !matches!(next.state(), RoomState::Invited | RoomState::Knocked))
}

/// Whether the chat waits to be read, and whether it waits for the user alone, or None for a read chat. A muted
/// chat waits only with a mention, and a low priority chat never does
async fn read_waiting(room: &Room, settings: &NotificationSettings, events: &EventSink) -> Option<bool> {
	let is_invite = room.state() == RoomState::Invited;
	let is_muted = settings.get_user_defined_room_notification_mode(room.room_id()).await == Some(RoomNotificationMode::Mute);
	let unread = just_read::count_unread(room);
	let is_unread = room.state() == RoomState::Joined
		&& (unread.messages > 0 || unread.is_marked)
		&& (!is_muted || unread.mentions > 0);

	if room.is_space() || is_low_priority(room) || !(is_invite || is_unread) || is_left_behind(room) {
		return None;
	}
	let is_direct = is_unread && room.is_direct().await.unwrap_or_else(|error| {
		events.log(&format!("a chat is not known as direct or not: {error}"));
		false
	});
	Some(is_invite || is_direct || unread.mentions > 0)
}

/// The spaces of each room in one, by ID, built once for each change to the spaces
fn map_homes(space_rooms: &HashMap<OwnedRoomId, Vec<OwnedRoomId>>) -> HashMap<OwnedRoomId, Vec<String>> {
	let mut homes: HashMap<OwnedRoomId, Vec<String>> = HashMap::new();

	for (space, rooms) in space_rooms {
		for room in rooms {
			homes.entry(room.clone()).or_default().push(space.to_string());
		}
	}
	homes
}

/// The badge of each space by its ID, and of the chats in no space by an empty ID
async fn count_badges(client: &Client, settings: &NotificationSettings, spaces: &[String],
	homes: &HashMap<OwnedRoomId, Vec<String>>, events: &EventSink)
	-> HashMap<String, Badge> {
	let no_space = [String::new()];
	let mut badges: HashMap<String, Badge> =
		spaces.iter().chain(&no_space).map(|space| (space.clone(), Badge::default())).collect();

	for room in client.rooms() {
		let Some(is_wanted) = read_waiting(&room, settings, events).await else { continue };
		for home in homes.get(room.room_id()).map_or(&no_space[..], Vec::as_slice) {
			let badge = badges.entry(home.clone()).or_default();
			badge.unread += 1;
			badge.is_wanted |= is_wanted;
		}
	}
	badges
}

fn describe(badges: &HashMap<String, Badge>) -> Value {
	let described: Vec<_> = badges
		.iter()
		.map(|(space, badge)| json!({"id": space, "unread": badge.unread, "is-wanted": badge.is_wanted}))
		.collect();

	json!({"event": "badges", "badges": described})
}

/// Counts again after each change to a room, to the spaces or to which chats are muted, until the session ends.
/// The filter also changes with each letter of a search, which leaves the counts as they are
pub async fn follow_badges(client: Client, settings: NotificationSettings, mut filter: watch::Receiver<RoomFilter>,
	events: EventSink) {
	let mut updates = client.room_info_notable_update_receiver();
	let mut rule_changes = settings.subscribe_to_changes();
	let mut space_rooms = HashMap::new();
	let mut spaces = Vec::new();
	let mut homes = HashMap::new();
	let mut needs_count = true;
	let mut sent = None;

	loop {
		let changed_rooms = {
			let shown = filter.borrow_and_update();
			(shown.space_rooms != space_rooms).then(|| shown.space_rooms.clone())
		};
		if let Some(changed_rooms) = changed_rooms {
			space_rooms = changed_rooms;
			spaces = space_rooms.keys().map(ToString::to_string).collect();
			homes = map_homes(&space_rooms);
			needs_count = true;
		}
		if needs_count {
			let badges = count_badges(&client, &settings, &spaces, &homes, &events).await;
			if sent.as_ref() != Some(&badges) {
				events.send(describe(&badges));
				sent = Some(badges);
			}
		}
		tokio::select! {
			update = updates.recv() => {
				if matches!(update, Err(RecvError::Closed)) {
					return;
				}
				// A sync changes many rooms at once, so one count covers the whole batch
				while matches!(updates.try_recv(), Ok(_) | Err(TryRecvError::Lagged(_))) {}
				needs_count = true;
			}
			changed = filter.changed() => {
				if changed.is_err() {
					return;
				}
				needs_count = false;
			}
			changed = rule_changes.recv() => {
				if matches!(changed, Err(RecvError::Closed)) {
					return;
				}
				needs_count = true;
			}
		}
	}
}
