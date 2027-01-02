//! The chat list, as the sliding sync room list sorts it. Each change reaches the app as splices, which map straight
//! onto `g_list_store_splice`, so the app's list always matches without knowing any kind of change.

use std::collections::{HashMap, HashSet};

use futures_util::{StreamExt, future::ready, pin_mut, stream};
use matrix_sdk::{
	Client, EncryptionState, Room, RoomState,
	ruma::{
		OwnedMxcUri, OwnedRoomId, OwnedUserId, RoomId, UserId, api::client::membership::leave_room,
		events::{AnyMessageLikeEventContent, MessageLikeEventType, room::message::MessageType},
	},
	send_queue::LocalEchoContent,
};
use matrix_sdk_ui::{
	room_list_service::{RoomListDynamicEntriesController, RoomListItem, RoomListLoadingState, RoomListService, filters},
	timeline::{LatestEventValue, RoomExt, TimelineDetails, TimelineItemContent},
};
use serde_json::{Value, json};
use tokio::sync::watch;

use crate::{
	access,
	arrivals,
	drafts,
	events::EventSink,
	hiding,
	just_read,
	markup::{link_plain, preview_plain},
	media::{describe_avatar, describe_message},
	people::{name_member, name_person},
	polls,
	reads::is_latest_read,
	room_names::{describe_name, name_room},
	saved,
	sending::is_blocked,
	splice::{Splice, splices_for},
	texts::gettext,
	timeline::describe_change,
	voice::presence::list_people,
};

pub fn describe_profile_name(profile: &TimelineDetails<matrix_sdk_ui::timeline::Profile>, fallback: &str) -> String {
	let name = match profile {
		TimelineDetails::Ready(profile) => profile.display_name.as_deref().filter(|name| !name.trim().is_empty()),
		_ => None,
	};

	preview_plain(name.unwrap_or(fallback))
}

/// A message as one line with who sent it, where what someone does names them in the line itself
fn describe_sent(message: &MessageType, sender: String) -> (String, String) {
	let line = describe_message(message);

	if matches!(message, MessageType::Emote(_)) { (format!("{sender} {line}"), String::new()) } else { (line, sender) }
}

/// The latest event as such a line
fn describe_latest(content: &TimelineItemContent, sender: String, is_own: bool, own_user: &UserId) -> (String, String) {
	if let Some(message) = content.as_message() {
		return describe_sent(message.msgtype(), sender);
	}
	let Some(change) = describe_change(content).filter(|change| change.kind.is_news()) else {
		return (describe_content(content), sender);
	};
	let line = match &change.who {
		Some(who) => change.tell(&who.name, who.id == *own_user),
		None => change.tell(&sender, is_own),
	};

	(line, String::new())
}

/// A line of text that stands for the content, as the chat list shows it
pub fn describe_content(content: &TimelineItemContent) -> String {
	if let Some(message) = content.as_message() {
		return describe_message(message.msgtype());
	}
	if content.as_unable_to_decrypt().is_some() {
		return gettext("Encrypted message");
	}
	if content.as_sticker().is_some() {
		return gettext("Sticker");
	}
	if content.as_live_location_state().is_some() {
		return gettext("Live location");
	}
	if let Some(poll) = content.as_poll() {
		return polls::name(&poll.results().question);
	}
	String::new()
}

/// The list that is picked beside a search. The app names each by a text, which is the ID of a space
#[derive(Clone, Default, PartialEq)]
pub enum PickedList {
	/// The chats in no space
	#[default]
	Loose,
	Space(OwnedRoomId),
	LowPriority,
}

impl PickedList {
	const LOW_PRIORITY: &str = "low-priority";

	pub fn named(name: &str) -> Self {
		if name == Self::LOW_PRIORITY {
			return Self::LowPriority;
		}
		RoomId::parse(name).map_or(Self::Loose, Self::Space)
	}

	pub fn name(&self) -> &str {
		match self {
			Self::Loose => "",
			Self::Space(space) => space.as_str(),
			Self::LowPriority => Self::LOW_PRIORITY,
		}
	}
}

