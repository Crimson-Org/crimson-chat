//! Remembers what was deleted in each chat since the app started. The library may take a deleted reply out of the wrong
//! thread, and what is still on its way from the server may hold a message from before it was deleted.

use std::{
	collections::{HashMap, HashSet},
	sync::{Arc, LazyLock},
};

use matrix_sdk::{
	Client, Room,
	deserialized_responses::TimelineEvent,
	ruma::{
		OwnedEventId, OwnedRoomId,
		events::{AnySyncMessageLikeEvent, AnySyncTimelineEvent, room::redaction::SyncRoomRedactionEvent},
	},
};
use tokio::sync::watch;

pub type Deleted = Arc<HashSet<OwnedEventId>>;

fn all_deleted() -> &'static watch::Sender<HashMap<OwnedRoomId, Deleted>> {
	static ALL: LazyLock<watch::Sender<HashMap<OwnedRoomId, Deleted>>> = LazyLock::new(Default::default);
	&ALL
}

/// Lasts as long as the client, which ends with the session
pub fn follow_deletions(client: &Client) {
	client.add_event_handler(async |event: SyncRoomRedactionEvent, room: Room| {
		remember(&room, [event]);
	});
}

/// Remembers and returns what these messages of the chat delete. Those that came while the app was away never reach a
/// handler
pub fn read_deletions<'a>(room: &Room, events: impl IntoIterator<Item = &'a TimelineEvent>) -> Vec<OwnedEventId> {
	remember(room, events.into_iter().filter_map(|event| match event.raw().deserialize() {
		Ok(AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::RoomRedaction(deletion))) => Some(deletion),
		_ => None,
	}))
}

fn remember(room: &Room, deletions: impl IntoIterator<Item = SyncRoomRedactionEvent>) -> Vec<OwnedEventId> {
	let rules = room.clone_info().room_version_rules_or_default().redaction;
	let ids: Vec<_> = deletions.into_iter().filter_map(|deletion| Some(deletion.redacts(&rules)?.to_owned())).collect();

	all_deleted().send_if_modified(|all| {
		let is_known = |id| all.get(room.room_id()).is_some_and(|deleted| deleted.contains(id));
		let has_more = !ids.iter().all(is_known);
		if has_more {
			Arc::make_mut(all.entry(room.room_id().to_owned()).or_default()).extend(ids.iter().cloned());
		}
		has_more
	});
	ids
}

/// The deletions in one chat
pub struct Deletions {
	room: OwnedRoomId,
	all: watch::Receiver<HashMap<OwnedRoomId, Deleted>>,
	known: usize,
}

impl Deletions {
	/// Returns what is deleted by now, and what tells of more
	pub fn follow(room: &Room) -> (Deleted, Self) {
		let all = all_deleted().subscribe();
		let deleted = all.borrow().get(room.room_id()).cloned().unwrap_or_default();
		let known = deleted.len();

		(deleted, Self { room: room.room_id().to_owned(), all, known })
	}

	/// Waits until more is deleted
	pub async fn next(&mut self) -> Deleted {
		let has_more = |all: &HashMap<_, Deleted>| all.get(&self.room).is_some_and(|deleted| deleted.len() > self.known);
		let deleted = self.all.wait_for(has_more).await.expect("the sender lives as long as the app")[&self.room].clone();

		self.known = deleted.len();
		deleted
	}
}
