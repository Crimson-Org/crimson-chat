//! What the user just read. The server confirms it a moment later, and until then the library still counts it as new

use std::{
	collections::HashMap,
	sync::{LazyLock, Mutex, MutexGuard, PoisonError, atomic::{AtomicU64, Ordering}},
};

use matrix_sdk::{Room, ruma::{MilliSecondsSinceUnixEpoch, OwnedEventId, OwnedRoomId}};

/// What waits for the user in a chat
#[derive(Clone, Copy, Default, PartialEq)]
pub struct Unread {
	/// The messages of others, and how many of them mention the user
	pub messages: u64,
	pub mentions: u64,
	/// The user marked the chat as unread, to come back to it
	pub is_marked: bool,
}

struct JustRead {
	number: u64,
	/// What the library counted from then, which changes with the answer of the server
	start: Option<OwnedEventId>,
	/// When the newest message came
	newest: Option<MilliSecondsSinceUnixEpoch>,
	unread: Unread,
}

fn chats() -> MutexGuard<'static, HashMap<OwnedRoomId, JustRead>> {
	static CHATS: LazyLock<Mutex<HashMap<OwnedRoomId, JustRead>>> = LazyLock::new(Default::default);
	CHATS.lock().unwrap_or_else(PoisonError::into_inner)
}

/// What the library counts, and from which event on
fn count_all(room: &Room) -> (Option<OwnedEventId>, Unread) {
	let counted = room.read_receipts();
	let unread = Unread {
		messages: counted.num_unread,
		mentions: counted.num_mentions,
		is_marked: room.is_marked_unread(),
	};

	(counted.latest_active.map(|receipt| receipt.event_id), unread)
}

pub fn count_unread(room: &Room) -> Unread {
	let (start, unread) = count_all(room);
	let mut chats = chats();
	let Some(read) = chats.get(room.room_id()) else { return unread };
	let has_newer = read.newest != room.latest_event_timestamp();

	if unread == Unread::default() || (has_newer && read.start != start) {
		chats.remove(room.room_id());
		return unread;
	}
	// The library may still find older messages to count
	if !has_newer {
		return Unread::default();
	}
	Unread {
		messages: unread.messages.saturating_sub(read.unread.messages),
		mentions: unread.mentions.saturating_sub(read.unread.mentions),
		is_marked: unread.is_marked && !read.unread.is_marked,
	}
}

/// The user has read all that the chat holds. Returns the number of this time
pub fn add(room: &Room) -> u64 {
	static LAST: AtomicU64 = AtomicU64::new(0);
	let number = LAST.fetch_add(1, Ordering::Relaxed) + 1;
	let (start, unread) = count_all(room);

	if unread == Unread::default() {
		forget(room);
	} else {
		chats().insert(room.room_id().to_owned(), JustRead { number, start, newest: room.latest_event_timestamp(), unread });
	}
	number
}

/// Whether the server has yet to confirm this time, and the user has not read the chat again since
pub fn is_waiting(room: &Room, number: u64) -> bool {
	chats().get(room.room_id()).is_some_and(|read| read.number == number)
}

pub fn forget(room: &Room) {
	chats().remove(room.room_id());
}

/// Nothing stays of the account before
pub fn clear() {
	chats().clear();
}
