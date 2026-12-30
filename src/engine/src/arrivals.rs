//! Who came or went last in a chat where nobody has written since. The library only takes the user's own join for the
//! latest event, whoever came after it

use matrix_sdk::{
	Room,
	deserialized_responses::TimelineEvent,
	event_cache::EventCacheError,
	latest_events::LatestEventValue,
	ruma::{MilliSecondsSinceUnixEpoch, OwnedEventId},
};
use matrix_sdk_ui::timeline::TimelineItemContent;

use crate::timeline::{ChangeKind, describe_change};

fn is_of_member(event: &TimelineEvent) -> bool {
	event.raw().get_field::<String>("type").is_ok_and(|kind| kind.is_some_and(|kind| kind == "m.room.member"))
}

/// The arrival that the library takes for the latest event, or None once somebody wrote after it
pub fn find_listed(room: &Room) -> Option<OwnedEventId> {
	match room.latest_event() {
		LatestEventValue::Remote(event) if is_of_member(&event) => event.event_id().map(ToOwned::to_owned),
		_ => None,
	}
}

/// The line of who came or went last after that one, and when
pub async fn find_newer(room: &Room) -> Result<Option<(String, MilliSecondsSinceUnixEpoch)>, EventCacheError> {
	let client = room.client();
	let (Some(listed), Some(cache)) = (find_listed(room), client.event_cache()) else { return Ok(None) };
	let (cache, _handles) = cache.room(room.room_id()).await?;
	let mut newer = Vec::new();

	cache.rfind_map_event_in_memory_by(|event| {
		if event.event_id() == Some(&listed) {
			return Some(());
		}
		if is_of_member(event) {
			newer.push(event.clone());
		}
		None
	}).await?;
	for event in newer {
		let Some(time) = event.timestamp() else { continue };
		let content = TimelineItemContent::from_event(room, event).await;
		let Some(change) = content.as_ref().and_then(describe_change) else { continue };
		// A member event may also be a new name or picture
		if let (ChangeKind::Members, Some(who)) = (change.kind, &change.who) {
			return Ok(Some((change.tell(&who.name, who.id == room.own_user_id()), time)));
		}
	}
	Ok(None)
}
