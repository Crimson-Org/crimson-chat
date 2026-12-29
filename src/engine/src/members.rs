//! The people of a chat for its info page, the people the user may invite to it, and the invites themselves

use std::{collections::{HashMap, HashSet}, sync::Arc, time::Duration};

use futures_util::pin_mut;
use matrix_sdk::{
	Client, Room, RoomMemberships, RoomState,
	room::RoomMember,
	sync::{RoomUpdate, State},
	ruma::{
		OwnedMxcUri, OwnedUserId, UserId,
		events::{StateEventType, room::{member::MembershipState, power_levels::RoomPowerLevels}},
	},
};
use matrix_sdk_ui::timeline::Timeline;
use serde_json::{Value, json};
use tokio::{sync::{Notify, broadcast::error::RecvError, watch}, time::{Instant, sleep}};

use crate::{
	directory::{describe_person, find_people},
	events::EventSink,
	levels::Role,
	patience::{Patience, explain_silence, is_final},
	room_names::describe_name,
	rooms::find_avatar,
	texts::gettext,
	timeline::describe_change,
};

/// How the members stand together in a list, in this order, as the app numbers them too. Those who ask to join come
/// first, for a user who may let them in, and those banned last, for a user who may let them back in
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
enum Group {
	Asking,
	Admins,
	Moderators,
	Others,
	Invited,
	Banned,
}

impl Group {
	fn of(member: &RoomMember) -> Self {
		match member.membership() {
			MembershipState::Knock => Self::Asking,
			MembershipState::Invite => Self::Invited,
			MembershipState::Join => match Role::of(member.power_level()) {
				Role::Admin => Self::Admins,
				Role::Moderator => Self::Moderators,
				Role::Member => Self::Others,
			},
			_ => Self::Banned,
		}
	}
}

fn describe_member(member: &RoomMember) -> Value {
	let mut person = describe_person(member.user_id(), member.display_name(), member.avatar_url());
	person["group"] = json!(Group::of(member) as i64);
	person
}

/// Which of the people of a chat to list: those whose name or ID holds the text, and at most this many
#[derive(Default)]
pub struct MemberQuery {
	text: String,
	shown: usize,
}

impl MemberQuery {
	const PAGE: usize = 50;

	pub fn new(text: String) -> Self {
		Self { text, shown: Self::PAGE }
	}

	pub fn show_more(&mut self) {
		self.shown += Self::PAGE;
	}
}

/// Has the library load everyone in the chat, again after each gap in what the server sent, such as while the computer
/// slept. Ends once the server refuses for good
async fn load_everyone(room: &Room, loaded: &Notify, events: &EventSink) {
	let mut changes = room.subscribe_info();
	let mut patience = Patience::new();
	loop {
		if let Err(error) = room.sync_members().await {
			events.log(&format!("the members of a chat did not load: {error}"));
			if is_final(&error) {
				return loaded.notify_one();
			}
			patience.wait().await;
			continue;
		}
		patience = Patience::new();
		loaded.notify_one();
		while room.are_members_synced() {
			if changes.next().await.is_none() {
				return;
			}
		}
	}
}

/// Lists the members the query asks for, again on each change of the query or of the chat, such as someone joining or
/// the user's rights arriving for a chat just made, and sends the list only when it changed. While the server takes long
/// to name everyone, or is not there, the list holds those who are known already
pub async fn follow_members(list: i64, room: Room, query: watch::Receiver<MemberQuery>, events: EventSink) {
	let loaded = Notify::new();
	tokio::join!(load_everyone(&room, &loaded, &events), list_members(list, &room, &loaded, query, &events));
}

async fn list_members(list: i64, room: &Room, loaded: &Notify, mut query: watch::Receiver<MemberQuery>, events: &EventSink) {
	/// Reading thousands of members takes long, and in a busy chat the server tells of one after the other
	const LEAST_GAP: Duration = Duration::from_secs(2);
	const LONGEST_WAIT: Duration = Duration::from_millis(500);
	let mut changes = room.subscribe_to_updates();
	let read = sleep(LONGEST_WAIT);
	let mut is_due = true;
	let mut last_read = Instant::now();
	let mut people = None;
	let mut sent = None;
	pin_mut!(read);
	loop {
		tokio::select! {
			change = changes.recv() => {
				let has_changed = match change {
					Ok(change) => changes_people(&change),
					Err(RecvError::Lagged(_)) => true,
					Err(RecvError::Closed) => return,
				};
				if has_changed && !is_due {
					read.as_mut().reset(last_read + LEAST_GAP);
					is_due = true;
				}
			}
			asked = query.changed() => if asked.is_err() {
				return;
			},
			() = loaded.notified() => {
				read.as_mut().reset(Instant::now());
				is_due = true;
			}
			() = &mut read, if is_due => {
				is_due = false;
				last_read = Instant::now();
				match People::read(room).await {
					Ok(read) => people = Some(read),
					Err(error) => events.log(&format!("the known members of a chat were not read: {error}")),
				}
			}
		}
		let listed = people.as_ref().map(|people| people.describe(list, room, &query.borrow_and_update()));
		if let Some(listed) = listed.filter(|listed| sent.as_ref() != Some(listed)) {
			events.send(listed.clone());
			sent = Some(listed);
		}
	}
}

