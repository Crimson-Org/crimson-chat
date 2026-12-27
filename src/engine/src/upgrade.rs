//! Moving a chat to a new room of a newer version. The server makes the new room with only the user in it, so this device
//! puts it in the spaces of the old one and invites everyone, also after a lost connection or a restart

use std::{collections::{BTreeSet, HashMap}, sync::LazyLock, time::Duration};

use futures_util::{StreamExt, stream};
use matrix_sdk::{
	Client, Error, Room, RoomMemberships,
	config::RequestConfig,
	ruma::{
		OwnedRoomId, OwnedUserId, RoomVersionId, UserId,
		api::client::{room::upgrade_room::v3::Request, state::get_state_event_for_key},
		events::{StateEventType, room::join_rules::JoinRule},
	},
};
use tokio::{sync::watch, task::JoinSet};

use crate::{
	events::EventSink, kept::Kept, patience::{Patience, is_final, is_unreached}, saved, spaces::replace_in_spaces,
	room_names::name_room,
	texts::{gettext, ngettext_f},
};

/// The old rooms whose move this device has to finish
fn moves() -> &'static Kept<BTreeSet<OwnedRoomId>> {
	static MOVES: Kept<BTreeSet<OwnedRoomId>> = Kept::new(b"crimson.moves");
	&MOVES
}

/// The old rooms that the server was asked to upgrade, until it answers or stays silent for too long
fn asked() -> &'static watch::Sender<BTreeSet<OwnedRoomId>> {
	static ASKED: LazyLock<watch::Sender<BTreeSet<OwnedRoomId>>> = LazyLock::new(Default::default);
	&ASKED
}

/// The version that the server gives to new rooms, or None until it is known
fn newest() -> &'static watch::Sender<Option<RoomVersionId>> {
	static NEWEST: LazyLock<watch::Sender<Option<RoomVersionId>>> = LazyLock::new(Default::default);
	&NEWEST
}

/// Only the versions of the standard are numbers, and nobody knows which of the others is newer
fn is_newer(version: &RoomVersionId, than: &RoomVersionId) -> bool {
	let read_number = |version: &RoomVersionId| version.as_str().parse::<u32>().ok();

	matches!((read_number(version), read_number(than)), (Some(version), Some(than)) if version > than)
}

fn find_newer_version(room: &Room) -> Option<RoomVersionId> {
	let version = room.version()?;
	newest().borrow().clone().filter(|newest| is_newer(newest, &version))
}

/// Whether the server has a newer version for the chat, which did not move yet. The rooms of a space name it as the one
/// whose members they let in, and the account names the room of Saved Messages, so neither moves
pub async fn is_outdated(room: &Room) -> bool {
	find_newer_version(room).is_some() && room.successor_room().is_none() && !room.is_space() && !saved::is_saved(room).await
}

/// Whether the user asked for the new room and the server did not answer yet
pub fn is_under_way(room: &Room) -> bool {
	room.successor_room().is_none() && asked().borrow().contains(room.room_id())
}

/// Waits until the answer of one of the two questions above may be another
pub struct Changes {
	newest: watch::Receiver<Option<RoomVersionId>>,
	asked: watch::Receiver<BTreeSet<OwnedRoomId>>,
}

impl Changes {
	pub fn new() -> Self {
		Self { newest: newest().subscribe(), asked: asked().subscribe() }
	}

	pub async fn wait(&mut self) {
		tokio::select! {
			_ = self.newest.changed() => {}
			_ = self.asked.changed() => {}
		}
	}
}

/// Asks only once, since a server that is still busy with it would make another room
async fn ask_server(room: &Room, version: RoomVersionId) -> matrix_sdk::Result<()> {
	const LONGEST_WAIT: Duration = Duration::from_secs(180);
	let patient = RequestConfig::new().timeout(LONGEST_WAIT).disable_retry();
	let request = Request::new(room.room_id().to_owned(), version);

	room.client().send(request).with_request_config(patient).await?;
	Ok(())
}

