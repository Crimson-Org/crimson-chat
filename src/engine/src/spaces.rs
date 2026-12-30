//! The spaces the user is in, as a rail beside the chat list: each top-level space with every room under it, so picking
//! one lists only its rooms. matrix-sdk-ui's space service follows the space hierarchy as the sync changes it.

use std::{
	collections::{BTreeMap, HashMap, HashSet, VecDeque},
	sync::{Arc, Mutex},
};

use futures_util::{StreamExt, pin_mut, stream::{FuturesUnordered, SelectAll}};
use matrix_sdk::{
	Client, Room, RoomState,
	reqwest::StatusCode,
	ruma::{
		OwnedRoomId, RoomId, SpaceChildOrder,
		events::{
			StateEventType, StaticEventContent,
			space::{child::SpaceChildEventContent, parent::SpaceParentEventContent},
			space_order::SpaceOrderEventContent,
		},
		room::{JoinRuleSummary, RoomType},
	},
};
use matrix_sdk_ui::spaces::{
	SpaceFilter, SpaceRoom, SpaceRoomList, SpaceService, room_list::SpaceRoomListPaginationState,
};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use tokio::sync::watch;

use crate::{
	access,
	arrange::arrange,
	directory,
	events::EventSink,
	media::describe_avatar,
	patience::{Patience, is_final},
	room_names::name_room,
	rooms::{PickedList, RoomFilter, find_avatar},
	saved,
	texts::gettext,
};

/// The rooms under each top-level space. The service gives a top-level space its direct children, and each space
/// one level down every room under it
fn collect_space_rooms(filters: &[SpaceFilter]) -> Vec<(&SpaceFilter, Vec<OwnedRoomId>)> {
	let top_level = filters.iter().filter(|filter| filter.level == 0);

	top_level
		.map(|space| {
			let below = filters
				.iter()
				.filter(|filter| filter.level == 1 && space.descendants.contains(&filter.space_room.room_id))
				.flat_map(|filter| filter.descendants.iter().cloned());
			let mut rooms: Vec<OwnedRoomId> = space.descendants.iter().cloned().chain(below).collect();
			rooms.sort();
			rooms.dedup();
			(space, rooms)
		})
		.collect()
}

/// Whether the space itself holds the room. A room taken out leaves its event behind, without the servers that know it
pub async fn holds_room(space: &Room, room: &RoomId) -> bool {
	find_child(space, room).await.is_some()
}

async fn find_child(space: &Room, room: &RoomId) -> Option<SpaceChildEventContent> {
	let child = space.get_state_event_static_for_key::<SpaceChildEventContent, _>(room).await.ok()??.deserialize().ok()?;
	let content = child.as_sync()?.as_original()?.content.clone();

	(!content.via.is_empty()).then_some(content)
}

/// The spaces that hold the chat and that the user is in too
pub async fn find_spaces(room: &Room) -> Vec<Room> {
	let mut spaces = Vec::new();
	for space in room.client().joined_space_rooms() {
		if holds_room(&space, room.room_id()).await {
			spaces.push(space);
		}
	}
	spaces
}

/// The new room takes the place of the old one in the space. The old one still names the space itself, so whoever is only
/// in that one keeps it there
async fn replace_in_space(space: &Room, old: &Room, new: &Room) -> matrix_sdk::Result<()> {
	let Some(mut child) = find_child(space, old.room_id()).await else { return Ok(()) };
	let parent = SpaceParentEventContent::new(space.route().await?);
	let via = new.route().await?;

	// A server without a name of its own is not on the route, and a space holds no room without one
	if !via.is_empty() {
		child.via = via;
	}
	space.send_state_event_for_key(new.room_id(), child).await?;
	new.send_state_event_for_key(space.room_id(), parent).await?;
	space.send_state_event_raw(SpaceChildEventContent::TYPE, old.room_id().as_str(), json!({})).await?;
	Ok(())
}

