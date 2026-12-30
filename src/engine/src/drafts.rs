//! What the user wrote in a chat or thread and has not sent yet, kept in the SDK's store so it waits there after
//! the user opens another chat or quits

use std::{collections::HashSet, error::Error, sync::{Arc, LazyLock}};

use matrix_sdk::{
	ComposerDraft, ComposerDraftType, Room,
	ruma::{EventId, OwnedEventId},
};
use matrix_sdk_ui::timeline::Timeline;
use serde::Deserialize;
use serde_json::{Value, json};
use tokio::sync::{Mutex, MutexGuard};

use crate::{events::EventSink, pinned::{describe_line, load_message}, rooms::list_anew, timeline::describe_event};

/// Held while a draft changes or is read for the app, so nothing is written over, and the app gets returned words once: in
/// the draft of a chat that opens, or on their own. It names the drafts that a window of this run holds, since one left
/// behind by an earlier run has no window to go on in
fn lock() -> impl Future<Output = MutexGuard<'static, HashSet<Vec<u8>>>> {
	static CHANGE: LazyLock<Mutex<HashSet<Vec<u8>>>> = LazyLock::new(Mutex::default);
	CHANGE.lock()
}

/// The drafts of a chat or thread. The SDK has room for one, so the store keeps the others beside it
#[derive(Clone, Copy, PartialEq, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Slot {
	Box,
	/// The message that the user put aside to write another one
	Aside,
	/// The message that the user writes in a window of its own
	Window,
}

impl Slot {
	/// What the store knows the draft by, or None for the one that the SDK keeps
	fn key(self, room: &Room, thread: Option<&EventId>) -> Option<Vec<u8>> {
		let name = match self {
			Self::Box => return None,
			Self::Aside => "aside",
			Self::Window => "window",
		};
		Some(format!("crimson.{name}.{}.{}", room.room_id(), thread.map_or("", EventId::as_str)).into_bytes())
	}
}

async fn write_draft(room: &Room, thread: Option<&EventId>, slot: Slot, draft: Option<ComposerDraft>)
	-> Result<(), Box<dyn Error + Send + Sync>> {
	match (slot.key(room, thread), draft) {
		(None, Some(draft)) => room.save_composer_draft(draft, thread).await?,
		(None, None) => room.clear_composer_draft(thread).await?,
		(Some(key), Some(draft)) => {
			room.client().state_store().set_custom_value_no_read(&key, serde_json::to_vec(&draft)?).await?;
		}
		(Some(key), None) => {
			room.client().state_store().remove_custom_value(&key).await?;
		}
	}
	Ok(())
}

async fn read_draft(room: &Room, thread: Option<&EventId>, slot: Slot)
	-> Result<Option<ComposerDraft>, Box<dyn Error + Send + Sync>> {
	let Some(key) = slot.key(room, thread) else { return Ok(room.load_composer_draft(thread).await?) };
	let kept = room.client().state_store().get_custom_value(&key).await?;
	Ok(kept.map(|kept| serde_json::from_slice(&kept)).transpose()?)
}

/// The draft, or none when it does not load
async fn find_draft(room: &Room, thread: Option<&EventId>, slot: Slot, events: &EventSink) -> Option<ComposerDraft> {
	read_draft(room, thread, slot).await.unwrap_or_else(|error| {
		events.log(&format!("the draft did not load: {error}"));
		None
	})
}

/// The start of what the chat was left with, on one line for the chat list. A change of a message is no draft
pub async fn describe_draft(room: &Room) -> String {
	const LONGEST: usize = 200;
	for slot in [Slot::Box, Slot::Window, Slot::Aside] {
		let Ok(Some(draft)) = read_draft(room, None, slot).await else { continue };
		if !matches!(draft.draft_type, ComposerDraftType::Edit { .. }) && !draft.plain_text.trim().is_empty() {
			let line = draft.plain_text.split_whitespace().collect::<Vec<_>>().join(" ");
			return line.chars().take(LONGEST).collect();
		}
	}
	String::new()
}