/// Whether the old room leads to a new one on the server
async fn has_moved(old: &Room) -> matrix_sdk::Result<bool> {
	let request = get_state_event_for_key::v3::Request::new(old.room_id().to_owned(), StateEventType::RoomTombstone, String::new());

	match old.client().send(request).await.map_err(Error::from) {
		Ok(_) => Ok(true),
		Err(error) if is_final(&error) => Ok(false),
		Err(error) => Err(error),
	}
}

/// Without an answer, only the old room tells whether the server did it. A busy server may even do it after this gives
/// up, so finish still waits for the new room
async fn ask(room: &Room, version: RoomVersionId, events: &EventSink) -> matrix_sdk::Result<()> {
	moves().change(&room.client(), |moves| moves.insert(room.room_id().to_owned())).await?;
	let Err(error) = ask_server(room, version).await else { return Ok(()) };

	if is_final(&error) || is_unreached(&error) {
		forget(room, events).await;
		return Err(error);
	}
	events.log(&format!("the answer to an upgrade got lost: {error}"));
	if has_moved_since(room, events).await { Ok(()) } else { Err(error) }
}

/// The old room shows that it moved, and finish does the rest
pub async fn upgrade(room: Room, events: EventSink) {
	let Some(version) = find_newer_version(&room) else { return };
	if !is_outdated(&room).await || !asked().send_if_modified(|asked| asked.insert(room.room_id().to_owned())) {
		return;
	}
	if let Err(error) = ask(&room, version, &events).await {
		asked().send_if_modified(|asked| asked.remove(room.room_id()));
		events.notice_failure(gettext("The room could not be upgraded.\nCheck your connection and try again."), error);
	}
}

async fn has_moved_since(old: &Room, events: &EventSink) -> bool {
	const MOST_ANSWERS: usize = 6;
	const LONGEST_WAIT: Duration = Duration::from_secs(30);
	let mut patience = Patience::up_to(LONGEST_WAIT);
	let mut answers = 0;

	while answers < MOST_ANSWERS {
		patience.wait().await;
		match has_moved(old).await {
			Ok(true) => return true,
			Ok(false) => answers += 1,
			Err(error) => events.log(&format!("whether a room was upgraded is not known yet: {error}")),
		}
	}
	false
}

async fn forget(old: &Room, events: &EventSink) {
	if let Err(error) = moves().change(&old.client(), |moves| moves.remove(old.room_id())).await {
		events.log(&format!("a move is tried again at the next start: {error}"));
	}
}

/// The new room, once the server tells that the old one leads there
async fn find_new(old: &Room) -> Option<Room> {
	let mut changes = old.subscribe_info();

	loop {
		if let Some(next) = old.successor_room() {
			return Some(old.client().await_room_remote_echo(&next.room_id).await);
		}
		changes.next().await?;
	}
}

/// Everyone from the old room who never was in the new one. A room that anyone can join misses nobody
async fn find_missing(old: &Room, new: &Room) -> matrix_sdk::Result<Vec<OwnedUserId>> {
	let mut missing = Vec::new();

	if matches!(old.join_rule(), Some(JoinRule::Public)) {
		return Ok(missing);
	}
	// People join on their own too, so the server is asked each time
	new.mark_members_missing();
	new.sync_members().await?;
	for member in old.members(RoomMemberships::JOIN | RoomMemberships::INVITE).await? {
		if new.get_member_no_sync(member.user_id()).await?.is_none() {
			missing.push(member.user_id().to_owned());
		}
	}
	Ok(missing)
}

/// The library asks a server that is gone for a quarter of an hour, while a server that lets only a few invites through
/// at a time needs less than this for each
async fn invite(new: &Room, person: &UserId) -> matrix_sdk::Result<()> {
	const LONGEST_WAIT: Duration = Duration::from_secs(120);
	let answer = tokio::time::timeout(LONGEST_WAIT, new.invite_user_by_id(person)).await;

	answer.unwrap_or_else(|late| Err(Error::UnknownError(Box::new(late))))
}