/// Puts the new room where the old one was in each space that the user may change
pub async fn replace_in_spaces(old: &Room, new: &Room, events: &EventSink) -> matrix_sdk::Result<()> {
	for space in find_spaces(old).await {
		match replace_in_space(&space, old, new).await {
			Err(error) if is_final(&error) => {
				events.log(&format!("a space still holds the room that moved: {error}"));
			}
			result => result?,
		}
	}
	Ok(())
}

/// Lists the user's groups whose name holds the text, those in the space first
pub async fn find_space_chats(client: Client, space: Room, text: String, events: EventSink) {
	let lower = text.trim().to_lowercase();
	let saved = saved::find(&client).await;
	let mut chats = Vec::new();
	for room in client.joined_rooms() {
		let name = name_room(&room);
		let is_saved = saved.as_ref().is_some_and(|saved| saved.room_id() == room.room_id());
		if room.is_space() || is_saved || !name.to_lowercase().contains(&lower) || room.is_direct().await.unwrap_or(false) {
			continue;
		}
		let is_inside = holds_room(&space, room.room_id()).await;
		let mut chat = json!({"id": room.room_id().as_str(), "name": name, "is-in-space": is_inside});
		chat["avatar"] = json!(describe_avatar(find_avatar(&room, false).await.as_deref()));
		chats.push(((!is_inside, name.to_lowercase()), chat));
	}
	chats.sort_by(|(first, _), (second, _)| first.cmp(second));
	let chats: Vec<Value> = chats.into_iter().map(|(_, chat)| chat).collect();
	events.send(json!({"event": "space-chats", "room": space.room_id().as_str(), "rooms": chats}));
}

/// Puts a chat in the space or takes it out. The list already shows the choice, so a failure lists the chats again
pub async fn set_in_space(client: Client, space: Room, room: String, is_inside: bool, text: String, events: EventSink) {
	let Ok(id) = RoomId::parse(&room) else { return };
	let service = SpaceService::new(client.clone()).await;
	let space_id = space.room_id().to_owned();
	let result = match is_inside {
		true => service.add_child_to_space(id, space_id).await,
		false => service.remove_child_from_space(id, space_id).await,
	};
	if let Err(error) = result {
		events.notice(events.explain(gettext("The change was not saved."), error));
		find_space_chats(client, space, text, events).await;
	}
}

/// Whether the user may invite people to the space, and add rooms to it, from its power levels
async fn describe_rights(room: &Room) -> (bool, bool) {
	let Ok(levels) = room.power_levels().await else { return (false, false) };
	let own = room.own_user_id();

	(levels.user_can_invite(own), levels.user_can_send_state(own, StateEventType::SpaceChild))
}

/// What the user just did to the order of the spaces, until the server's own order agrees
#[derive(Default)]
pub struct MovedSpaces {
	/// The spaces as they stand for the user
	order: Vec<OwnedRoomId>,
	/// The texts sent so far, which the sync has yet to bring back
	sent: HashMap<OwnedRoomId, String>,
}

impl MovedSpaces {
	fn place(&self, space: &RoomId) -> usize {
		self.order.iter().position(|id| id == space).unwrap_or(self.order.len())
	}
}

async fn read_order(client: &Client, space: &RoomId, events: &EventSink) -> Option<String> {
	let read = client.get_room(space)?.account_data_static::<SpaceOrderEventContent>().await;

	match read.map(|found| found.map(|found| found.deserialize())) {
		Ok(Some(Ok(found))) => Some(found.content.order.as_str().to_owned()),
		Ok(None) => None,
		Ok(Some(Err(error))) => {
			events.log(&format!("the order of the space {space} cannot be read: {error}"));
			None
		}
		Err(error) => {
			events.log(&format!("the order of the space {space} cannot be loaded: {error}"));
			None
		}
	}
}

async fn write_order(client: &Client, space: &RoomId, text: &str) -> Result<(), String> {
	let room = client.get_room(space).ok_or("the space is gone")?;
	let order = SpaceChildOrder::parse(text).map_err(|error| error.to_string())?;

	room.set_account_data(SpaceOrderEventContent::new(order)).await.map(|_| ()).map_err(|error| error.to_string())
}

