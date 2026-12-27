//! One person's page: who they are, what they may do in the chat they were opened from, and what the user may do
//! about them. Also the people the user blocked

use std::{cmp::Reverse, collections::HashMap, time::Duration};

use futures_util::{StreamExt, future::join_all, stream::{self, BoxStream}};
use matrix_sdk::{
	Client, Error, HttpError, Room, RoomState, room::RoomMember,
	ruma::{
		EventId, OwnedUserId, UserId,
		events::{ignored_user_list::{IgnoredUser, IgnoredUserListEventContent}, room::member::MembershipState},
	},
};
use serde::Deserialize;
use serde_json::{Value, json};
use tokio::{sync::{Notify, watch}, time::timeout};

use crate::{
	badges::is_left_behind,
	directory::describe_person,
	events::EventSink,
	levels::{self, Role},
	markup::preview_plain,
	patience::Patience,
	recovery::has_identity,
	rooms::{self, RoomFilter},
	sending::accept,
	texts::gettext,
};

/// What the person goes by in a chat, or the first part of their ID when that is unknown or blank
pub fn name_member(member: Option<&RoomMember>, id: &UserId) -> String {
	preview_plain(member.and_then(|member| member.display_name()).map(str::trim).filter(|name| !name.is_empty()).unwrap_or(id.localpart()))
}

/// The ID and name of the person, which are empty for none
pub async fn name_person(room: &Room, person: Option<OwnedUserId>) -> (String, String) {
	let Some(person) = person else { return Default::default() };
	let member = room.get_member_no_sync(&person).await.ok().flatten();

	(person.to_string(), name_member(member.as_ref(), &person))
}

/// Something the user does about a person, in the chat or for the whole account
#[derive(Clone, Copy, Debug, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum PersonChange {
	/// Lets in someone who asks to join
	Admit,
	Remove,
	Ban,
	Unban,
	Block,
	Unblock,
	/// Goes on with someone whose keys changed since the user confirmed them, as with anyone who is not confirmed
	Accept,
}

/// Whether comparing emoji proved that the person is who they say, and whether it can
async fn describe_proof(client: &Client, id: &UserId) -> (bool, bool) {
	let is_other = client.user_id() != Some(id);
	let identity = client.encryption().get_user_identity(id).await.ok().flatten().filter(|_| is_other);
	let is_confirmed = identity.as_ref().is_some_and(|identity| identity.is_verified());

	(is_confirmed, identity.is_some() && !is_confirmed && has_identity(client).await)
}

async fn describe(client: &Client, room: Option<&Room>, id: &UserId, member: Option<RoomMember>) -> Value {
	let own = client.user_id();
	let mut person = match &member {
		Some(member) => describe_person(id, member.display_name(), member.avatar_url()),
		None => match client.account().fetch_user_profile_of(id).await {
			Ok(profile) => {
				let name = profile.get("displayname").and_then(Value::as_str);
				let avatar = profile.get("avatar_url").and_then(Value::as_str).map(<&matrix_sdk::ruma::MxcUri>::from);
				describe_person(id, name, avatar)
			}
			Err(_) => describe_person(id, None, None),
		},
	};
	let (is_confirmed, can_confirm) = describe_proof(client, id).await;
	let mut rights = json!({"is-blocked": client.is_user_ignored(id).await, "is-confirmed": is_confirmed,
		"can-confirm": can_confirm});
	if let (Some(room), Some(member), Some(own)) = (room, &member, own) {
		if let Ok(levels) = room.power_levels().await {
			let is_here = matches!(member.membership(), MembershipState::Join | MembershipState::Invite);
			let is_banned = member.membership() == &MembershipState::Ban;
			let is_asking = member.membership() == &MembershipState::Knock;
			let is_other = own != id;
			let is_admin = Role::of(levels.for_user(own)) == Role::Admin;
			rights["role"] = json!(Role::of(levels.for_user(id)) as i64);
			rights["is-banned"] = json!(is_banned);
			rights["is-asking"] = json!(is_asking);
			rights["can-admit"] = json!(is_asking && levels.user_can_invite(own));
			rights["can-change-role"] =
				json!(is_here && is_other && is_admin && levels.user_can_change_user_power_level(own, id));
			rights["can-remove"] = json!((is_here || is_asking) && is_other && levels.user_can_kick_user(own, id));
			rights["can-ban"] = json!(is_other && levels.user_can_ban_user(own, id));
		}
	}
	person["rights"] = rights;
	person
}