/// Invites everyone who is missing, and gives how many still are after the last try
async fn invite_everyone(old: &Room, new: &Room, events: &EventSink) -> matrix_sdk::Result<usize> {
	const MOST_TRIES: usize = 3;
	const MOST_AT_ONCE: usize = 4;
	let mut patience = Patience::new();
	let mut tries: HashMap<OwnedUserId, usize> = HashMap::new();

	loop {
		let missing = find_missing(old, new).await?;
		let count = missing.len();
		let is_waiting = |person: &OwnedUserId| tries.get(person).is_none_or(|tries| *tries < MOST_TRIES);
		let waiting: Vec<OwnedUserId> = missing.into_iter().filter(is_waiting).collect();
		if waiting.is_empty() {
			return Ok(count);
		}
		let mut invites = stream::iter(waiting)
			.map(|person| async move { (invite(new, &person).await, person) })
			.buffer_unordered(MOST_AT_ONCE);
		while let Some((result, person)) = invites.next().await {
			let Err(error) = result else { continue };
			if is_unreached(&error) {
				return Err(error);
			}
			events.log(&format!("someone was not invited to the new room: {error}"));
			*tries.entry(person).or_default() += if is_final(&error) { MOST_TRIES } else { 1 };
		}
		patience.wait().await;
	}
}

async fn take_along(old: &Room, new: &Room, events: &EventSink) -> matrix_sdk::Result<usize> {
	replace_in_spaces(old, new, events).await?;
	invite_everyone(old, new, events).await
}

/// Another admin may have moved the chat before the server heard the user, and then takes everyone along
async fn finish(old: Room, events: EventSink) {
	let mut patience = Patience::new();
	let Some(new) = find_new(&old).await else { return };
	let is_own = new.creators().is_some_and(|creators| creators.iter().any(|creator| creator == new.own_user_id()));

	while is_own {
		match take_along(&old, &new, &events).await {
			Ok(0) => break,
			Ok(refused) => {
				let name = name_room(&new);
				events.notice(ngettext_f("{count} person could not be invited to the new room of {name}.",
					"{count} people could not be invited to the new room of {name}.", refused, &[("name", &name)]));
				break;
			}
			Err(error) => events.log(&format!("a move is not finished yet: {error}")),
		}
		patience.wait().await;
	}
	forget(&old, &events).await;
}

async fn finish_moves(client: &Client, events: &EventSink) {
	let mut waiting = moves().follow();
	// Each set holds one task, and ends it when the room is no longer waiting
	let mut finishing: HashMap<OwnedRoomId, JoinSet<()>> = HashMap::new();

	loop {
		let rooms = waiting.borrow_and_update().clone();
		finishing.retain(|id, _| rooms.contains(id));
		for room in rooms.iter().filter_map(|id| client.get_room(id)) {
			finishing.entry(room.room_id().to_owned())
				.or_insert_with(|| JoinSet::from_iter([finish(room, events.clone())]));
		}
		if waiting.changed().await.is_err() {
			return;
		}
	}
}

async fn learn_newest(client: &Client, events: &EventSink) {
	let mut patience = Patience::new();

	loop {
		match client.homeserver_capabilities().room_versions().await {
			Ok(versions) => {
				newest().send_replace(Some(versions.default));
				return;
			}
			Err(error) => events.log(&format!("the newest version of rooms is not known yet: {error}")),
		}
		patience.wait().await;
	}
}

pub async fn follow_upgrades(client: Client, events: EventSink) {
	newest().send_replace(None);
	asked().send_replace(BTreeSet::new());
	if let Err(error) = moves().load(&client).await {
		events.log(&format!("the moves to finish could not be read: {error}"));
	}
	tokio::join!(learn_newest(&client, &events), finish_moves(&client, &events));
}
