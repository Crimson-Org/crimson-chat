//! Who can join and find a chat or space, what they may read and do there, as its admins set it, and asking to join one
//! that takes requests

use std::collections::HashMap;

use matrix_sdk::{
	Client, Room,
	ruma::{
		OwnedRoomAliasId, OwnedRoomId, OwnedServerName, RoomAliasId, RoomOrAliasId,
		api::client::room::Visibility,
		events::{
			StateEventType,
			room::{
				history_visibility::HistoryVisibility,
				join_rules::{AllowRule, JoinRule, Restricted},
				power_levels::RoomPowerLevels,
			},
		},
		room::RestrictedSummary,
	},
};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

use crate::{
	events::EventSink,
	levels::{self, Right, Role},
	room_names::name_room,
	rooms::send_membership_failure,
	share,
	spaces::find_spaces,
	texts::{gettext, gettext_f},
	upgrade,
};

/// Who gets into a chat without an invite, as the app offers it
#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Entry {
	Invited,
	Asking,
	Space,
	Anyone,
}

/// Which messages from before they joined people can read
#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum History {
	/// Everyone reads all of it, without joining too
	Open,
	All,
	SinceInvite,
	SinceJoin,
}

/// The choices that a chat can have. What it is set to always shows, also when the chat could not be set to it now
fn list_choices<const COUNT: usize, T: PartialEq + Copy>(set: T, choices: [(T, bool); COUNT]) -> Vec<T> {
	choices.into_iter().filter(|(choice, is_possible)| *is_possible || *choice == set).map(|(choice, _)| choice).collect()
}

fn read_entry(rule: Option<JoinRule>) -> Entry {
	match rule {
		Some(JoinRule::Public) => Entry::Anyone,
		Some(JoinRule::Knock) => Entry::Asking,
		Some(JoinRule::Restricted(_) | JoinRule::KnockRestricted(_)) => Entry::Space,
		_ => Entry::Invited,
	}
}

/// Whether a link to the chat is of use to people without an invite
pub fn takes_links(room: &Room) -> bool {
	read_entry(room.join_rule()) != Entry::Invited
}

/// The spaces whose members the chat lets in, as far as this device knows them
fn list_entry_spaces(room: &Room, rule: Restricted) -> Vec<Room> {
	RestrictedSummary::from(rule).allowed_room_ids.iter().filter_map(|space| room.client().get_room(space)).collect()
}

fn name_spaces(spaces: &[Room]) -> String {
	spaces.iter().map(name_room).collect::<Vec<_>>().join(", ")
}

/// Who can join with a link to the chat, when that is not everyone who gets the link
pub fn explain_link(room: &Room) -> Option<String> {
	let Some(JoinRule::Restricted(rule)) = room.join_rule() else { return None };
	let spaces = name_spaces(&list_entry_spaces(room, rule));

	Some(match spaces.is_empty() {
		true => gettext("Link copied.\nOnly people in its space can join with it."),
		false => gettext_f("Link copied.\nOnly people in {space} can join with it.", &[("space", &spaces)]),
	})
}

fn write_rule(entry: Entry, spaces: Vec<OwnedRoomId>) -> JoinRule {
	match entry {
		Entry::Invited => JoinRule::Invite,
		Entry::Asking => JoinRule::Knock,
		Entry::Anyone => JoinRule::Public,
		Entry::Space => {
			JoinRule::Restricted(Restricted::new(spaces.into_iter().map(AllowRule::room_membership).collect()))
		}
	}
}

fn read_history(visibility: &HistoryVisibility) -> History {
	match visibility {
		HistoryVisibility::WorldReadable => History::Open,
		HistoryVisibility::Invited => History::SinceInvite,
		HistoryVisibility::Joined => History::SinceJoin,
		_ => History::All,
	}
}

fn write_history(history: History) -> HistoryVisibility {
	match history {
		History::Open => HistoryVisibility::WorldReadable,
		History::All => HistoryVisibility::Shared,
		History::SinceInvite => HistoryVisibility::Invited,
		History::SinceJoin => HistoryVisibility::Joined,
	}
}

/// The least role that has each right, by the name of the right
fn list_holders(levels: &RoomPowerLevels, is_space: bool) -> HashMap<Right, i64> {
	Right::list(is_space).iter().map(|right| (*right, right.holder(levels) as i64)).collect()
}