/// Hears each time that the keys of someone changed or were proved
pub async fn follow_identities(client: &Client, events: &EventSink) -> BoxStream<'static, ()> {
	match client.encryption().user_identities_stream().await {
		Ok(changes) => changes.map(drop).boxed(),
		Err(error) => {
			events.log(&format!("the keys of people cannot be followed: {error}"));
			stream::pending().boxed()
		}
	}
}

/// The rooms and spaces the user shares with the person, as the server knows them, which sends them in parts
async fn load_shared_rooms(client: &Client, user: &UserId) -> matrix_sdk::Result<Vec<Room>> {
	let mut rooms = Vec::new();
	let mut from: Option<String> = None;
	loop {
		let part = client.get_mutual_rooms(user, from.as_deref()).await?;
		let is_more = part.next_batch.is_some() && part.next_batch != from;
		rooms.extend(part.joined.iter().filter_map(|id| client.get_room(id)));
		from = part.next_batch;
		if !is_more {
			return Ok(rooms);
		}
	}
}

/// As load_shared_rooms, however long the server needs, or None from a server that cannot tell
async fn find_shared_rooms(client: &Client, user: &UserId, events: &EventSink) -> Option<Vec<Room>> {
	let mut patience = Patience::new();
	loop {
		match load_shared_rooms(client, user).await {
			Ok(rooms) => return Some(rooms),
			Err(Error::Http(error)) if matches!(*error, HttpError::IntoHttp(_)) || error.is_endpoint_not_implemented() => {
				events.log(&format!("the server knows no rooms in common: {error}"));
				return None;
			}
			Err(error) => events.log(&format!("the rooms in common did not load: {error}")),
		}
		patience.wait().await;
	}
}

/// Sends the spaces the user shares with the person, and then the newest rooms. Their direct chat is a button of its own,
/// and a space inside another shows nowhere by itself
async fn send_shared_rooms(client: &Client, user: &UserId, mut filter: watch::Receiver<RoomFilter>, events: &EventSink) {
	const SHOWN: usize = 50;
	if client.user_id() == Some(user) {
		return;
	}
	let Some(mut rooms) = find_shared_rooms(client, user, events).await else {
		return events.send(json!({"event": "shared-rooms", "person": user.as_str(), "is-known": false, "rooms": []}));
	};
	let direct = client.get_dm_room(user).map(|room| room.room_id().to_owned());
	// No answer comes any more once the session ends
	let Ok(spaces) = filter.wait_for(|filter| filter.knows_spaces).await.map(|filter| filter.list_spaces()) else { return };
	rooms.retain(|room| {
		room.state() == RoomState::Joined && !is_left_behind(room) && direct.as_deref() != Some(room.room_id())
			&& (!room.is_space() || spaces.contains(room.room_id()))
	});
	rooms.sort_by_cached_key(|room| (!room.is_space(), Reverse(room.latest_event_timestamp())));
	let described = join_all(rooms.iter().take(SHOWN).map(rooms::describe_room)).await;
	events.send(json!({"event": "shared-rooms", "person": user.as_str(), "is-known": true, "rooms": described}));
}

/// Sends what the page of a person shows, until the page closes
pub async fn follow_person(client: Client, room: Option<Room>, id: String, filter: watch::Receiver<RoomFilter>,
	events: EventSink) {
	let Ok(user) = UserId::parse(&id) else { return };
	let asked = Notify::new();
	tokio::join!(
		ask_identity(&client, &user, &asked, &events),
		follow_rights(&client, room, &user, &asked, &events),
		send_shared_rooms(&client, &user, filter, &events)
	);
}

/// The keys of someone in no encrypted chat with the user are not known before the server is asked
async fn ask_identity(client: &Client, user: &UserId, asked: &Notify, events: &EventSink) {
	if let Err(error) = client.encryption().request_user_identity(user).await {
		events.log(&format!("the keys of a person did not load: {error}"));
	}
	asked.notify_one();
}

