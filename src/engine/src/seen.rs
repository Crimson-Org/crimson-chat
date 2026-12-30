//! Who has read which message of the open chat, for the pictures of them under it

use std::{cmp::Reverse, collections::HashMap, sync::Arc};

use futures_util::pin_mut;
use matrix_sdk::{
	Room,
	ruma::{OwnedUserId, UserId},
};
use matrix_sdk_ui::{
	eyeball_im::Vector,
	timeline::{EventTimelineItem, TimelineItem},
};
use serde_json::{Value, json};
use tokio::sync::watch;

use crate::{
	events::EventSink,
	timeline::{describe_event_change, describe_member_of, describe_time},
};

#[derive(Clone, Default, PartialEq)]
struct SeenRow {
	id: String,
	/// The first of those who read up to this row, who read it last first, and how many they are
	readers: Vec<OwnedUserId>,
	count: usize,
}

#[derive(Clone, Default, PartialEq)]
pub struct Seen {
	rows: Vec<SeenRow>,
	/// The newest message, which people read next
	newest: Option<String>,
}

fn is_bubble(event: &EventTimelineItem) -> bool {
	describe_event_change(event).is_none() && event.content().as_unable_to_decrypt().is_none()
}

/// Finds the newest of these rows, oldest first, that each person has read. What has no bubble, such as a deleted
/// message, counts for the message above it, and nobody shows as a reader of what they wrote
pub fn find_seen(items: &Vector<Arc<TimelineItem>>, rows: &[(&str, &Arc<TimelineItem>)], own_user: &UserId) -> Seen {
	const MOST_NAMED: usize = 3;
	let has_bubble = |(_, item): &&(&str, &Arc<TimelineItem>)| item.as_event().is_some_and(is_bubble);
	let mut above = rows.iter().rev().filter(has_bubble).peekable();
	let mut readers: Vec<(&OwnedUserId, i64)> = Vec::new();
	let mut seen = Seen { rows: Vec::new(), newest: above.peek().map(|(id, _)| (*id).to_owned()) };

	for item in items.iter().rev() {
		let Some((id, next)) = above.peek() else { break };
		let Some(event) = item.as_event() else { continue };
		let receipts = event.read_receipts().iter().filter(|(user, _)| *user != own_user);
		readers.extend(receipts.map(|(user, receipt)| (user, receipt.ts.map(describe_time).unwrap_or_default())));
		if !Arc::ptr_eq(item, next) {
			continue;
		}
		readers.retain(|(user, _)| *user != event.sender());
		readers.sort_by(|(user, time), (other, later)| (Reverse(time), user).cmp(&(Reverse(later), other)));
		if !readers.is_empty() {
			seen.rows.push(SeenRow { id: (*id).to_owned(), count: readers.len(),
				readers: readers.drain(..).take(MOST_NAMED).map(|(user, _)| user.clone()).collect() });
		}
		above.next();
	}
	seen
}

/// Tells the app who has read which rows in a "seen-rows" event, each time that changes. A person is looked up anew only
/// when they read on, and once all members are here, since the server first names only those who wrote lately
pub async fn tell_seen(room: Room, mut seen: watch::Receiver<Option<Seen>>, open: i64, events: EventSink) {
	let mut told: HashMap<(String, OwnedUserId), Value> = HashMap::new();
	let mut lacks_members = !room.are_members_synced();
	let members = room.sync_members();

	pin_mut!(members);
	loop {
		tokio::select! {
			changed = seen.changed() => if changed.is_err() {
				return;
			},
			_ = &mut members, if lacks_members => {
				lacks_members = false;
				told.clear();
			}
		}
		let Some(now) = seen.borrow_and_update().clone() else { continue };
		let mut known = HashMap::new();
		let mut rows = Vec::new();
		for row in now.rows {
			let mut people = Vec::new();
			for reader in row.readers {
				let key = (row.id.clone(), reader);
				let person = match told.remove(&key) {
					Some(person) => person,
					None => describe_member_of(&room, &key.1).await,
				};
				people.push(person.clone());
				known.insert(key, person);
			}
			rows.push(json!({"id": row.id, "people": people, "count": i64::try_from(row.count).unwrap_or(i64::MAX)}));
		}
		told = known;
		events.send(json!({"event": "seen-rows", "open": open, "rows": rows, "newest": now.newest.unwrap_or_default()}));
	}
}