/// Shows the spaces in this order from now on, before the server knows it
pub fn show_order(moved: &watch::Sender<MovedSpaces>, order: Vec<OwnedRoomId>) {
	moved.send_modify(|moved| moved.order = order);
}

/// Tells the server where the space went among the others, which every client that knows the order follows
pub async fn save_order(client: Client, space: OwnedRoomId, order: Vec<OwnedRoomId>, moved: watch::Sender<MovedSpaces>,
	events: EventSink) {
	let Some(place) = order.iter().position(|id| *id == space) else { return };
	let mut texts = Vec::with_capacity(order.len());

	for id in &order {
		let sent = moved.borrow().sent.get(id).cloned();
		texts.push(if sent.is_some() { sent } else { read_order(&client, id, &events).await });
	}
	for (place, text) in arrange(&texts, place) {
		if let Err(error) = write_order(&client, &order[place], &text).await {
			events.notice(events.explain(gettext("The space could not be moved."), error));
			moved.send_replace(MovedSpaces::default());
			return;
		}
		moved.send_modify(|moved| _ = moved.sent.insert(order[place].clone(), text));
	}
}

async fn publish(client: &Client, filters: &[SpaceFilter], room_filter: &watch::Sender<RoomFilter>,
	moved: &watch::Sender<MovedSpaces>, events: &EventSink) {
	let mut spaces = collect_space_rooms(filters);
	moved.send_if_modified(|moved| {
		if spaces.is_sorted_by_key(|(space, _)| moved.place(&space.space_room.room_id)) {
			*moved = MovedSpaces::default();
		} else {
			spaces.sort_by_key(|(space, _)| moved.place(&space.space_room.room_id));
		}
		false
	});
	let mut described = Vec::with_capacity(spaces.len());
	for (space, _) in &spaces {
		let room = &space.space_room;
		let joined = client.get_room(&room.room_id);
		let (can_invite, can_add_rooms) = match &joined {
			Some(joined) => describe_rights(joined).await,
			None => (false, false),
		};
		let topic = room.topic.as_deref().unwrap_or_default();
		let mut described_space = json!({"id": room.room_id.as_str(), "name": room.display_name,
			"topic": topic, "about": crate::markup::link_plain(topic), "members": room.num_joined_members as i64,
			"takes-links": joined.as_ref().is_some_and(access::takes_links),
			"address": room.canonical_alias.as_ref().map(|alias| alias.as_str()).unwrap_or_default(),
			"invited": joined.map_or(0, |joined| joined.invited_members_count()) as i64, "is-space": true,
			"can-invite": can_invite, "can-add-rooms": can_add_rooms});
		described_space["avatar"] = json!(describe_avatar(room.avatar_url.as_deref()));
		described.push(described_space);
	}
	let space_rooms: HashMap<OwnedRoomId, Vec<OwnedRoomId>> =
		spaces.into_iter().map(|(space, rooms)| (space.space_room.room_id.clone(), rooms)).collect();

	// A new filter lists the whole chat list again, so only a change to the rooms of a space makes one
	room_filter.send_if_modified(|filter| {
		let is_changed = filter.space_rooms != space_rooms || !filter.knows_spaces;
		filter.space_rooms = space_rooms;
		filter.knows_spaces = true;
		is_changed
	});
	events.send(json!({"event": "spaces", "spaces": described}));
}

/// Runs until the session ends, keeping the space service alive, since it stops following the hierarchy once dropped
pub async fn follow_spaces(client: Client, room_filter: watch::Sender<RoomFilter>, moved: watch::Sender<MovedSpaces>,
	events: EventSink) {
	let mut moves = moved.subscribe();
	let service = SpaceService::new(client.clone()).await;
	let (initial, changes) = service.subscribe_to_space_filters().await;

	publish(&client, &initial.iter().cloned().collect::<Vec<_>>(), &room_filter, &moved, &events).await;
	let mut filters = initial;
	pin_mut!(changes);
	loop {
		tokio::select! {
			diffs = changes.next() => {
				let Some(diffs) = diffs else { return };
				for diff in diffs {
					diff.apply(&mut filters);
				}
			}
			// The sender lives as long as this task
			Ok(()) = moves.changed() => {}
		}
		publish(&client, &filters.iter().cloned().collect::<Vec<_>>(), &room_filter, &moved, &events).await;
	}
}