async fn describe_access(room: &Room) -> Value {
	let levels = room.power_levels().await.ok();
	let own = room.own_user_id();
	let can = |right: &dyn Fn(&RoomPowerLevels) -> bool| levels.as_ref().is_some_and(right);
	let can_change = |kind: StateEventType| can(&|levels| levels.user_can_send_state(own, kind.clone()));
	let entry = read_entry(room.join_rule());
	let rules = room.clone_info().room_version_rules_or_default().authorization;
	let holders = find_spaces(room).await;
	let spaces = match room.join_rule() {
		Some(JoinRule::Restricted(rule) | JoinRule::KnockRestricted(rule)) => list_entry_spaces(room, rule),
		_ => holders.clone(),
	};
	// An old chat cannot take requests or let a space in
	let entries = list_choices(entry, [
		(Entry::Invited, true),
		(Entry::Asking, rules.knocking),
		(Entry::Space, rules.restricted_join_rule && !holders.is_empty()),
		(Entry::Anyone, true),
	]);
	let address = room.canonical_alias();
	let is_encrypted = room.encryption_state().is_encrypted();
	let history = read_history(&room.history_visibility_or_default());
	// Nobody outside an encrypted chat has the keys to read it
	let histories = list_choices(history, [
		(History::Open, entry == Entry::Anyone && !is_encrypted),
		(History::All, true),
		(History::SinceInvite, true),
		(History::SinceJoin, true),
	]);

	json!({
		"event": "access",
		"room": room.room_id().as_str(),
		"entry": entry,
		"entries": entries,
		"space": name_spaces(&spaces),
		"history": history,
		"histories": histories,
		"address": address.as_ref().map(|address| address.alias()).unwrap_or_default(),
		"server": address.as_ref().map_or(own.server_name(), |address| address.server_name()).as_str(),
		"rights": levels.as_ref().map(|levels| list_holders(levels, room.is_space())).unwrap_or_default(),
		"is-encrypted": is_encrypted,
		"can-change-entry": can_change(StateEventType::RoomJoinRules),
		"can-change-history": !room.is_space() && can_change(StateEventType::RoomHistoryVisibility),
		"can-change-address": can_change(StateEventType::RoomCanonicalAlias),
		"can-change-rights": can_change(StateEventType::RoomPowerLevels),
		"can-change-chats": room.is_space() && can_change(StateEventType::SpaceChild),
		"can-encrypt": can_change(StateEventType::RoomEncryption),
		"can-upgrade": can_change(StateEventType::RoomTombstone) && upgrade::is_outdated(room).await,
		"is-upgrading": upgrade::is_under_way(room),
	})
}

/// Whether the server's public search lists the chat, which nothing tells about when it changes
async fn send_listing(room: &Room, events: &EventSink) {
	match room.privacy_settings().get_room_visibility().await {
		Ok(visibility) => events.send(json!({"event": "listing", "room": room.room_id().as_str(),
			"is-listed": visibility == Visibility::Public})),
		Err(error) => events.log(&format!("whether a chat is in the public search is not known: {error}")),
	}
}

/// Sends how the chat is set again on each change of it
pub async fn follow_access(room: Room, events: EventSink) {
	let mut changes = room.subscribe_info();
	let mut upgrades = upgrade::Changes::new();
	let mut sent = describe_access(&room).await;
	events.send(sent.clone());
	send_listing(&room, &events).await;
	loop {
		tokio::select! {
			change = changes.next() => if change.is_none() { return },
			() = upgrades.wait() => {}
		}
		let access = describe_access(&room).await;
		if sent != access {
			events.send(access.clone());
			sent = access;
		}
	}
}

/// The page already shows what the user chose, so after a failure it hears what still counts
pub async fn report(room: &Room, result: Result<(), String>, events: &EventSink) {
	if let Err(error) = result {
		let message = events.explain(gettext("The change was not saved."), error);
		refuse(room, message, events).await;
	}
}

async fn refuse(room: &Room, message: String, events: &EventSink) {
	let mut access = describe_access(room).await;
	access["is-refused"] = json!(true);
	events.notice(message);
	events.send(access);
}

