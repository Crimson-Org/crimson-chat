//! What the server turned down for good. The library keeps it, and holds back everything after it in the chat. A message
//! has a row where the user sends it again or deletes it. A reaction, an edit, a vote and a deletion have none and would look
//! sent, so they are taken back. So is a message that is too long, which would hold back the others for good

use matrix_sdk::{
	Error, Room,
	ruma::{
		EventId, OwnedEventId, OwnedTransactionId,
		api::error::ErrorCode,
		events::{
			AnyMessageLikeEventContent,
			room::message::{MessageType, Relation, RoomMessageEventContent},
		},
	},
	send_queue::{LocalEcho, LocalEchoContent, RoomSendQueueError},
	store::{QueueWedgeError, QueuedRequestKind, SerializableEventContent},
};
use matrix_sdk_common::serde_helpers::extract_thread_root;
use serde_json::{Value, json};
use tokio::sync::Mutex;

use crate::{
	drafts::{About, give_back},
	events::EventSink,
	room_names::name_room,
	texts::{gettext_f, marked},
	timeline::read_typed,
};

pub fn to_error(error: RoomSendQueueError) -> Error {
	Error::UnknownError(Box::new(error))
}

/// Tells that a change in the chat with this name was not sent, or None for a message, which has a row of its own
fn describe_change(change: &SerializableEventContent, name: &str) -> Option<String> {
	let (content, kind) = change.raw();
	let relation = content.get_field::<Value>("m.relates_to").ok().flatten()?;
	let sentence = match relation["rel_type"].as_str()? {
		"m.thread" => return None,
		"m.annotation" => marked("Your reaction in {name} was not sent."),
		"m.replace" => marked("Your edit in {name} was not sent."),
		_ if kind.ends_with("poll.response") => marked("Your vote in {name} was not sent."),
		_ => marked("Your change in {name} was not sent."),
	};

	Some(gettext_f(sentence, &[("name", name)]))
}

/// The thread that a message goes to, which is empty for none
fn read_thread(message: &LocalEchoContent) -> String {
	let LocalEchoContent::Event { serialized_event, .. } = message else { return String::new() };
	let relation = serialized_event.raw().0.get_field::<Value>("m.relates_to").ok().flatten().unwrap_or_default();

	if relation["rel_type"] == "m.thread" { relation["event_id"].as_str().unwrap_or_default().to_owned() } else { String::new() }
}

fn read_message(change: &SerializableEventContent) -> Option<RoomMessageEventContent> {
	match change.deserialize().ok()? {
		AnyMessageLikeEventContent::RoomMessage(message) => Some(message),
		_ => None,
	}
}

fn has_file(message: &RoomMessageEventContent) -> bool {
	!matches!(message.msgtype, MessageType::Text(_) | MessageType::Emote(_))
}

/// The thread that the message is in, where one that is gone counts as in none
async fn find_thread(room: &Room, message: &EventId) -> matrix_sdk::Result<Option<OwnedEventId>> {
	match room.load_or_fetch_event(message, None).await {
		Ok(event) => Ok(extract_thread_root(event.raw())),
		Err(error) if error.as_client_api_error().is_none() => Err(error),
		Err(_) => Ok(None),
	}
}

/// What goes back in the box of a chat or thread
struct Written {
	words: String,
	target: Option<About>,
	thread: Option<OwnedEventId>,
}

impl Written {
	async fn read(room: &Room, change: &LocalEchoContent) -> matrix_sdk::Result<Option<Self>> {
		let LocalEchoContent::Event { serialized_event, .. } = change else { return Ok(None) };
		let Some(message) = read_message(serialized_event) else { return Ok(None) };
		let words = read_typed(&message.msgtype);

		Ok(Some(match message.relates_to {
			Some(Relation::Replacement(edit)) => Self {
				words: read_typed(&edit.new_content.msgtype),
				thread: find_thread(room, &edit.event_id).await?,
				target: Some(About::Edited(edit.event_id)),
			},
			Some(Relation::Reply(reply)) =>
				Self { words, target: Some(About::Answered(reply.in_reply_to.event_id)), thread: None },
			Some(Relation::Thread(thread)) => Self {
				words,
				target: thread.in_reply_to.filter(|_| !thread.is_falling_back).map(|answered| About::Answered(answered.event_id)),
				thread: Some(thread.event_id),
			},
			_ => Self { words, target: None, thread: None },
		}))
	}
}

/// Whether the message goes out by itself later, once someone is confirmed or the server takes the session again
fn is_put_off(refusal: &QueueWedgeError) -> bool {
	matches!(refusal, QueueWedgeError::IdentityViolations { .. } | QueueWedgeError::CrossVerificationRequired
		| QueueWedgeError::ExpiredAccessToken)
}

