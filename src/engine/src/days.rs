//! Finds where a day begins in a chat, also far back in what is not loaded

use matrix_sdk::{
	HttpError, Room,
	deserialized_responses::TimelineEvent,
	room::MessagesOptions,
	ruma::{
		MilliSecondsSinceUnixEpoch, OwnedEventId,
		api::{Direction, client::room::get_event_by_timestamp::v1::Request, error::ErrorKind},
		events::{
			AnyMessageLikeEventContent, AnySyncTimelineEvent,
			room::{encrypted, message::Relation},
		},
		uint,
	},
};
use matrix_sdk_common::serde_helpers::extract_thread_root;

use crate::timeline::MESSAGE_TYPES;

/// Whether the event is from this time on and has a row in the chat, unlike a reply in a thread, an edit and a deleted
/// message
fn is_message_from(event: &TimelineEvent, time: MilliSecondsSinceUnixEpoch) -> bool {
	let Ok(AnySyncTimelineEvent::MessageLike(message)) = event.raw().deserialize() else { return false };
	let is_edit = match message.original_content() {
		None => return false,
		Some(AnyMessageLikeEventContent::RoomMessage(content)) => matches!(content.relates_to, Some(Relation::Replacement(_))),
		Some(AnyMessageLikeEventContent::RoomEncrypted(content)) => {
			matches!(content.relates_to, Some(encrypted::Relation::Replacement(_)))
		}
		Some(_) => false,
	};

	!is_edit && message.origin_server_ts() >= time && MESSAGE_TYPES.contains(&message.event_type().to_string().as_str())
		&& extract_thread_root(event.raw()).is_none()
}

/// The first event from the time on, which can be anything that ever happened in the chat
async fn find_event_from(room: &Room, time: MilliSecondsSinceUnixEpoch) -> Result<Option<OwnedEventId>, HttpError> {
	let request = Request::new(room.room_id().to_owned(), time, Direction::Forward);

	match room.client().send(request).await {
		Ok(nearest) => Ok(Some(nearest.event_id)),
		Err(error) if matches!(error.client_api_error_kind(), Some(ErrorKind::NotFound)) => Ok(None),
		Err(error) => Err(error),
	}
}

/// The first message from the time on, or None when all are older
pub async fn find_message_from(room: &Room, time: MilliSecondsSinceUnixEpoch) -> matrix_sdk::Result<Option<OwnedEventId>> {
	const PAGE: u32 = 50;
	let Some(first) = find_event_from(room, time).await? else { return Ok(None) };
	let mut from = match room.event_with_context(&first, false, uint!(0), None).await {
		Ok(place) if place.event.as_ref().is_some_and(|event| is_message_from(event, time)) => return Ok(Some(first)),
		Ok(place) if place.next_batch_token.is_none() => return Ok(None),
		Ok(place) => place.next_batch_token,
		// The server also names what happened before the user could read the chat. Without a place to start from, it
		// starts with the first event that they can read
		Err(error) if matches!(error.client_api_error_kind(), Some(ErrorKind::Forbidden { .. })) => None,
		Err(error) => return Err(error),
	};

	loop {
		let mut options = MessagesOptions::forward().from(from.as_deref());
		options.limit = PAGE.into();
		options.filter.types = Some(MESSAGE_TYPES.map(str::to_owned).to_vec());
		let page = room.messages(options).await?;
		if let Some(message) = page.chunk.iter().find(|event| is_message_from(event, time)) {
			return Ok(message.event_id().map(ToOwned::to_owned));
		}
		if page.end.is_none() || page.end == from {
			return Ok(None);
		}
		from = page.end;
	}
}
