//! New messages that the user's push rules say to notify about, as the sync brings them, for the app to show on
//! the desktop. The rules live on the server, so a muted chat stays quiet here as on every other device.

use std::{
	collections::{HashMap, VecDeque},
	sync::{Arc, Mutex, MutexGuard},
};

use matrix_sdk::{
	Client, Room, RoomRecencyStamp, RoomState,
	deserialized_responses::RawAnySyncOrStrippedTimelineEvent,
	ruma::{
		EventId, MilliSecondsSinceUnixEpoch, OwnedEventId, OwnedRoomId,
		events::{
			AnyMessageLikeEventContent, AnySyncTimelineEvent,
			receipt::{ReceiptThread, ReceiptType, SyncReceiptEvent},
			room::encrypted::Relation,
		},
	},
	sync::Notification,
};
use matrix_sdk_ui::room_list_service::{RoomListService, State};
use serde_json::json;

use crate::{
	events::EventSink,
	notification_rules::is_highlight,
	people::name_member,
	pinned,
	room_names::describe_name,
	rooms::{can_write, find_inviter},
	texts::gettext,
};

/// The thread of a message, or empty, and its text as one line, or None for an event that is not a message people read
fn describe_message(event: &AnySyncTimelineEvent) -> Option<(String, String)> {
	let AnySyncTimelineEvent::MessageLike(message) = event else { return None };
	// Its key may come much later, and the user wants to know now
	if let Some(AnyMessageLikeEventContent::RoomEncrypted(content)) = message.original_content() {
		let thread = match content.relates_to {
			Some(Relation::Thread(thread)) => thread.event_id.to_string(),
			_ => String::new(),
		};
		return Some((thread, gettext("New message")));
	}
	pinned::read_message(message).map(|written| (written.thread, written.text))
}

#[derive(Clone, PartialEq)]
struct Heard {
	id: OwnedEventId,
	time: MilliSecondsSinceUnixEpoch,
}

#[derive(Default)]
struct Told {
	messages: VecDeque<OwnedEventId>,
	/// The newest message that the user heard about, and may not have read, of each chat and thread
	waiting: HashMap<(OwnedRoomId, String), Heard>,
	invites: HashMap<OwnedRoomId, Option<RoomRecencyStamp>>,
	/// The stamp of the newest room when the app started, or None until a new device has its first list
	start: Option<RoomRecencyStamp>,
}

/// What the user heard about. The sync sends a message again when a chat's subscription grows, and an invite again as long
/// as it waits, and each one notifies once
#[derive(Clone, Default)]
pub struct Notified(Arc<Mutex<Told>>);

impl Notified {
	const KEPT: usize = 200;

	fn lock(&self) -> MutexGuard<'_, Told> {
		self.0.lock().unwrap_or_else(|poisoned| poisoned.into_inner())
	}

	/// Whether the message is new to this list, which then keeps it
	fn add_message(&self, id: &EventId) -> bool {
		let messages = &mut self.lock().messages;
		if messages.iter().any(|known| known == id) {
			return false;
		}
		if messages.len() == Self::KEPT {
			messages.pop_front();
		}
		messages.push_back(id.to_owned());
		true
	}

	/// The threads of the room that wait to be read, with an empty name for the chat itself
	fn list_waiting(&self, room: &Room) -> Vec<(String, Heard)> {
		self.lock().waiting.iter().filter(|((id, _), _)| id == room.room_id())
			.map(|((_, thread), heard)| (thread.clone(), heard.clone())).collect()
	}

	/// Whether the invite came after the start and is new to this list, which then keeps it. An invite has no time, but the
	/// server stamps each one, so a second invite to the same room is told apart from the first
	fn add_invite(&self, room: &Room) -> bool {
		let stamp = room.recency_stamp();
		let mut told = self.lock();
		let is_known = told.invites.insert(room.room_id().to_owned(), stamp) == Some(stamp);

		!is_known && told.start.is_some_and(|start| stamp.is_none_or(|stamp| stamp > start))
	}
}

/// Tells old invites from new ones. The rooms that the app knows from before mark the start, and on a new device those
/// of its first list do
/// Call it before the sync brings news
pub fn mark_start(client: Client, service: Arc<RoomListService>, notified: Notified) -> impl Future<Output = ()> {
	let find_newest = move || client.rooms().iter().filter_map(|room| room.recency_stamp()).max();
	let known = find_newest();

	notified.lock().start = known;
	async move {
		let mut states = service.state();
		while known.is_none() && !matches!(states.get(), State::SettingUp | State::Recovering | State::Running) {
			if states.next().await.is_none() {
				return;
			}
		}
		if known.is_none() {
			notified.lock().start = find_newest().or(Some(0.into()));
		}
	}
}

async fn describe_sender(room: &Room, event: &AnySyncTimelineEvent, events: &EventSink) -> String {
	let member = room.get_member_no_sync(event.sender()).await.unwrap_or_else(|error| {
		events.log(&format!("the sender of a notification is unknown: {error}"));
		None
	});
	name_member(member.as_ref(), event.sender())
}