/// Whether the chat shows only among the low priority chats and in a search. An invite back to a chat that was one
/// shows like any invite
pub fn is_low_priority(room: &Room) -> bool {
	room.is_low_priority() && room.state() != RoomState::Invited
}

/// Which chats the list shows: those of the picked list, or in a search those whose name holds the text, and every chat
/// for an empty text
#[derive(Default)]
pub struct RoomFilter {
	pub text: String,
	pub is_searching: bool,
	/// The chat that the text names by its address or link, which the list shows alone
	pub named: Option<OwnedRoomId>,
	pub picked: PickedList,
	/// The rooms under each top-level space the user is in, known once the space service first answered
	pub space_rooms: HashMap<OwnedRoomId, Vec<OwnedRoomId>>,
	pub knows_spaces: bool,
	/// Every room in the tree of each space picked so far, which also holds the rooms of spaces below it that the user
	/// is not in, and so the space service does not know of
	pub space_trees: HashMap<OwnedRoomId, Vec<OwnedRoomId>>,
}

impl RoomFilter {
	/// The spaces in the rail
	pub fn list_spaces(&self) -> HashSet<OwnedRoomId> {
		self.space_rooms.keys().cloned().collect()
	}

	/// Every chat the user is in or invited to. A picked space lists its rooms, and no space the chats in none, both
	/// without the low priority chats. A search looks through every chat. Joined spaces show in the rail beside the list,
	/// so only a search for something lists them
	fn build(&self) -> filters::BoxedFilterFn {
		let text = self.text.trim();
		let mut all: Vec<filters::BoxedFilterFn> = vec![
			Box::new(filters::new_filter_non_left()),
			// A chat has no name yet when the server took a join or a request but still has to tell about it
			Box::new(|room: &RoomListItem| room.is_state_partially_or_fully_synced()),
			// A chat that moved makes way for the new one once the user is in it
			Box::new(filters::new_filter_deduplicate_versions()),
		];
		if !self.is_searching || text.is_empty() {
			all.push(Box::new(filters::new_filter_any(vec![
				Box::new(filters::new_filter_not(Box::new(filters::new_filter_space()))),
				Box::new(filters::new_filter_invite()),
			])));
		}
		if let Some(named) = &self.named {
			all.push(Box::new(filters::new_filter_identifiers(vec![named.clone()])));
		} else if self.is_searching {
			if !text.is_empty() {
				let lower = text.to_lowercase();
				all.push(Box::new(filters::new_filter_any(vec![
					Box::new(filters::new_filter_normalized_match_room_name(text)),
					// The library only knows the English names
					Box::new(move |room: &RoomListItem| name_room(room).to_lowercase().contains(&lower)),
				])));
			}
		} else {
			let shows_low_priority = self.picked == PickedList::LowPriority;
			all.push(Box::new(move |room: &RoomListItem| is_low_priority(room) == shows_low_priority));
			all.extend(self.build_place());
		}
		Box::new(filters::new_filter_all(all))
	}

	/// Whether Saved Messages belongs in the list before it is a chat that the filter can let through
	fn holds_saved_messages(&self) -> bool {
		if self.is_searching {
			return self.named.is_none() && gettext(saved::NAME).to_lowercase().contains(&self.text.trim().to_lowercase());
		}
		self.picked == PickedList::Loose
	}

	/// Low priority chats show together, whichever space they are in
	fn build_place(&self) -> Option<filters::BoxedFilterFn> {
		match &self.picked {
			PickedList::Loose => {
				let in_spaces = self.space_rooms.values().flatten().cloned().collect();
				Some(Box::new(filters::new_filter_not(Box::new(filters::new_filter_identifiers(in_spaces)))))
			}
			PickedList::Space(space) => {
				let known = self.space_rooms.get(space).into_iter().flatten();
				let rooms = known.chain(self.space_trees.get(space).into_iter().flatten()).cloned().collect();
				Some(Box::new(filters::new_filter_identifiers(rooms)))
			}
			PickedList::LowPriority => None,
		}
	}
}