/// Whether the update of the chat holds a change of its members or of what they may do, since a chat with thousands of
/// members takes long to list, and most updates are messages
fn changes_people(update: &RoomUpdate) -> bool {
	let RoomUpdate::Joined { updates, .. } = update else { return true };
	let is_wanted = |kind: Option<String>| matches!(kind.as_deref(), Some("m.room.member" | "m.room.power_levels"));
	let states = match &updates.state {
		State::Before(states) | State::After(states) => states,
	};

	states.iter().any(|event| is_wanted(event.get_field("type").ok().flatten()))
		|| updates.timeline.events.iter().any(|event| is_wanted(event.raw().get_field("type").ok().flatten()))
}

/// Everyone in a chat and what the user may do there
struct People {
	members: Vec<RoomMember>,
	levels: Option<RoomPowerLevels>,
}

impl People {
	/// Group by group, each by name
	async fn read(room: &Room) -> matrix_sdk::Result<Self> {
		let own = room.own_user_id();
		let levels = room.power_levels().await.ok();
		let mut shown = RoomMemberships::JOIN | RoomMemberships::INVITE;
		if levels.as_ref().is_some_and(|levels| levels.user_can_ban(own)) {
			shown |= RoomMemberships::BAN;
		}
		if levels.as_ref().is_some_and(|levels| levels.user_can_invite(own)) {
			shown |= RoomMemberships::KNOCK;
		}
		let mut members = room.members_no_sync(shown).await?;
		members.sort_by_cached_key(|member| (Group::of(member), member.name().to_lowercase()));
		Ok(Self { members, levels })
	}

	fn describe(&self, list: i64, room: &Room, query: &MemberQuery) -> Value {
		let own = room.own_user_id();
		let lower = query.text.to_lowercase();
		let mut found = self.members.iter()
			.filter(|member| member.name().to_lowercase().contains(&lower) || member.user_id().as_str().contains(&lower));
		let described: Vec<Value> = found.by_ref().take(query.shown).map(describe_member).collect();
		let can = |right: &dyn Fn(&RoomPowerLevels) -> bool| self.levels.as_ref().is_some_and(right);

		json!({
			"event": "members",
			"list": list,
			"room": room.room_id().as_str(),
			"text": query.text,
			"members": described,
			"has-more": found.next().is_some(),
			"can-invite": can(&|levels| levels.user_can_invite(own)),
			"can-edit": can(&|levels| levels.user_can_send_state(own, StateEventType::RoomName)),
		})
	}
}

/// The people the user has direct chats with, as the people they know, named as their chats are. Someone with several
/// chats comes once
async fn known_people(client: &Client) -> Vec<(OwnedUserId, String, Option<OwnedMxcUri>)> {
	let mut people = Vec::new();
	for room in client.rooms().into_iter().filter(|room| room.state() == RoomState::Joined) {
		if !room.is_direct().await.unwrap_or(false) {
			continue;
		}
		let name = room.cached_display_name().map(describe_name);
		for target in room.direct_targets() {
			if let Ok(id) = OwnedUserId::try_from(&target) {
				let name = name.clone().unwrap_or_else(|| id.localpart().to_owned());
				people.push((id, name, find_avatar(&room, true).await));
			}
		}
	}
	let mut seen = HashSet::new();
	people.retain(|(id, ..)| seen.insert(id.clone()));
	people.sort_by_cached_key(|(_, name, _)| name.to_lowercase());
	people
}