async fn describe_title(room: &Room, sender: &str, events: &EventSink) -> String {
	match room.display_name().await {
		Ok(name) => describe_name(name),
		Err(error) => {
			events.log(&format!("the chat of a notification has no name: {error}"));
			sender.to_owned()
		}
	}
}

async fn notify_invite(room: Room, notified: Notified, events: EventSink) {
	if room.state() != RoomState::Invited || !notified.add_invite(&room) {
		return;
	}
	let sender = match find_inviter(&room).await {
		Ok((_, name)) => Some(name),
		Err(error) => {
			events.log(&format!("the sender of an invite is unknown: {error}"));
			None
		}
	};
	let title = describe_title(&room, sender.as_deref().unwrap_or_default(), &events).await;

	events.send(json!({"event": "notify", "room": room.room_id().as_str(), "title": title,
		"sender": sender.unwrap_or_default(), "body": "", "is-invite": true, "is-space": room.is_space(),
		"is-mention": true}));
}

async fn notify(notification: Notification, room: Room, started: MilliSecondsSinceUnixEpoch, notified: Notified,
	events: EventSink) {
	let RawAnySyncOrStrippedTimelineEvent::Sync(raw) = notification.event else {
		return notify_invite(room, notified, events).await;
	};
	let event = match raw.deserialize() {
		Ok(event) => event,
		Err(error) => return events.log(&format!("a notification could not be read: {error}")),
	};
	// The first sync brings messages from before the start, which the chat list already counts as unread
	let is_new = event.origin_server_ts() >= started && room.own_user_id() != event.sender();
	let Some((thread, text)) = describe_message(&event).filter(|_| is_new) else { return };
	if !notified.add_message(event.event_id()) {
		return;
	}
	let sender = describe_sender(&room, &event, &events).await;
	let title = describe_title(&room, &sender, &events).await;
	let is_direct = room.is_direct().await.unwrap_or_else(|error| {
		events.log(&format!("a notification's chat is not known as direct or not: {error}"));
		false
	});
	let sender = if is_direct { String::new() } else { sender };

	let can_reply = can_write(&room).await;
	let place = (room.room_id().to_owned(), thread);
	let heard = Heard { id: event.event_id().to_owned(), time: event.origin_server_ts() };

	// The receipt may already be here, as after a while without a connection, or come right now
	notified.lock().waiting.insert(place.clone(), heard.clone());
	follow_receipt(room, notified.clone(), events.clone()).await;
	let told = notified.lock();
	if told.waiting.get(&place) == Some(&heard) {
		events.send(json!({"event": "notify", "room": place.0.as_str(), "thread": place.1, "title": title, "sender": sender,
			"body": text, "event-id": heard.id.as_str(), "can-reply": can_reply,
			"is-mention": is_direct || is_highlight(&notification.actions)}));
	}
}

/// Whether the user saw the message, or a later one, on any device
async fn is_read(room: &Room, thread: &str, heard: &Heard) -> matrix_sdk::Result<bool> {
	let place = EventId::parse(thread).map_or(ReceiptThread::Main, ReceiptThread::Thread);

	for place in [ReceiptThread::Unthreaded, place] {
		for kind in [ReceiptType::Read, ReceiptType::ReadPrivate] {
			let Some((seen, receipt)) = room.load_user_receipt(kind, &place, room.own_user_id()).await? else { continue };
			if seen == heard.id {
				return Ok(true);
			}
			if receipt.ts.is_some_and(|time| time >= heard.time)
				&& room.load_or_fetch_event(&seen, None).await?.timestamp().is_some_and(|time| time >= heard.time) {
				return Ok(true);
			}
		}
	}
	Ok(false)
}

/// Tells when the user read what they heard about, on this or another device
async fn follow_receipt(room: Room, notified: Notified, events: EventSink) {
	for (thread, heard) in notified.list_waiting(&room) {
		match is_read(&room, &thread, &heard).await {
			Ok(true) => {}
			Ok(false) => continue,
			Err(error) => {
				events.log(&format!("nobody knows whether a notification was read: {error}"));
				continue;
			}
		}
		let place = (room.room_id().to_owned(), thread);
		let mut told = notified.lock();
		// A newer message may have come meanwhile
		if told.waiting.get(&place) == Some(&heard) {
			told.waiting.remove(&place);
			events.send(json!({"event": "seen", "room": room.room_id().as_str(), "thread": place.1}));
		}
	}
}

pub async fn follow_notifications(client: &Client, notified: Notified, events: EventSink) {
	let started = MilliSecondsSinceUnixEpoch::now();
	let (heard, told) = (notified.clone(), events.clone());

	client.add_event_handler(move |_: SyncReceiptEvent, room: Room| follow_receipt(room, heard.clone(), told.clone()));
	client
		.register_notification_handler(move |notification, room, _| {
			notify(notification, room, started, notified.clone(), events.clone())
		})
		.await;
}