async fn keep_draft(room: &Room, thread: Option<&EventId>, slot: Slot, text: String, target: Option<OwnedEventId>,
	is_edit: bool, events: &EventSink) {
	let is_empty = text.is_empty() && target.is_none();
	let draft_type = match target {
		Some(event_id) if is_edit => ComposerDraftType::Edit { event_id },
		Some(event_id) => ComposerDraftType::Reply { event_id },
		None => ComposerDraftType::NewMessage,
	};
	let draft = ComposerDraft { plain_text: text, html_text: None, draft_type, attachments: Vec::new() };

	if let Err(error) = write_draft(room, thread, slot, (!is_empty).then_some(draft)).await {
		events.log(&format!("the draft was not kept: {error}"));
	}
}

/// Keeps the text and the message it answers or replaces, or forgets the draft when both are empty
pub async fn save_draft(room: &Room, thread: Option<OwnedEventId>, slot: Slot, text: String, target: String, is_edit: bool,
	events: EventSink) {
	let mut windows = lock().await;
	if let Some(key) = slot.key(room, thread.as_deref()).filter(|_| slot == Slot::Window) {
		windows.insert(key);
	}
	keep_draft(room, thread.as_deref(), slot, text, EventId::parse(&target).ok(), is_edit, &events).await;
}

/// The message that returned words are about
pub enum About {
	Answered(OwnedEventId),
	Edited(OwnedEventId),
}

/// The event that puts the words back in the box, when the chat and thread with these IDs are open
pub fn describe_returned(room: &str, thread: &str, words: &str, target: Option<&About>) -> Value {
	let (id, is_edit) = match target {
		Some(About::Answered(id)) => (id.as_str(), false),
		Some(About::Edited(id)) => (id.as_str(), true),
		None => ("", false),
	};
	json!({"event": "words-returned", "room": room, "thread": thread, "words": words, "target": id, "is-edit": is_edit})
}

/// The words in front of the text, on a line of their own
fn join(words: &str, text: &str) -> String {
	match (words, text) {
		(only, "") | ("", only) => only.to_owned(),
		_ => format!("{words}\n{text}"),
	}
}

/// Puts words in front of the draft there, and returns the event that puts them in the box. An edit that the user has not
/// finished stays in the box, so the words wait beside it. The words of an edit change their message again only when there
/// is no other draft
async fn put_in_front(room: &Room, thread: Option<&EventId>, words: String, target: Option<About>, events: &EventSink)
	-> Value {
	let is_editing =
		|draft: &Option<ComposerDraft>| draft.as_ref().is_some_and(|draft| matches!(draft.draft_type, ComposerDraftType::Edit { .. }));
	let thread_id = thread.map(EventId::as_str).unwrap_or_default();
	let mut event = describe_returned(room.room_id().as_str(), thread_id, &words, target.as_ref());
	let (mut slot, mut kept) = (Slot::Box, find_draft(room, thread, Slot::Box, events).await);

	if is_editing(&kept) {
		(slot, kept) = (Slot::Aside, find_draft(room, thread, Slot::Aside, events).await);
	}
	event["is-aside"] = json!(slot == Slot::Aside);
	let answered = match &target {
		Some(About::Answered(id)) => Some(id.clone()),
		Some(About::Edited(_)) | None => None,
	};
	let (text, about, is_edit) = match (kept, target) {
		(None, Some(About::Edited(id))) if slot == Slot::Box => (words, Some(id), true),
		(None, _) => (words, answered, false),
		(Some(ComposerDraft { plain_text, draft_type: ComposerDraftType::Reply { event_id }, .. }), _) =>
			(join(&words, &plain_text), Some(event_id), false),
		(Some(draft), _) => (join(&words, &draft.plain_text), answered, false),
	};

	keep_draft(room, thread, slot, text, about, is_edit, events).await;
	event
}

/// Puts words that could not go out back in the draft there, and in the box, which may hold more, if it shows
pub async fn give_back(room: Room, thread: Option<OwnedEventId>, words: String, target: Option<About>, events: EventSink) {
	let _windows = lock().await;
	events.send(put_in_front(&room, thread.as_deref(), words, target, &events).await);
	list_anew(&room).await;
}