pub async fn set_entry(room: Room, entry: Entry, events: EventSink) {
	let spaces = find_spaces(&room).await.iter().map(|space| space.room_id().to_owned()).collect();
	let result = room.privacy_settings().update_join_rule(write_rule(entry, spaces)).await;
	report(&room, result.map_err(|error| error.to_string()), &events).await;
}

pub async fn let_in_by_link(room: Room, events: EventSink) {
	match room.privacy_settings().update_join_rule(JoinRule::Public).await {
		Ok(()) => share::copy_open_link(&room, &events).await,
		Err(error) => report(&room, Err(error.to_string()), &events).await,
	}
}

pub async fn set_history(room: Room, history: History, events: EventSink) {
	let result = room.privacy_settings().update_room_history_visibility(write_history(history)).await;
	if result.is_ok() {
		events.notice(gettext("Applies to new messages only"));
	}
	report(&room, result.map_err(|error| error.to_string()), &events).await;
}

/// Gives the right to everyone from this role up
pub async fn set_right(room: Room, right: Right, role: Role, events: EventSink) {
	let result = levels::change(&room, |levels| right.give(levels, role)).await;
	report(&room, result.map_err(|error| error.to_string()), &events).await;
}

pub async fn encrypt(room: Room, events: EventSink) {
	let result = room.enable_encryption().await;
	report(&room, result.map_err(|error| error.to_string()), &events).await;
}

pub async fn set_listed(room: Room, is_listed: bool, events: EventSink) {
	let visibility = if is_listed { Visibility::Public } else { Visibility::Private };
	let result = room.privacy_settings().update_room_visibility(visibility).await;
	report(&room, result.map_err(|error| error.to_string()), &events).await;
	send_listing(&room, &events).await;
}

/// The address of this name on the user's server, as people type it into a search
fn parse_address(room: &Room, name: &str) -> Option<OwnedRoomAliasId> {
	let is_plain = |letter: char| letter.is_alphanumeric() || "-_.".contains(letter);
	let name = name.trim().trim_start_matches('#').to_lowercase();
	let is_usable = !name.is_empty() && name.chars().all(is_plain);

	is_usable.then(|| RoomAliasId::parse(format!("#{name}:{}", room.own_user_id().server_name())).ok()).flatten()
}

/// Whether the address now leads to the chat, which it does not when another chat has it
async fn claim_address(room: &Room, address: &RoomAliasId) -> matrix_sdk::Result<bool> {
	if room.privacy_settings().publish_room_alias_in_room_directory(address).await? {
		return Ok(true);
	}
	Ok(room.client().resolve_room_alias(address).await?.room_id == room.room_id())
}

/// The new address takes the place of the old one, and an empty name takes it away
pub async fn set_address(room: Room, name: String, events: EventSink) {
	let old = room.canonical_alias();
	let new = parse_address(&room, &name);
	let refusal = match &new {
		None if !name.trim().is_empty() => Some(gettext("Use only letters, digits and hyphens.")),
		None => None,
		Some(new) => match claim_address(&room, new).await {
			Ok(true) => None,
			Ok(false) => Some(gettext("Another room has this address.")),
			Err(error) => return report(&room, Err(error.to_string()), &events).await,
		},
	};
	if let Some(message) = refusal {
		return refuse(&room, message, &events).await;
	}
	if new == old {
		return;
	}
	let settings = room.privacy_settings();
	let result = settings.update_canonical_alias(new, room.alt_aliases()).await;
	// Another server keeps its own addresses, which this one cannot take away
	let old = old.filter(|old| result.is_ok() && old.server_name() == room.own_user_id().server_name());
	if let Some(old) = old {
		if let Err(error) = settings.remove_room_alias_from_room_directory(&old).await {
			events.log(&format!("the old address of a chat still leads to it: {error}"));
		}
	}
	report(&room, result.map_err(|error| error.to_string()), &events).await;
}

/// The chat list shows the request until someone answers it
pub async fn ask_to_join(client: Client, room: String, via: Vec<OwnedServerName>, events: EventSink) {
	let Ok(id) = RoomOrAliasId::parse(&room) else {
		return send_membership_failure(&events, &room, &gettext("This chat is not available."));
	};
	if let Err(error) = client.knock(id, None, via).await {
		let message = events.explain(gettext("The request was not sent."), error);
		send_membership_failure(&events, &room, &message);
	}
}