/// Sends the person again on each change of the chat or of the people the user blocked
async fn follow_rights(client: &Client, room: Option<Room>, user: &UserId, asked: &Notify, events: &EventSink) {
	let mut blocked = client.subscribe_to_ignore_user_list_changes();
	let mut identities = follow_identities(client, events).await;
	let mut chat = room.as_ref().map(|room| room.subscribe_info());
	let mut sent = None;
	// The server sends everyone in a large chat before it is sure about one, so what is known already shows first
	if let Some(room) = &room {
		if let Ok(Some(member)) = room.get_member_no_sync(user).await {
			let person = describe(client, Some(room), user, Some(member)).await;
			events.send(json!({"event": "person", "person": person}));
			sent = Some(person);
		}
	}
	loop {
		let member = match &room {
			Some(room) => room.get_member(user).await,
			None => Ok(None),
		};
		if let Err(error) = &member {
			events.log(&format!("a member did not load: {error}"));
		}
		// Without an answer, what shows already is the best there is
		if member.is_ok() || sent.is_none() {
			let person = describe(client, room.as_ref(), user, member.ok().flatten()).await;
			if sent.as_ref() != Some(&person) {
				events.send(json!({"event": "person", "person": person}));
				sent = Some(person);
			}
		}
		let chat_change = async {
			match &mut chat {
				Some(chat) => chat.next().await.map(drop),
				None => std::future::pending().await,
			}
		};
		let is_going_on = tokio::select! {
			change = chat_change => change.is_some(),
			change = blocked.next() => change.is_some(),
			change = identities.next() => change.is_some(),
			() = asked.notified() => true,
		};
		if !is_going_on {
			return;
		}
	}
}

fn report_failure(result: matrix_sdk::Result<()>, events: &EventSink) {
	if let Err(error) = result {
		events.notice_failure(gettext("That did not work.\nCheck your connection and try again."), error);
	}
}

/// Tells the user how the report went, and whether it arrived
async fn follow_report(report: impl Future<Output = matrix_sdk::Result<()>>, events: &EventSink) -> bool {
	// The library asks a server that answers with errors again and again
	const LONGEST_WAIT: Duration = Duration::from_secs(30);
	let is_refused = |error: &Error| matches!(error, Error::Http(error) if error.is_endpoint_not_implemented());
	let result = timeout(LONGEST_WAIT, report).await.unwrap_or(Err(Error::Timeout));
	let is_sent = result.is_ok();

	match result {
		Ok(()) => events.notice(gettext("Report sent")),
		Err(error) if is_refused(&error) => {
			events.notice_failure(gettext("Your server does not take reports."), error);
		}
		failed => report_failure(failed, events),
	}
	is_sent
}

/// Changes the list of blocked people as the server has it, since the one here lacks what was changed a moment ago
async fn change_blocked(client: &Client, change: impl FnOnce(&mut IgnoredUserListEventContent)) -> matrix_sdk::Result<()> {
	let account = client.account();
	let kept = account.fetch_account_data_static::<IgnoredUserListEventContent>().await?;
	let mut list = kept.map(|kept| kept.deserialize()).transpose()?.unwrap_or_default();

	change(&mut list);
	account.set_account_data(list).await?;
	Ok(())
}

async fn decline_invite_of(room: Room, user: &UserId) -> matrix_sdk::Result<()> {
	match rooms::find_inviter(&room).await {
		Ok((inviter, _)) if inviter == user => rooms::leave_alone(&room).await,
		_ => Ok(()),
	}
}

/// Blocks the person and declines their waiting invites, since the server only keeps new ones away
async fn block(client: &Client, user: &UserId) -> matrix_sdk::Result<()> {
	const AT_ONCE: usize = 5;
	change_blocked(client, |list| drop(list.ignored_users.insert(user.to_owned(), IgnoredUser::new()))).await?;
	let invites = client.invited_rooms().into_iter().map(|room| decline_invite_of(room, user));

	stream::iter(invites).buffer_unordered(AT_ONCE).fold(Ok(()), async |result, declined| result.and(declined)).await
}

impl PersonChange {
	/// Changes with the same name go one after the other, since each works on what the one before left
	pub fn name_turn(self, person: &str) -> String {
		match self {
			PersonChange::Block | PersonChange::Unblock => "blocked people".to_owned(),
			_ => format!("person {person}"),
		}
	}
}

