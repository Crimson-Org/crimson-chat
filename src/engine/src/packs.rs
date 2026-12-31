//! The packs of stickers and custom emoji to pick from in a chat: the user's own emoji, those the account turned on
//! everywhere, those of the chat, and those of the spaces that hold it

use std::collections::{BTreeMap, HashSet};

use futures_util::{StreamExt, pin_mut, stream::select};
use matrix_sdk::{
	Client, Room, RoomState,
	deserialized_responses::SyncOrStrippedState,
	ruma::{
		OwnedMxcUri, OwnedRoomId, RoomId,
		events::{
			GlobalAccountDataEvent, SyncStateEvent,
			image_pack::rooms::{ImagePackRoomsEventContent, RoomImagePackMeta},
			room::image_pack::{ImagePackImage, PackUsage, RoomImagePackEventContent},
			sticker::StickerEventContent,
		},
	},
};
use serde_json::{Value, json};
use tokio::sync::Mutex;

use crate::{
	events::EventSink,
	media::{describe_avatar, describe_emoji, describe_tile},
	room_names::describe_name,
	saved,
	spaces::holds_room,
	stickers::EMOJI_NAME,
	texts::gettext,
};

/// The packs of one room by their state keys
pub type RoomPacks = BTreeMap<String, RoomImagePackEventContent>;

struct Pack {
	room: Room,
	key: String,
	content: RoomImagePackEventContent,
	is_everywhere: bool,
	/// My Emoji, which the user fills one by one
	is_own: bool,
}

/// A custom emoji of a pack, and the text that stands for it while the user writes
pub struct CustomEmoji {
	pub text: String,
	pub code: String,
	pub name: String,
	pub url: OwnedMxcUri,
}

/// The packs of the room as far as this device knows, without asking the server
pub async fn read_room_packs(room: &Room) -> RoomPacks {
	let events = room.get_state_events_static::<RoomImagePackEventContent>().await.unwrap_or_default();

	events.iter().filter_map(|event| match event.deserialize().ok()? {
		SyncOrStrippedState::Sync(SyncStateEvent::Original(event)) => Some((event.state_key, event.content)),
		_ => None,
	}).collect()
}

/// A pack that does not say what it is for is for everything
pub fn is_for(pack: &RoomImagePackEventContent, usage: &PackUsage) -> bool {
	pack.pack.usage.is_empty() || pack.pack.usage.contains(usage)
}

/// The chat, then every space of the user that holds it, the nearest first
async fn find_holders(room: &Room) -> Vec<Room> {
	let spaces = room.client().joined_space_rooms();
	let mut known = HashSet::from([room.room_id().to_owned()]);
	let mut holders = vec![room.clone()];
	let mut next = 0;

	while let Some(held) = holders.get(next).map(|room| room.room_id().to_owned()) {
		for space in &spaces {
			if !known.contains(space.room_id()) && holds_room(space, &held).await {
				known.insert(space.room_id().to_owned());
				holders.push(space.clone());
			}
		}
		next += 1;
	}
	holders
}

/// My Emoji, and then the others in the order that the Matrix specification gives them. My Stickers are not among them,
/// since they have a place of their own in the app
async fn find_packs(room: &Room) -> Vec<Pack> {
	let client = room.client();
	let saved = saved::find(&client).await.map(|room| room.room_id().to_owned());
	let everywhere = client.account().account_data::<ImagePackRoomsEventContent>().await.ok().flatten();
	let everywhere = everywhere.and_then(|content| content.deserialize().ok()).unwrap_or_default().rooms;
	let turned_on = everywhere.keys().filter_map(|id| client.get_room(id)).filter(|room| room.state() == RoomState::Joined);
	let mut packs = Vec::new();

	for (rooms, is_everywhere) in [(turned_on.collect(), true), (find_holders(room).await, false)] {
		let rooms: Vec<Room> = rooms;
		for room in rooms {
			let is_own = saved.as_deref() == Some(room.room_id());
			for (key, content) in read_room_packs(&room).await {
				let is_turned_on = everywhere.get(room.room_id()).is_some_and(|keys| keys.contains_key(&key));
				let is_offered = !content.images.is_empty() && (!is_own || is_for(&content, &PackUsage::Emoticon));
				if is_offered && is_turned_on == is_everywhere {
					packs.push(Pack { room: room.clone(), key, content, is_everywhere, is_own });
				}
			}
		}
	}
	packs.sort_by_key(|pack| !pack.is_own);
	packs
}

impl Pack {
	async fn find_name(&self) -> String {
		match &self.content.pack.display_name {
			_ if self.is_own => gettext(EMOJI_NAME),
			Some(name) => name.clone(),
			None => self.room.display_name().await.map(describe_name).unwrap_or_default(),
		}
	}

	/// The picture of the room would be the same for each of its packs
	fn find_icon(&self) -> String {
		let first = || self.content.images.values().next().map(|image| &image.url);

		describe_avatar(self.content.pack.avatar_url.as_ref().or_else(first).map(|url| &**url))
	}

	/// The code names the sticker among those of every pack
	fn describe_sticker(&self, code: &str, image: &ImagePackImage) -> Value {
		let code_in_pack = json!([self.room.room_id(), self.key, code]).to_string();

		describe_tile(&code_in_pack, image.body.as_deref().unwrap_or(code), &describe_emoji(image.url.as_str()), false)
	}

