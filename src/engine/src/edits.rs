//! Goes back through the versions of an edited message, the newest first, a page at a time as the user scrolls.
//! Each one has the words marked that are new in it

use std::sync::Arc;

use matrix_sdk::{
	Room, check_validity_of_replacement_events,
	deserialized_responses::TimelineEvent,
	room::{IncludeRelations, RelationsOptions},
	ruma::{
		OwnedEventId, UserId,
		events::{
			AnyMessageLikeEventContent, AnySyncMessageLikeEvent, AnySyncTimelineEvent,
			poll::unstable_start::UnstablePollStartEventContent,
			relation::RelationType,
			room::message::{MessageType, Relation},
		},
		html::{HtmlSanitizerMode, RemoveReplyFallback},
	},
};
use serde_json::{Value, json};
use tokio::sync::Notify;

use crate::{
	browse::{send, to_row},
	edit_marks::mark_changes,
	events::EventSink,
	hiding,
	media::describe_message,
	patience::Patience,
	picture_rules::hide_pictures,
	texts::gettext,
	timeline::{add_fields, describe_time, describe_words},
};

fn describe_poll(poll: &UnstablePollStartEventContent) -> MessageType {
	let poll = poll.poll_start();
	let answers = poll.answers.iter().map(|answer| answer.text.as_str());

	MessageType::text_plain([poll.question.text.as_str()].into_iter().chain(answers).collect::<Vec<_>>().join("\n"))
}

/// What one version says, or None for a deleted one
fn read_version(message: &AnySyncMessageLikeEvent) -> Option<MessageType> {
	match message.original_content()? {
		AnyMessageLikeEventContent::RoomMessage(content) => match content.relates_to {
			Some(Relation::Replacement(change)) => Some(change.new_content.msgtype),
			relation => {
				let mut words = content.msgtype;
				// Some apps put a copy of the answered message in a reply
				let copy = if relation.is_some() { RemoveReplyFallback::Yes } else { RemoveReplyFallback::No };
				words.sanitize(HtmlSanitizerMode::Compat, copy);
				Some(words)
			}
		},
		AnyMessageLikeEventContent::UnstablePollStart(poll) => Some(describe_poll(&poll)),
		_ => None,
	}
}

fn describe_version(event: &TimelineEvent, sender: &str, is_edit: bool) -> Option<Value> {
	let Ok(AnySyncTimelineEvent::MessageLike(message)) = event.raw().deserialize() else { return None };
	let words = read_version(&message)?;
	let mut written = describe_words(&words, sender);

	// A picture without a caption
	if written.text.is_empty() {
		written = describe_words(&MessageType::text_plain(describe_message(&words)), sender);
	}
	let mut version = written.describe();
	add_fields(&mut version, json!({"kind": "message", "event-id": message.event_id().as_str(), "is-edited": is_edit,
		"sender-id": message.sender().as_str(), "time": describe_time(message.origin_server_ts())}));
	Some(version)
}

/// The chat shows no edit that breaks a rule of Matrix, such as one by somebody else, or one that a server slipped
/// unencrypted into an encrypted chat
fn is_valid(edit: &TimelineEvent, first: &TimelineEvent) -> bool {
	check_validity_of_replacement_events(first.raw(), first.encryption_info().map(AsRef::as_ref), edit.raw(),
		edit.encryption_info().map(AsRef::as_ref)).is_ok()
}

/// Sends the newest versions of the message in "browsed" events, and older ones each time more are wanted
pub async fn browse_edits(room: Room, id: OwnedEventId, open: i64, more: Arc<Notify>, events: EventSink) {
	const PAGE: u32 = 40;
	let (mut patience, mut from) = (Patience::new(), None);
	let (mut rows, mut sent) = (Vec::new(), Vec::new());
	// The oldest version so far, which waits for the one before it to have its new words marked
	let mut oldest: Option<Value> = None;
	let first = loop {
		match room.load_or_fetch_event(&id, None).await {
			Ok(event) => break event,
			Err(error) if error.as_client_api_error().is_some() => return send(open, &mut sent, Vec::new(), true, &events),
			Err(error) => events.log(&format!("an edited message did not load: {error}")),
		}
		patience.wait().await;
	};
	let writer = first.sender();
	let member = match &writer {
		Some(writer) => room.get_member_no_sync(writer).await.ok().flatten(),
		None => None,
	};
	let name = member.as_ref().map(|member| member.name());
	let sender = name.or(writer.as_deref().map(UserId::localpart)).unwrap_or_default();
	let rules = hiding::get_rules();
	let hides_in_chat = rules.hides_in(hiding::read_chat(&room, &events).await, hiding::is_private(&room));
	let waiting = rules.find_waiting(id.as_str(), writer.as_deref() == Some(room.own_user_id()), hides_in_chat);
	let finish = |mut version: Value| {
		hide_pictures(&mut version, waiting);
		to_row(version)
	};

	loop {
		let options = RelationsOptions { from: from.clone(), limit: Some(PAGE.into()),
			include_relations: IncludeRelations::RelationsOfType(RelationType::Replacement), ..Default::default() };
		let mut found = Vec::new();
		match room.relations(id.clone(), options).await {
			Ok(page) => {
				let edits = page.chunk.iter().filter(|edit| is_valid(edit, &first));
				found.extend(edits.filter_map(|edit| describe_version(edit, sender, true)));
				from = page.next_batch_token;
			}
			// A server that refuses does so the next time too
			Err(error) if error.as_client_api_error().is_some() => {
				events.notice_failure(gettext("Some edits could not be loaded."), error);
				from = None;
			}
			Err(error) => {
				events.log(&format!("the edits of a message did not load: {error}"));
				patience.wait().await;
				continue;
			}
		}
		patience = Patience::new();
		let is_complete = from.is_none();
		if is_complete {
			found.extend(describe_version(&first, sender, false));
		}
		for version in found {
			if let Some(mut newer) = oldest.take() {
				mark_changes(&mut newer, &version);
				rows.push(finish(newer));
			}
			oldest = Some(version);
		}
		if is_complete {
			rows.extend(oldest.take().map(finish));
		}
		send(open, &mut sent, rows.clone(), is_complete, &events);
		if is_complete {
			return;
		}
		more.notified().await;
	}
}