/// Puts what a window held back with the other drafts, and returns the event that puts it in the box
async fn empty_window(room: &Room, thread: Option<&EventId>, events: &EventSink) -> Option<Value> {
	let draft = find_draft(room, thread, Slot::Window, events).await?;
	let target = match draft.draft_type {
		ComposerDraftType::NewMessage => None,
		ComposerDraftType::Reply { event_id } => Some(About::Answered(event_id)),
		ComposerDraftType::Edit { event_id } => Some(About::Edited(event_id)),
	};
	let event = put_in_front(room, thread, draft.plain_text, target, events).await;
	keep_draft(room, thread, Slot::Window, String::new(), None, false, events).await;
	Some(event)
}

/// The window of the chat or thread closed, so its message goes on in the box
pub async fn leave_window(room: Room, thread: Option<OwnedEventId>, events: EventSink) {
	let mut windows = lock().await;
	if let Some(key) = Slot::Window.key(&room, thread.as_deref()) {
		windows.remove(&key);
	}
	if let Some(event) = empty_window(&room, thread.as_deref(), &events).await {
		events.send(event);
		list_anew(&room).await;
	}
}

/// A draft in the app whose message has only its ID there, since the timeline does not hold it
pub struct MissingTarget {
	pub event_id: OwnedEventId,
	pub open: i64,
}

/// Sends the message once it loads, for whichever draft holds it by then
pub async fn load_missing(timeline: Arc<Timeline>, missing: MissingTarget, events: EventSink) {
	let room = timeline.room();
	let Ok(Some(message)) = load_message(room, &missing.event_id).await else { return };

	if let Some(line) = describe_line(room, &message).await {
		events.send(json!({"event": "draft", "open": missing.open, "is-late": true, "target": line}));
	}
}

/// Sends a draft with the message it answers or replaces. One that is not loaded still has its ID, so a change of it
/// never goes out as a new message
async fn send_draft(timeline: &Timeline, draft: Option<ComposerDraft>, slot: Slot, open: i64, events: &EventSink)
	-> Option<MissingTarget> {
	let (text, kind) =
		draft.map_or((String::new(), ComposerDraftType::NewMessage), |draft| (draft.plain_text, draft.draft_type));
	let (target, is_edit) = match kind {
		ComposerDraftType::NewMessage => (None, false),
		ComposerDraftType::Reply { event_id } => (Some(event_id), false),
		ComposerDraftType::Edit { event_id } => (Some(event_id), true),
	};
	let mut event =
		json!({"event": "draft", "open": open, "text": text, "is-edit": is_edit, "is-aside": slot == Slot::Aside});
	let mut missing = None;
	if let Some(event_id) = target {
		let item = timeline.item_by_event_id(&event_id).await;
		event["target"] = match &item {
			Some(item) => describe_event(item, timeline.room().own_user_id(), false, None),
			None => json!({"kind": "message", "event-id": event_id.as_str()}),
		};
		missing = item.is_none().then_some(MissingTarget { event_id, open });
	}
	events.send(event);
	missing
}

/// Sends the drafts of the chat or thread that the timeline shows: the message put aside, if any, and then what the box
/// was left with, which is empty for none. Returns the messages that did not load yet
pub async fn load_drafts(timeline: &Timeline, thread: Option<&EventId>, open: i64, events: &EventSink)
	-> Vec<MissingTarget> {
	let windows = lock().await;
	let mut missing = Vec::new();

	if Slot::Window.key(timeline.room(), thread).is_some_and(|key| !windows.contains(&key)) {
		empty_window(timeline.room(), thread, events).await;
	}
	for slot in [Slot::Aside, Slot::Box] {
		let draft = find_draft(timeline.room(), thread, slot, events).await;
		if slot == Slot::Box || draft.is_some() {
			missing.extend(send_draft(timeline, draft, slot, open, events).await);
		}
	}
	missing
}