	fn describe_stickers(&self) -> Vec<Value> {
		if self.is_own || !is_for(&self.content, &PackUsage::Sticker) {
			return Vec::new();
		}
		self.content.images.iter().map(|(code, image)| self.describe_sticker(code, image)).collect()
	}
}

/// The emoji of each pack. Those that share a code get a number too, so each text stands for one emoji
fn name_emoji(packs: &[Pack]) -> Vec<Vec<CustomEmoji>> {
	let mut taken = HashSet::new();
	let mut named = Vec::with_capacity(packs.len());

	for pack in packs {
		let mut emoji = Vec::new();
		for (code, image) in pack.content.images.iter().filter(|_| is_for(&pack.content, &PackUsage::Emoticon)) {
			let mut text = format!(":{code}:");
			let mut number = 1;
			while !taken.insert(text.clone()) {
				number += 1;
				text = format!(":{code}/{number}:");
			}
			let name = image.body.as_ref().unwrap_or(code).clone();
			emoji.push(CustomEmoji { text, code: code.clone(), name, url: image.url.clone() });
		}
		named.push(emoji);
	}
	named
}

/// Every custom emoji that the user can write in the chat
pub async fn find_emoji(room: &Room) -> Vec<CustomEmoji> {
	name_emoji(&find_packs(room).await).into_iter().flatten().collect()
}

/// The "packs" event of the open chat
pub async fn describe_packs(room: &Room, open: i64) -> Value {
	let packs = find_packs(room).await;
	let mut described = Vec::with_capacity(packs.len());

	for (pack, emoji) in packs.iter().zip(name_emoji(&packs)) {
		let emoji: Vec<Value> = emoji.iter().map(|emoji| {
			describe_tile(&emoji.text, &emoji.name, &describe_emoji(emoji.url.as_str()), false)
		}).collect();
		described.push(json!({"room": pack.room.room_id(), "key": pack.key, "name": pack.find_name().await,
			"icon": pack.find_icon(), "is-everywhere": pack.is_everywhere, "is-own": pack.is_own, "emoji": emoji,
			"stickers": pack.describe_stickers()}));
	}
	json!({"event": "packs", "open": open, "packs": described})
}

/// Sends the packs of the open chat in a "packs" event, and again when they change
pub async fn follow_packs(room: Room, open: i64, events: EventSink) {
	let client = room.client();
	let contents = client.observe_events::<SyncStateEvent<RoomImagePackEventContent>, ()>();
	let choices = client.observe_events::<GlobalAccountDataEvent<ImagePackRoomsEventContent>, ()>();
	let changes = select(contents.subscribe().map(drop), choices.subscribe().map(drop));
	let mut sent = describe_packs(&room, open).await;

	events.send(sent.clone());
	pin_mut!(changes);
	while changes.next().await.is_some() {
		let packs = describe_packs(&room, open).await;
		if packs != sent {
			events.send(packs.clone());
			sent = packs;
		}
	}
}

/// Tells the account whether to offer the pack in every chat, which other apps follow too
pub async fn set_everywhere(client: &Client, room: OwnedRoomId, key: &str, is_everywhere: bool) -> matrix_sdk::Result<()> {
	/// One change at a time, since each writes the whole list
	static CHANGING: Mutex<()> = Mutex::const_new(());
	let _changing = CHANGING.lock().await;
	let account = client.account();
	let mut content = match account.fetch_account_data_static::<ImagePackRoomsEventContent>().await? {
		Some(content) => content.deserialize()?,
		None => ImagePackRoomsEventContent::default(),
	};
	let keys = content.rooms.entry(room.clone()).or_default();
	let was_everywhere = keys.contains_key(key);

	if was_everywhere == is_everywhere {
		return Ok(());
	}
	if is_everywhere {
		keys.insert(key.to_owned(), RoomImagePackMeta::new());
	} else {
		keys.remove(key);
	}
	if keys.is_empty() {
		content.rooms.remove(&room);
	}
	account.set_account_data(content).await?;
	Ok(())
}

/// The app shows the choice at once, so it gets the packs of the chat again when that failed
pub async fn choose_everywhere(chat: Room, pack: (String, String), is_everywhere: bool, open: i64, events: EventSink) {
	let (room, key) = pack;
	let Ok(room) = RoomId::parse(&room) else { return };

	if let Err(error) = set_everywhere(&chat.client(), room, &key, is_everywhere).await {
		events.notice(events.explain(gettext("The change was not saved."), error));
		events.send(describe_packs(&chat, open).await);
	}
}

/// The message that sends an image of a pack
pub fn make_sticker(code: &str, image: ImagePackImage) -> StickerEventContent {
	let name = image.body.unwrap_or_else(|| code.to_owned());

	StickerEventContent::new(name, image.info.unwrap_or_default(), image.url)
}

/// The sticker that describe_sticker gave the code, or None for a code of My Stickers
pub async fn find_sticker(client: &Client, code_in_pack: &str) -> Option<StickerEventContent> {
	let (room, key, code): (OwnedRoomId, String, String) = serde_json::from_str(code_in_pack).ok()?;
	let mut pack = read_room_packs(&client.get_room(&room)?).await.remove(&key)?;

	Some(make_sticker(&code, pack.images.remove(&code)?))
}