/// The other person of a direct chat
pub fn find_other(room: &Room) -> Option<OwnedUserId> {
	room.direct_targets().into_iter().find_map(|target| OwnedUserId::try_from(&target).ok())
}

/// A direct chat without a picture of its own shows the other person's, as it takes their name
pub async fn find_avatar(room: &Room, is_direct: bool) -> Option<OwnedMxcUri> {
	if let Some(url) = room.avatar_url() {
		return Some(url);
	}
	let person = find_other(room).filter(|_| is_direct)?;
	// The server sends the heroes with the chat, while members load only once someone opens it
	let hero = room.heroes().await.into_iter().find(|hero| hero.user_id == person).and_then(|hero| hero.avatar_url);
	if hero.is_some() {
		return hero;
	}
	let member = room.get_member_no_sync(&person).await.ok().flatten()?;
	member.avatar_url().map(ToOwned::to_owned)
}

/// The ID and name of whoever sent the invite. The latest event does not know them when an earlier invite was declined
pub async fn find_inviter(room: &Room) -> matrix_sdk::Result<(OwnedUserId, String)> {
	let invite = room.invite_details().await?;
	let name = name_member(invite.inviter.as_ref(), &invite.inviter_id);

	Ok((invite.inviter_id, name))
}

/// The line of the newest message that failed, which stands below all that the server has. After a restart the library no
/// longer counts it as the latest event
async fn find_failed(room: &Room) -> Option<(String, String)> {
	if !is_blocked(room).await.unwrap_or_default() {
		return None;
	}
	let (waiting, _) = room.send_queue().subscribe().await.ok()?;
	let failed = waiting.iter().rev().find_map(|echo| {
		let LocalEchoContent::Event { send_error: Some(_), serialized_event, .. } = &echo.content else { return None };
		match serialized_event.deserialize().ok()? {
			AnyMessageLikeEventContent::RoomMessage(message) => Some(message.msgtype),
			_ => None,
		}
	})?;
	let (_, own_name) = name_person(room, Some(room.own_user_id().to_owned())).await;

	Some(describe_sent(&failed, own_name))
}

/// Has the list describe the chat again, since the library does not tell it that a message from before the start is deleted
pub async fn list_anew(room: &Room) {
	room.update_room_info(|info| (info, Default::default())).await;
}

/// Whether it is a chat with one person, which not every app marks it as. Anything else with a name of its own is a room,
/// also while hardly anyone is in it
pub async fn is_with_person(room: &Room) -> bool {
	const BOTH: u64 = 2;
	let has_name = room.name().is_some_and(|name| !name.is_empty());

	room.active_members_count() == BOTH && (!has_name || room.is_direct().await.unwrap_or(false))
}