/// A room of the space that the user can join, for being in the space or for being public, or ask to join. The chat list
/// already holds the rooms the user is in or invited to
fn describe_joinable(client: &Client, room: &SpaceRoom) -> Option<Value> {
	let can_join = matches!(room.join_rule, Some(JoinRuleSummary::Public | JoinRuleSummary::Knock
		| JoinRuleSummary::Restricted(_) | JoinRuleSummary::KnockRestricted(_)));
	let is_space = room.room_type == Some(RoomType::Space);

	(is_new(room) && can_join && !is_space).then(|| describe_room(client, room))
}

fn is_new(room: &SpaceRoom) -> bool {
	matches!(room.state, None | Some(RoomState::Left))
}

fn describe_room(client: &Client, room: &SpaceRoom) -> Value {
	let alias = room.canonical_alias.as_ref().map(|alias| alias.as_str());
	let mut described = directory::describe(room.room_id.as_str(), Some(&room.display_name), alias,
		room.topic.as_deref(), room.num_joined_members, &room.via, room.room_type.as_ref());

	described["is-in-space"] = json!(true);
	described["takes-requests"] = json!(directory::has_to_ask(client, room.join_rule.as_ref()));
	described["can-preview"] = json!(room.world_readable == Some(true));
	described["avatar"] = json!(describe_avatar(room.avatar_url.as_deref()));
	described
}

/// The chats and spaces right in a space the user is not in that they can join on their own, in a "space-preview" event.
/// Those only for the members of the space are left out, and it is empty when the server may not show the space
///
/// A server can take minutes over a large space, so each page shows as it comes, and one that never comes ends the wait
pub async fn preview_space(client: Client, space: OwnedRoomId, events: EventSink) {
	const MOST_TRIES: u32 = 3;
	let list = SpaceRoomList::new(client.clone(), space.clone()).await;
	let mut patience = Patience::new();
	let mut tries = 0;

	loop {
		let page = load_page(&list, &events).await;
		tries = if page == Page::Lost { tries + 1 } else { 0 };
		let is_cut_short = tries == MOST_TRIES;
		let is_loading = page != Page::Last && !is_cut_short;
		if page != Page::Lost || is_cut_short {
			send_preview(&client, &space, &list, is_loading, is_cut_short, &events).await;
		}
		if !is_loading {
			return;
		}
		if page == Page::Lost {
			patience.wait().await;
		}
	}
}

async fn send_preview(client: &Client, space: &RoomId, list: &SpaceRoomList, is_loading: bool, is_cut_short: bool,
	events: &EventSink) {
	let can_join = |room: &&SpaceRoom| matches!(room.join_rule,
		Some(JoinRuleSummary::Public | JoinRuleSummary::Knock | JoinRuleSummary::KnockRestricted(_)));
	let rooms: Vec<Value> = list.rooms().await.iter().filter(|room| is_new(room)).filter(can_join)
		.map(|room| describe_room(client, room)).collect();

	events.send(json!({"event": "space-preview", "space": space.as_str(), "rooms": rooms, "is-loading": is_loading,
		"is-cut-short": is_cut_short}));
}

#[derive(PartialEq)]
enum Page {
	More,
	Last,
	/// It did not come, though it may the next time
	Lost,
}

