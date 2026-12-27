//! Who types in each chat, over every chat the sync follows, so the chat list shows it and a chat opened while
//! someone types shows it at once. The app gets the whole list of a room on each change, and keeps the latest.
//!
//! An app tells that its user stopped as they press send, and the message comes seconds later on a slow server. So
//! someone who stopped still counts as typing until their message is here, or until none came for a while.

use std::{collections::HashMap, sync::Arc, time::{Duration, Instant}};

use matrix_sdk::{
	Client, Room,
	ruma::{OwnedRoomId, OwnedUserId, UserId, events::{AnySyncMessageLikeEvent, typing::SyncTypingEvent}},
};
use serde_json::json;
use tokio::sync::Mutex;

use crate::{directory::describe_person, events::EventSink};

/// How long a message may take after its writer stopped typing
const LONGEST_SEND: Duration = Duration::from_secs(6);

struct Writer {
	user: OwnedUserId,
	stopped: Option<Instant>,
	/// The message came before the news that its writer stopped
	has_sent: bool,
}

/// Those who type in each room. The lock is held until the app has the news, so it never gets an older list last
type Writers = Arc<Mutex<HashMap<OwnedRoomId, Vec<Writer>>>>;

fn follow_list(writers: &mut Vec<Writer>, typing: Vec<OwnedUserId>) {
	writers.retain_mut(|writer| {
		let is_typing = typing.contains(&writer.user);
		if is_typing {
			writer.stopped = None;
		} else {
			writer.stopped.get_or_insert_with(Instant::now);
		}
		is_typing || !writer.has_sent
	});
	for user in typing {
		if !writers.iter().any(|writer| writer.user == user) {
			writers.push(Writer { user, stopped: None, has_sent: false });
		}
	}
}

async fn send_typing(room: &Room, writers: &[Writer], events: &EventSink) {
	let mut people = Vec::with_capacity(writers.len());

	for Writer { user, .. } in writers {
		if room.client().is_user_ignored(user).await {
			continue;
		}
		let member = room.get_member_no_sync(user).await.unwrap_or_else(|error| {
			events.log(&format!("a member who types could not be read: {error}"));
			None
		});
		let name = member.as_ref().and_then(|member| member.display_name());
		let avatar = member.as_ref().and_then(|member| member.avatar_url());
		people.push(describe_person(user, name, avatar));
	}
	events.send(json!({"event": "typing", "room": room.room_id().as_str(), "people": people}));
}

async fn hear_typing(event: SyncTypingEvent, room: Room, all_writers: Writers, events: EventSink) {
	let mut typing = event.content.user_ids;
	typing.retain(|user| user != room.own_user_id());
	let mut rooms = all_writers.lock().await;
	let writers = rooms.entry(room.room_id().to_owned()).or_default();
	follow_list(writers, typing);
	send_typing(&room, writers, &events).await;
	if writers.iter().any(|writer| writer.stopped.is_some()) {
		tokio::spawn(give_up_waiting(room.clone(), all_writers.clone(), events));
	}
}

async fn give_up_waiting(room: Room, all_writers: Writers, events: EventSink) {
	tokio::time::sleep(LONGEST_SEND).await;
	drop_writers(&room, &all_writers, &events, |writer| writer.stopped.is_some_and(|at| at.elapsed() >= LONGEST_SEND)).await;
}

async fn hear_message(sender: &UserId, room: Room, all_writers: Writers, events: EventSink) {
	drop_writers(&room, &all_writers, &events, |writer| {
		writer.has_sent |= writer.user == sender;
		writer.has_sent && writer.stopped.is_some()
	})
	.await;
}

async fn drop_writers(room: &Room, all_writers: &Writers, events: &EventSink, mut is_done: impl FnMut(&mut Writer) -> bool) {
	let mut rooms = all_writers.lock().await;
	let Some(writers) = rooms.get_mut(room.room_id()) else { return };
	let count = writers.len();
	writers.retain_mut(|writer| !is_done(writer));
	if writers.len() < count {
		send_typing(room, writers, events).await;
	}
}

/// Lasts as long as the client, which ends with the session
pub fn follow_typing(client: &Client, events: EventSink) {
	let writers = Writers::default();
	let (message_writers, message_events) = (writers.clone(), events.clone());

	client.add_event_handler(move |event: SyncTypingEvent, room: Room| hear_typing(event, room, writers.clone(), events.clone()));
	client.add_event_handler(move |event: AnySyncMessageLikeEvent, room: Room| {
		let (writers, events) = (message_writers.clone(), message_events.clone());
		async move { hear_message(event.sender(), room, writers, events).await }
	});
}