pub async fn describe_room(room: &Room) -> Value {
	let is_direct = room.is_direct().await.unwrap_or(false);
	let is_saved = saved::is_saved(room).await;
	let hides_avatar = room.state() == RoomState::Invited && !hiding::get_rules().shows_invite_avatars();
	let avatar = if hides_avatar { None } else { find_avatar(room, is_direct).await };
	let mut is_sending = false;
	let mut time = room.latest_event_timestamp();
	let (preview, sender, is_own, failed) = match (room.latest_event().await, find_failed(room).await) {
		(LatestEventValue::Remote { .. }, Some((line, sender))) => (line, sender, true, true),
		(LatestEventValue::Remote { sender, is_own, profile, content, .. }, None) => {
			let is_message = describe_change(&content).is_none();
			let (preview, sender) =
				describe_latest(&content, describe_profile_name(&profile, sender.localpart()), is_own, room.own_user_id());
			// Nobody else joins or renames that chat, so only its messages are news
			if is_saved && !is_message {
				(gettext(saved::DESCRIPTION), sender, false, false)
			} else if let Ok(Some((arrival, newer))) = arrivals::find_newer(room).await {
				time = Some(newer);
				(arrival, String::new(), false, false)
			} else {
				(preview, sender, is_own && is_message, false)
			}
		}
		(LatestEventValue::Local { sender, profile, content, state, .. }, _) => {
			use matrix_sdk_ui::timeline::LatestEventValueLocalState as Local;
			let (preview, sender) =
				describe_latest(&content, describe_profile_name(&profile, sender.localpart()), true, room.own_user_id());
			is_sending = matches!(state, Local::IsSending);
			(preview, sender, true, matches!(state, Local::CannotBeSent))
		}
		(LatestEventValue::RemoteInvite { .. } | LatestEventValue::None, _) => (String::new(), String::new(), false, false),
	};
	let inviter = if room.state() == RoomState::Invited { find_inviter(room).await.ok() } else { None };
	let (inviter_id, sender) = match (room.state(), inviter) {
		(RoomState::Invited, Some((id, name))) => (id.to_string(), name),
		(RoomState::Invited, None) => Default::default(),
		_ => (String::new(), sender),
	};
	let name = room.cached_display_name().map(describe_name).unwrap_or_else(|| room.room_id().to_string());
	let topic = room.topic().unwrap_or_default();
	let topic = if topic == saved::DESCRIPTION { gettext(saved::DESCRIPTION) } else { topic };
	let unread = just_read::count_unread(room);
	let mut described = json!({
		"id": room.room_id().as_str(),
		"name": name,
		"preview": preview,
		"draft": drafts::describe_draft(room).await,
		// Only what someone does has no sender apart from its line
		"is-action": sender.is_empty() && !preview.is_empty(),
		"sender": sender,
		"inviter": inviter_id,
		"is-own": is_own,
		"is-sending": is_sending,
		"failed": failed,
		"is-read": is_own && is_latest_read(room).await.unwrap_or_default(),
		"time": time.map_or(0, crate::timeline::describe_time),
		"unread": unread.messages as i64,
		"mentions": if is_direct { 0 } else { unread.mentions as i64 },
		"is-direct": is_direct,
		"is-saved": is_saved,
		"other": find_other(room).filter(|_| is_direct).map(|person| person.to_string()).unwrap_or_default(),
		"is-favourite": room.is_favourite(),
		"is-low-priority": is_low_priority(room),
		"is-marked-unread": unread.is_marked,
		"is-invite": room.state() == RoomState::Invited,
		"is-asked": room.state() == RoomState::Knocked,
		"is-space": room.is_space(),
		"talkers": list_people(room).await,
		"is-open": room.is_public().unwrap_or(false),
		"takes-links": access::takes_links(room),
		"address": room.canonical_alias().map(|alias| alias.to_string()).unwrap_or_default(),
		"topic": topic,
		"about": link_plain(&topic),
		"is-encrypted": room.encryption_state().is_encrypted(),
		// A chat of which nobody knows yet is neither
		"is-plain": matches!(room.encryption_state(), EncryptionState::NotEncrypted),
		"members": room.joined_members_count() as i64,
		"invited": room.invited_members_count() as i64,
	});
	described["avatar"] = json!(describe_avatar(avatar.as_deref()));
	if is_saved {
		saved::dress(room, &mut described).await;
	}
	described
}

/// Tells once how a chat is that the list does not show
pub async fn tell_of_room(room: Room, events: EventSink) {
	events.send(json!({"event": "open-room", "rooms": [describe_room(&room).await]}));
}

/// Tells how the open chat is, which the chat list only does while it shows that chat
pub async fn follow_open_room(room: Room, events: EventSink) {
	let mut changes = room.subscribe_info();
	let mut sent = Value::Null;
	loop {
		let described = describe_room(&room).await;
		if sent != described {
			events.send(json!({"event": "open-room", "rooms": [described]}));
			sent = described;
		}
		if changes.next().await.is_none() {
			return;
		}
	}
}

pub fn send_membership_failure(events: &EventSink, room: &str, message: &str) {
	events.send(json!({"event": "membership-failed", "room": room, "message": message}));
}