/// Whether the server takes no message that long, so sending it again never helps
fn is_too_long(refusal: &QueueWedgeError) -> bool {
	refusal.to_string().contains(ErrorCode::TooLarge.as_str())
}

/// The sentence with why it happened, when the user can do something about that
fn explain(sentence: String, refusal: &QueueWedgeError, events: &EventSink) -> String {
	let sentence = events.plain(sentence, refusal);

	if is_too_long(refusal) { gettext_f("{failure}\nThe text is too long.", &[("failure", &sentence)]) } else { sentence }
}

/// Whether a file that failed to upload holds back the rest. The library lists it after all that waits behind it
async fn is_behind_file(room: &Room) -> matrix_sdk::Result<bool> {
	let waiting = room.client().state_store().load_send_queue_requests(room.room_id()).await?;
	Ok(waiting.first().is_some_and(|first| matches!(first.kind, QueuedRequestKind::MediaUpload { .. })
		&& first.error.as_ref().is_some_and(|refusal| !is_put_off(refusal))))
}

/// Takes a change back, and first puts its words back in the box, so nobody has to write them again. Answers whether it
/// was still there, since several looks at a chat may go on at once
async fn take_back(room: &Room, change: &LocalEcho, events: &EventSink) -> matrix_sdk::Result<bool> {
	static TURN: Mutex<()> = Mutex::const_new(());
	let written = Written::read(room, &change.content).await?;
	let _turn = TURN.lock().await;
	let waiting = room.client().state_store().load_send_queue_requests(room.room_id()).await?;
	let (LocalEchoContent::Event { send_handle, .. } | LocalEchoContent::Redaction { send_handle, .. }
		| LocalEchoContent::React { send_handle, .. }) = &change.content;

	if !waiting.iter().any(|request| request.transaction_id == change.transaction_id) {
		return Ok(false);
	}
	if let Some(Written { words, target, thread }) = written.filter(|written| !written.words.is_empty()) {
		give_back(room.clone(), thread, words, target, events.clone()).await;
	}
	let is_taken_back = send_handle.abort().await.map_err(|error| to_error(RoomSendQueueError::StorageError(error)))?;
	if is_taken_back && matches!(change.content, LocalEchoContent::Redaction { .. }) {
		events.send(json!({"event": "deletion-refused", "room": room.room_id().as_str()}));
	}
	Ok(is_taken_back)
}

/// Takes back each change that cannot go out, and tells the user, since the chat may not be open. Also tells about the
/// message that was refused just now, unless its row shows
pub async fn settle(room: Room, refused_now: Option<OwnedTransactionId>, events: EventSink) -> matrix_sdk::Result<()> {
	let (echoes, _) = room.send_queue().subscribe().await.map_err(to_error)?;
	let name = name_room(&room);
	let mut is_blocked = is_behind_file(&room).await?;

	for echo in echoes {
		let unsent = || gettext_f("Your message in {name} was not sent.", &[("name", &name)]);
		let (refusal, change) = match &echo.content {
			LocalEchoContent::Event { send_error, serialized_event, .. } => {
				// Its row could only send it again in vain
				let is_lost = send_error.as_ref().is_some_and(is_too_long)
					&& read_message(serialized_event).is_some_and(|message| !has_file(&message));
				(send_error, describe_change(serialized_event, &name).or_else(|| is_lost.then(unsent)))
			}
			LocalEchoContent::Redaction { send_error, .. } =>
				(send_error, Some(gettext_f("A message in {name} was not deleted.", &[("name", &name)]))),
			LocalEchoContent::React { .. } => continue,
		};
		let refusal = refusal.as_ref().filter(|refusal| !is_put_off(refusal));
		match (change, refusal) {
			(Some(change), Some(refusal)) => if take_back(&room, &echo, &events).await? {
				events.notice(explain(change, refusal, &events));
			}
			(Some(change), None) if is_blocked => if take_back(&room, &echo, &events).await? {
				events.notice(gettext_f("{change}\nSend or delete the message that failed before it.",
					&[("change", &change)]));
			}
			(None, Some(refusal)) => {
				is_blocked = true;
				if refused_now.as_ref() == Some(&echo.transaction_id) {
					events.send(json!({"event": "notice", "message": explain(unsent(), refusal, &events),
						"room": room.room_id().as_str(), "thread": read_thread(&echo.content)}));
				}
			}
			(_, None) => {}
		}
	}
	Ok(())
}