async fn load_page(list: &SpaceRoomList, events: &EventSink) -> Page {
	if let Err(error) = list.paginate().await {
		events.log(&format!("the rooms of a space could not be listed: {error}"));
		// Only a space that the user may not see has no more to list
		let status = error.as_client_api_error().map(|answer| answer.status_code);
		let is_closed = matches!(status, Some(StatusCode::FORBIDDEN | StatusCode::NOT_FOUND));
		return if is_closed { Page::Last } else { Page::Lost };
	}

	if has_ended(list) { Page::Last } else { Page::More }
}

fn has_ended(list: &SpaceRoomList) -> bool {
	list.pagination_state() == SpaceRoomListPaginationState::Idle { end_reached: true }
}

async fn load_whole_list(list: Arc<SpaceRoomList>, events: &EventSink) {
	let mut patience = Patience::new();
	loop {
		match load_page(&list, events).await {
			Page::More => {}
			Page::Last => return,
			Page::Lost => patience.wait().await,
		}
	}
}

/// The joinable rooms of the spaces listed so far as they were last described, which stand in for those that the server
/// has yet to list again
pub type KnownRooms = Arc<Mutex<HashMap<OwnedRoomId, Value>>>;

/// The rooms of a space once the server listed all of them, which the store keeps, since a server can take minutes to list
/// them again after a restart
#[derive(Clone, Default, Deserialize, PartialEq, Serialize)]
struct KeptSpace {
	order: Vec<OwnedRoomId>,
	joinable: BTreeMap<OwnedRoomId, Value>,
}

impl KeptSpace {
	fn name(space: &RoomId) -> Vec<u8> {
		format!("crimson.space.{space}").into_bytes()
	}

	async fn load(client: &Client, space: &RoomId, events: &EventSink) -> Option<Self> {
		match client.state_store().get_custom_value(&Self::name(space)).await {
			Ok(kept) => kept.and_then(|kept| serde_json::from_slice(&kept).ok()),
			Err(error) => {
				events.log(&format!("the kept rooms of a space could not be read: {error}"));
				None
			}
		}
	}

	async fn save(&self, client: &Client, space: &RoomId, events: &EventSink) {
		let kept = serde_json::to_vec(self).unwrap_or_default();
		if let Err(error) = client.state_store().set_custom_value_no_read(&Self::name(space), kept).await {
			events.log(&format!("the rooms of a space could not be kept: {error}"));
		}
	}
}

/// A space with the spaces below it, whose rooms keep their places in the order they were found
struct SpaceTree {
	space: OwnedRoomId,
	lists: Vec<Arc<SpaceRoomList>>,
	order: Vec<OwnedRoomId>,
	known: KnownRooms,
	/// The last event about it
	sent: Value,
}

impl SpaceTree {
	/// Starts with the rooms from last time
	fn new(space: OwnedRoomId, order: Option<Vec<OwnedRoomId>>, kept: KeptSpace, known: KnownRooms) -> Self {
		let mut rooms = known.lock().unwrap();
		for (id, room) in kept.joinable {
			rooms.entry(id).or_insert(room);
		}
		drop(rooms);

		Self { space, lists: Vec::new(), order: order.unwrap_or(kept.order), known, sent: Value::Null }
	}

	/// The rooms the server listed so far, once each, which join the order
	async fn collect_rooms(&mut self) -> HashMap<OwnedRoomId, SpaceRoom> {
		let mut placed: HashSet<OwnedRoomId> = self.order.iter().cloned().collect();
		let mut found = HashMap::new();

		for list in &self.lists {
			for room in list.rooms().await {
				if placed.insert(room.room_id.clone()) {
					self.order.push(room.room_id.clone());
				}
				found.entry(room.room_id.clone()).or_insert(room);
			}
		}
		found
	}

	/// The rooms the user can join, with those from last time in their places while the server still lists the space
	fn describe_joinable_rooms(&self, client: &Client, found: &HashMap<OwnedRoomId, SpaceRoom>) -> Vec<Value> {
		let mut known = self.known.lock().unwrap();
		let mut rooms = Vec::new();

		for id in &self.order {
			if let Some(room) = found.get(id) {
				match describe_joinable(client, room) {
					Some(described) => known.insert(id.clone(), described),
					None => known.remove(id),
				};
			}
			let is_left = client.get_room(id).is_none_or(|room| room.state() == RoomState::Left);
			rooms.extend(known.get(id).filter(|_| is_left).cloned());
		}
		rooms
	}