/// Whether each room that this one says it replaced says so too
fn is_true_successor(room: &Room) -> bool {
	let mut current = room.clone();
	let mut seen = HashSet::from([room.room_id().to_owned()]);

	while let Some(before) = current.predecessor_room().and_then(|before| room.client().get_room(&before.room_id)) {
		let is_agreed = before.successor_room().is_some_and(|successor| successor.room_id == current.room_id());
		if !is_agreed || !seen.insert(before.room_id().to_owned()) {
			return false;
		}
		current = before;
	}
	true
}

/// The library also leaves the rooms that this one says it replaced, and whoever makes a room may name any other there
pub async fn leave_alone(room: &Room) -> matrix_sdk::Result<()> {
	if is_true_successor(room) {
		return room.leave().await;
	}
	room.client().send(leave_room::v3::Request::new(room.room_id().to_owned())).await?;
	Ok(())
}

pub async fn leave(room: Room, events: EventSink) {
	if let Err(error) = leave_alone(&room).await {
		let message = events.explain(gettext("Could not leave the chat."), error);
		send_membership_failure(&events, room.room_id().as_str(), &message);
	}
}

fn report_failure(result: matrix_sdk::Result<()>, events: &EventSink) {
	if let Err(error) = result {
		events.notice(events.explain(gettext("The chat could not be changed."), error));
	}
}

pub async fn set_favourite(room: Room, is_favourite: bool, events: EventSink) {
	report_failure(room.set_is_favourite(is_favourite, None).await, &events);
}

pub async fn set_low_priority(room: Room, is_low_priority: bool, events: EventSink) {
	report_failure(room.set_is_low_priority(is_low_priority, None).await, &events);
}

pub async fn set_marked_unread(room: Room, is_unread: bool, events: EventSink) {
	if is_unread {
		just_read::forget(&room);
	}
	report_failure(room.set_unread_flag(is_unread).await, &events);
}

pub async fn can_write(room: &Room) -> bool {
	room.power_levels().await
		.is_ok_and(|levels| levels.user_can_send_message(room.own_user_id(), MessageLikeEventType::RoomMessage))
}

/// The chats the user can write in, the latest first after Saved Messages, for picking one
pub async fn find_targets(client: &Client, text: &str, events: &EventSink) {
	const SHOWN: usize = 50;
	let lower = text.trim().to_lowercase();
	let mut rooms = client.joined_rooms();
	rooms.retain(|room| !room.is_space() && name_room(room).to_lowercase().contains(&lower));
	let saved = saved::find(client).await;
	let is_saved = |room: &Room| saved.as_ref().is_some_and(|saved| saved.room_id() == room.room_id());
	rooms.sort_by_cached_key(|room| (!is_saved(room), std::cmp::Reverse(room.latest_event_timestamp())));
	let mut targets = Vec::new();
	if saved.is_none() && gettext(saved::NAME).to_lowercase().contains(&lower) {
		targets.push(saved::describe_unused());
	}
	for room in rooms {
		if can_write(&room).await {
			let avatar = find_avatar(&room, room.is_direct().await.unwrap_or(false)).await;
			let mut target = json!({"id": room.room_id().as_str(), "name": name_room(&room)});
			target["avatar"] = json!(describe_avatar(avatar.as_deref()));
			targets.push(target);
		}
		if targets.len() == SHOWN {
			break;
		}
	}
	events.send(json!({"event": "targets", "text": text, "rooms": targets}));
}

/// What the shown chats match
struct Shown {
	text: String,
	space: String,
	holds_saved_messages: bool,
}

/// Lists the chats the filter lets through from the next change on
fn set_filter(controller: &RoomListDynamicEntriesController, filter: &mut watch::Receiver<RoomFilter>) -> Shown {
	let filter = filter.borrow_and_update();

	controller.set_filter(filter.build());
	Shown {
		text: filter.text.clone(),
		space: filter.picked.name().to_owned(),
		holds_saved_messages: filter.holds_saved_messages(),
	}
}

