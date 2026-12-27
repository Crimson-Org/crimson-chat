//! The pinned messages of the open chat, kept up to date while it is open

use matrix_sdk::{
	Room,
	ruma::{
		EventId, OwnedEventId,
		events::{
			AnyMessageLikeEventContent, AnySyncMessageLikeEvent, AnySyncTimelineEvent, room::message::{MessageType, Relation},
		},
	},
};
use serde_json::{Value, json};

use crate::{
	events::EventSink,
	media::{describe_avatar, describe_message},
	patience::Patience,
	polls,
	texts::gettext,
	timeline::describe_time,
};

/// What a message says in one line
pub struct Written {
	/// The ID of the message, which for a change is the one it changed
	pub id: OwnedEventId,
	/// The first message of its thread, or empty
	pub thread: String,
	pub text: String,
}

/// None for an event that is no message people read, or a deleted one
pub fn read_message(message: &AnySyncMessageLikeEvent) -> Option<Written> {
	let (mut id, mut thread) = (message.event_id().to_owned(), String::new());
	let text = match message.original_content()? {
		AnyMessageLikeEventContent::RoomMessage(content)
			if matches!(content.msgtype, MessageType::VerificationRequest(_)) => return None,
		AnyMessageLikeEventContent::RoomMessage(content) => match content.relates_to {
			Some(Relation::Replacement(change)) => {
				id = change.event_id;
				describe_message(&change.new_content.msgtype)
			}
			relation => {
				if let Some(Relation::Thread(relation)) = relation {
					thread = relation.event_id.to_string();
				}
				describe_message(&content.msgtype)
			}
		},
		AnyMessageLikeEventContent::Sticker(_) => gettext("Sticker"),
		AnyMessageLikeEventContent::UnstablePollStart(poll) => polls::name(&poll.poll_start().question.text),
		_ => return None,
	};

	Some(Written { id, thread, text })
}

/// The message with the ID, from this computer or else from the server. The latest change of a message stands for it
///
/// None for one that is gone or cannot be read, and an error for one that did not come
pub async fn load_message(room: &Room, id: &EventId) -> matrix_sdk::Result<Option<AnySyncMessageLikeEvent>> {
	let event = match room.load_or_fetch_event(id, None).await {
		Err(error) if error.as_client_api_error().is_none() => return Err(error),
		event => event.ok(),
	};
	Ok(event.and_then(|event| match event.raw().deserialize().ok()? {
		AnySyncTimelineEvent::MessageLike(message) => Some(message),
		AnySyncTimelineEvent::State(_) => None,
	}))
}

/// A message in one line with its writer, or None for one that was deleted, cannot be read or is no message
pub async fn describe_line(room: &Room, message: &AnySyncMessageLikeEvent) -> Option<Value> {
	let Written { id, thread, text } = read_message(message)?;
	let member = room.get_member_no_sync(message.sender()).await.ok().flatten();
	let sender = member.as_ref().map_or_else(|| message.sender().localpart(), |member| member.name());
	let avatar = describe_avatar(member.as_ref().and_then(|member| member.avatar_url()));

	Some(json!({"kind": "message", "event-id": id.as_str(), "thread-id": thread, "sender": sender,
		"sender-id": message.sender().as_str(), "avatar": avatar, "time": describe_time(message.origin_server_ts()),
		"text": text, "summary": text, "is-own": room.own_user_id() == message.sender()}))
}

pub async fn follow_pinned(room: Room, open: i64, events: EventSink) {
	const SHOWN: usize = 20;
	let mut changes = room.subscribe_info();
	let mut sent = None;
	let mut patience = Patience::new();
	loop {
		let ids = room.pinned_event_ids().unwrap_or_default();
		if sent.as_ref() != Some(&ids) {
			let mut pinned = Vec::new();
			let mut is_whole = true;
			for id in ids.iter().rev().take(SHOWN) {
				match load_message(&room, id).await {
					Ok(Some(message)) => pinned.extend(describe_line(&room, &message).await),
					Ok(None) => {}
					Err(error) => {
						events.log(&format!("a pinned message did not load: {error}"));
						is_whole = false;
					}
				}
			}
			events.send(json!({"event": "pinned", "open": open, "messages": pinned}));
			if !is_whole {
				patience.wait().await;
				continue;
			}
			patience = Patience::new();
			sent = Some(ids);
		}
		if changes.next().await.is_none() {
			return;
		}
	}
}