/// The people the user knows whose name or ID holds the text, then everyone else the server finds, leaving out
/// those already in the chat. Waits a moment for more typing first, since the worker aborts this search when the
/// text changes again
pub async fn find_invitees(client: Client, room: Room, text: String, events: EventSink) {
	const TYPING_PAUSE: Duration = Duration::from_millis(300);

	let text = text.trim().to_owned();
	if !text.is_empty() {
		tokio::time::sleep(TYPING_PAUSE).await;
	}
	let members: HashSet<OwnedUserId> = room
		.members_no_sync(RoomMemberships::JOIN | RoomMemberships::INVITE)
		.await
		.unwrap_or_default()
		.iter()
		.map(|member| member.user_id().to_owned())
		.collect();
	let own = client.user_id().map(UserId::to_owned);
	let is_wanted = |id: &UserId| !members.contains(id) && own.as_deref() != Some(id);
	let lower = text.to_lowercase();
	let known: Vec<Value> = known_people(&client)
		.await
		.into_iter()
		.filter(|(id, name, _)| is_wanted(id) && (name.to_lowercase().contains(&lower) || id.as_str().contains(&lower)))
		.map(|(id, name, avatar)| describe_person(&id, Some(&name), avatar.as_deref()))
		.collect();
	let mut people = known.clone();
	if !text.is_empty() {
		let is_new = |id: &UserId| is_wanted(id) && !known.iter().any(|person| person["id"] == id.as_str());
		let found = find_people(&client, &text, is_new, &events).await;
		people.extend(found.into_iter().filter(|person| {
			person["id"].as_str().and_then(|id| UserId::parse(id).ok()).is_some_and(|id| is_new(&id))
		}));
	}
	events.send(json!({"event": "invitees", "room": room.room_id().as_str(), "text": text, "people": people}));
}

/// The people who wrote the loaded messages, each with how many items came after their last one
async fn rank_speakers(timeline: Option<&Timeline>) -> HashMap<OwnedUserId, usize> {
	let mut ranks = HashMap::new();
	let Some(timeline) = timeline else { return ranks };

	for (rank, item) in timeline.items().await.iter().rev().enumerate() {
		if let Some(event) = item.as_event().filter(|event| describe_change(event.content()).is_none()) {
			ranks.entry(event.sender().to_owned()).or_insert(rank);
		}
	}
	ranks
}

/// The people in the chat, and everyone in it at once, whose name or address has a word that starts as the text. Those
/// who spoke last in the loaded messages come first, then those whose name itself starts so
async fn describe_mentionable(room: &Room, speakers: &HashMap<OwnedUserId, usize>, lower: &str, events: &EventSink)
	-> Vec<Value> {
	const SHOWN: usize = 6;
	const EVERYONE: &str = "room";

	let members = room.members_no_sync(RoomMemberships::JOIN).await.unwrap_or_else(|error| {
		events.log(&format!("the people to mention could not be read: {error}"));
		Vec::new()
	});
	let mut found: Vec<_> = members
		.iter()
		.filter(|member| member.user_id() != room.own_user_id())
		.filter_map(|member| {
			let name = member.name().to_lowercase();
			let is_match = name.split_whitespace().any(|word| word.starts_with(lower)) || name.starts_with(lower)
				|| member.user_id().localpart().starts_with(lower);
			let rank = speakers.get(member.user_id()).copied().unwrap_or(usize::MAX);
			is_match.then(|| (rank, !name.starts_with(lower), name, member))
		})
		.collect();
	found.sort_by(|first, second| (first.0, first.1, &first.2).cmp(&(second.0, second.1, &second.2)));
	let mut people: Vec<Value> = found
		.into_iter()
		.take(SHOWN)
		.map(|(_, _, _, member)| describe_person(member.user_id(), member.display_name(), member.avatar_url()))
		.collect();
	let may_call_everyone = room.power_levels().await
		.is_ok_and(|levels| levels.user_can_trigger_room_notification(room.own_user_id()));
	if may_call_everyone && members.len() > 2 && EVERYONE.starts_with(lower) {
		people.push(json!({"id": "@room", "name": EVERYONE, "preview": gettext("Everyone here"), "is-person": true}));
	}
	people
}

/// Those known here come at once, and again with everyone else when the server had not told of all members yet
pub async fn find_mentionable(room: Room, timeline: Option<Arc<Timeline>>, text: String, events: EventSink) {
	let speakers = rank_speakers(timeline.as_deref()).await;
	let lower = text.to_lowercase();
	let send = async || {
		let people = describe_mentionable(&room, &speakers, &lower, &events).await;
		events.send(json!({"event": "mentionable", "text": text, "people": people}));
	};
	let knows_all = room.are_members_synced();

	send().await;
	if knows_all {
		return;
	}
	match room.sync_members().await {
		Ok(()) => send().await,
		Err(error) => events.log(&format!("the people to mention did not load: {error}")),
	}
}

/// Answers with an "invite-answered" event, and the member list shows the invited person once the server has it
pub async fn invite(room: Room, person: String, events: EventSink) {
	let failure = gettext("The invite could not be sent.");
	let reason = match UserId::parse(&person) {
		Ok(id) => match explain_silence(&room.client(), &id, &failure).await {
			Some(message) => Some(message),
			None => room.invite_user_by_id(&id).await.err().map(|error| events.explain(failure, error)),
		},
		Err(error) => Some(events.plain(failure, error)),
	};
	let room_id = room.room_id().as_str();
	events.send(json!({"event": "invite-answered", "room": room_id, "person": person, "failed": reason.is_some()}));
	if let Some(reason) = reason {
		events.notice(reason);
	}
}