/// Sends the whole list and then every change, until the list ends with the session. The list shows only the chats
/// that the filter lets through, and after them the row of a Saved Messages that is not a chat yet
pub async fn follow_room_list(service: &RoomListService, mut filter: watch::Receiver<RoomFilter>, events: &EventSink)
	-> Result<(), matrix_sdk_ui::room_list_service::Error> {
	const EVERY_CHAT: usize = usize::MAX;
	let client = service.client().clone();
	let room_list = service.all_rooms().await?;
	let loading = room_list.loading_state();
	// The loaded state is the only one that tells an empty account from a list still on its way
	let mut loaded = stream::iter([loading.get()]).chain(loading)
		.filter(|state| ready(matches!(state, RoomListLoadingState::Loaded { .. })));
	let mut is_loaded = false;
	let mut saved_messages = saved::follow_changes();
	let mut lists_unused = false;
	let (stream, controller) = room_list.entries_with_dynamic_adapters(EVERY_CHAT);
	// The chats in no space are only known with the spaces, and listing every chat before would flash them all
	if filter.wait_for(|filter| filter.knows_spaces).await.is_err() {
		return Ok(());
	}
	let mut pictures = hiding::follow_rules();
	let mut shows_invite_avatars = pictures.borrow_and_update().shows_invite_avatars();
	let mut shown = set_filter(&controller, &mut filter);
	pin_mut!(stream);
	let mut length = 0;
	loop {
		// Changes already made under the old filter go out first, so each batch carries the text and the space it was filtered by
		let diffs = tokio::select! {
			biased;
			diffs = stream.next() => match diffs {
				Some(diffs) => diffs,
				None => break,
			},
			// A filter that cannot change any more leaves the list as it is
			Ok(()) = filter.changed() => {
				shown = set_filter(&controller, &mut filter);
				continue;
			}
			Ok(()) = pictures.changed() => {
				let shows_now = pictures.borrow_and_update().shows_invite_avatars();
				// The list goes out anew, with or without the pictures of the invites
				if std::mem::replace(&mut shows_invite_avatars, shows_now) != shows_now {
					shown = set_filter(&controller, &mut filter);
				}
				continue;
			}
			Some(_) = loaded.next(), if !is_loaded => {
				is_loaded = true;
				events.send(json!({"event": "rooms-loaded"}));
				Vec::new()
			}
			Ok(()) = saved_messages.changed() => Vec::new(),
		};
		let mut splices = Vec::with_capacity(diffs.len());
		for mut splice in splices_for(diffs, &mut length) {
			let mut added = Vec::with_capacity(splice.added.len());
			for item in std::mem::take(&mut splice.added) {
				let room = item.into_inner();
				if let Some(latest_events) = client.latest_events().await {
					if let Err(error) = latest_events.listen_to_room(room.room_id()).await {
						events.log(&format!("the latest message of {} cannot be followed: {error}", room.room_id()));
					}
				}
				added.push(describe_room(&room).await);
			}
			splices.push(splice.describe(added));
		}
		// A device that has chats heard of everything else in the account with them
		let lists_now = shown.holds_saved_messages && (is_loaded || !client.rooms().is_empty())
			&& saved::find(&client).await.is_none();
		if lists_now != lists_unused {
			let splice = Splice::<Room> { position: length, removed: lists_unused.into(), added: Vec::new() };
			splices.push(splice.describe(lists_now.then(saved::describe_unused).into_iter().collect()));
			lists_unused = lists_now;
		}
		events.send(json!({"event": "rooms", "splices": splices, "text": shown.text, "space": shown.space}));
	}
	Ok(())
}

/// Gets the newest messages of the followed chats and the latest ones each time the app connects, so those open at once
/// with what was read in them before. Of every other chat only its last message comes
pub async fn subscribe(client: &Client, service: &RoomListService, followed: &[&RoomId]) {
	const LATEST: usize = 10;
	let mut rooms = client.joined_rooms();
	rooms.sort_by_cached_key(|room| std::cmp::Reverse(room.recency_stamp()));
	let latest = rooms.iter().map(|room| room.room_id()).filter(|id| !followed.contains(id)).take(LATEST);
	let subscribed: Vec<&RoomId> = followed.iter().copied().chain(latest).collect();

	service.set_room_subscriptions(&subscribed).await;
}