	/// The chat list shows the joined rooms of the whole tree
	fn show_joined_rooms(&self, room_filter: &watch::Sender<RoomFilter>) {
		room_filter.send_if_modified(|filter| {
			let is_changed = filter.space_trees.get(&self.space) != Some(&self.order);
			filter.space_trees.insert(self.space.clone(), self.order.clone());
			is_changed && filter.picked == PickedList::Space(self.space.clone())
		});
	}

	/// Shows what the server listed so far, with what is known from last time. Each message in one of the rooms counts as
	/// a change to it, so nothing goes out when nothing else changed
	fn show(&mut self, client: &Client, found: &HashMap<OwnedRoomId, SpaceRoom>, is_loading: bool,
		room_filter: &watch::Sender<RoomFilter>, events: &EventSink) {
		self.show_joined_rooms(room_filter);
		let rooms = self.describe_joinable_rooms(client, found);
		let event = json!({"event": "space-rooms", "space": self.space.as_str(), "rooms": rooms, "is-loading": is_loading});

		if event != self.sent {
			events.send(event.clone());
			self.sent = event;
		}
	}

	fn describe_kept(&self) -> KeptSpace {
		let known = self.known.lock().unwrap();
		let joinable = self.order.iter().filter_map(|id| Some((id.clone(), known.get(id)?.clone()))).collect();

		KeptSpace { order: self.order.clone(), joinable }
	}
}

/// The rooms of the space and of the spaces below it that the user is not in yet, as each page of them comes, and again
/// each time the user joins or leaves one, until the worker replaces this task with the next space. Those kept from last
/// time show at once, and then the user waits for nothing
pub async fn follow_joinable_rooms(client: Client, space: OwnedRoomId, room_filter: watch::Sender<RoomFilter>,
	known: KnownRooms, events: EventSink) {
	const MOST_AT_ONCE: usize = 4;
	let mut kept = KeptSpace::load(&client, &space, &events).await;
	let is_known = kept.is_some();
	let order = room_filter.borrow().space_trees.get(&space).cloned();
	let mut tree = SpaceTree::new(space.clone(), order, kept.clone().unwrap_or_default(), known);
	if is_known {
		tree.show(&client, &HashMap::new(), false, &room_filter, &events);
	}
	// Each space is listed once, since a space may hold itself
	let mut seen = HashSet::from([space.clone()]);
	let mut waiting = VecDeque::from([space]);
	let mut loading = FuturesUnordered::new();
	let mut changes = SelectAll::new();

	loop {
		while loading.len() < MOST_AT_ONCE && let Some(space) = waiting.pop_front() {
			let list = Arc::new(SpaceRoomList::new(client.clone(), space).await);
			changes.push(list.subscribe_to_room_updates().await.1);
			loading.push(load_whole_list(list.clone(), &events));
			tree.lists.push(list);
		}
		tokio::select! {
			Some(()) = loading.next() => {}
			Some(_) = changes.next() => {}
			else => return,
		}
		let found = tree.collect_rooms().await;
		let below = tree.order.iter().filter_map(|id| found.get(id)).filter(|room| room.room_type == Some(RoomType::Space));
		waiting.extend(below.filter(|room| seen.insert(room.room_id.clone())).map(|room| room.room_id.clone()));
		let is_loading = !loading.is_empty() || !waiting.is_empty();
		if !is_loading {
			tree.order.retain(|id| found.contains_key(id));
		}
		tree.show(&client, &found, is_loading && !is_known, &room_filter, &events);
		let listed = (!is_loading).then(|| tree.describe_kept());
		if let Some(listed) = listed.filter(|listed| kept.as_ref() != Some(listed)) {
			listed.save(&client, &tree.space, &events).await;
			kept = Some(listed);
		}
	}
}