pub async fn change_person(client: Client, room: Option<Room>, person: String, change: PersonChange, reason: String,
	events: EventSink) {
	let Ok(user) = UserId::parse(&person) else { return };
	let reason = Some(reason.trim()).filter(|reason| !reason.is_empty());
	let result = match (change, room) {
		(PersonChange::Block, _) => block(&client, &user).await,
		(PersonChange::Unblock, _) => change_blocked(&client, |list| drop(list.ignored_users.remove(&user))).await,
		(PersonChange::Accept, _) => accept(&client, &user).await,
		(PersonChange::Admit, Some(room)) => room.invite_user_by_id(&user).await,
		(PersonChange::Remove, Some(room)) => room.kick_user(&user, reason).await,
		(PersonChange::Ban, Some(room)) => room.ban_user(&user, reason).await,
		(PersonChange::Unban, Some(room)) => room.unban_user(&user, reason).await,
		(_, None) => return,
	};
	report_failure(result, &events);
}

pub async fn set_role(room: Room, person: String, role: Role, events: EventSink) {
	let Ok(user) = UserId::parse(&person) else { return };
	let result = levels::change(&room, |levels| match role {
		Role::Member => drop(levels.users.remove(&user)),
		_ => drop(levels.users.insert(user.clone(), role.level(levels.users_default))),
	})
	.await;
	if result.is_err() {
		// The page already shows the chosen role, so it hears which one still counts
		let member = room.get_member_no_sync(&user).await.ok().flatten();
		let person = describe(&room.client(), Some(&room), &user, member).await;
		events.send(json!({"event": "person", "person": person}));
	}
	report_failure(result, &events);
}

/// Tells the people who run the server about a person
pub async fn report_person(client: Client, person: String, reason: String, events: EventSink) {
	let Ok(user) = UserId::parse(&person) else { return };
	follow_report(async { client.report_user(&user, reason).await.map(drop) }, &events).await;
}

/// Tells the people who run the server about an invite and whoever sent it, and declines it. Some servers take a report
/// of only one of them
pub async fn report_invite(room: Room, reason: String, events: EventSink) {
	let client = room.client();
	let report_inviter = async {
		let (inviter, _) = rooms::find_inviter(&room).await?;
		client.report_user(&inviter, reason.clone()).await.map(drop)
	};
	let report = async {
		let (about_room, about_inviter) = tokio::join!(room.report_room(reason.clone()), report_inviter);
		about_inviter.or(about_room.map(drop))
	};

	// The user may have joined on another device meanwhile
	if follow_report(report, &events).await && room.state() == RoomState::Invited {
		rooms::leave(room, events).await;
	}
}

pub async fn report_room(room: Room, reason: String, events: EventSink) {
	follow_report(async { room.report_room(reason).await.map(drop) }, &events).await;
}

pub async fn report_message(room: Room, event_id: String, reason: String, events: EventSink) {
	let Ok(id) = EventId::parse(&event_id) else { return };
	follow_report(async { room.report_content(id, Some(reason)).await.map(drop) }, &events).await;
}

/// The name of a blocked person from a chat they share with the user, which needs no server
async fn describe_blocked(client: &Client, id: &UserId) -> Value {
	for room in client.joined_rooms() {
		if let Ok(Some(member)) = room.get_member_no_sync(id).await {
			return describe_person(id, member.display_name(), member.avatar_url());
		}
	}
	describe_person(id, None, None)
}

pub async fn follow_blocked(client: Client, events: EventSink) {
	let mut changes = client.subscribe_to_ignore_user_list_changes();
	let mut ids: Vec<OwnedUserId> = match client.account().account_data::<IgnoredUserListEventContent>().await {
		Ok(Some(list)) => list.deserialize().map(|list| list.ignored_users.into_keys().collect()).unwrap_or_default(),
		_ => Vec::new(),
	};
	// Someone may be looked for in thousands of chats, so nobody is twice
	let mut known: HashMap<OwnedUserId, Value> = HashMap::new();
	loop {
		for id in &ids {
			if !known.contains_key(id) {
				known.insert(id.clone(), describe_blocked(&client, id).await);
			}
		}
		let people: Vec<&Value> = ids.iter().filter_map(|id| known.get(id)).collect();
		events.send(json!({"event": "blocked", "people": people}));
		match changes.next().await {
			Some(changed) => ids = changed,
			None => return,
		}
	}
}
