//! Saved Messages: a chat with only the user in it, to keep things for later. Matrix has no such chat of its own, so the
//! account data names the room, which makes it the same one on every device, whatever its name becomes. The room is made
//! when the user first opens it, and until then a row without an ID stands for it in the lists of chats.

use std::sync::{LazyLock, atomic::{AtomicBool, Ordering}};

use matrix_sdk::{
	Client, Room, RoomDisplayName, RoomState,
	ruma::{
		OwnedMxcUri, OwnedRoomId,
		api::client::room::create_room::v3::{Request, RoomPreset},
		events::{
			GlobalAccountDataEvent, InitialStateEvent, macros::EventContent,
			room::encryption::RoomEncryptionEventContent,
		},
	},
};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use tokio::sync::{Mutex, RwLock, watch};

use crate::{events::EventSink, patience::is_final, texts::{gettext, marked}};

pub const NAME: &str = marked("Saved Messages");
pub const DESCRIPTION: &str = marked("Your own saved messages");
pub const PICTURE: &[u8] = include_bytes!("../assets/saved-messages.png");
/// Asks for the picture where no server has it yet
pub const PICTURE_REQUEST: &str = "saved-messages";

#[derive(Clone, Debug, Deserialize, Serialize, EventContent)]
#[ruma_event(type = "io.github.CrimsonOrg.saved_messages", kind = GlobalAccountData)]
struct SavedMessagesEventContent {
	room_id: OwnedRoomId,
}

/// Whether the pin and the picture of a chat that this device just made are still on their way
static IS_BARE: AtomicBool = AtomicBool::new(false);
/// Where the server has the picture that this device gave the chat, which is there at once without loading it back
static UPLOADED: RwLock<Option<OwnedMxcUri>> = RwLock::const_new(None);

/// The room that this device just made or heard of, which it knows before the store does
fn named() -> &'static watch::Sender<Option<OwnedRoomId>> {
	static NAMED: LazyLock<watch::Sender<Option<OwnedRoomId>>> = LazyLock::new(Default::default);
	&NAMED
}

/// Tells each time the account names another room
pub fn follow_changes() -> watch::Receiver<Option<OwnedRoomId>> {
	named().subscribe()
}

/// Hears of the room that another device made
pub fn follow_account(client: &Client) {
	client.add_event_handler(async |event: GlobalAccountDataEvent<SavedMessagesEventContent>| {
		named().send_replace(Some(event.content.room_id));
	});
}

/// The chat as far as this device knows, without asking the server
pub async fn find(client: &Client) -> Option<Room> {
	let newest = named().borrow().as_deref().and_then(|id| client.get_room(id));
	let room = match newest {
		Some(room) => room,
		None => {
			let content = client.account().account_data::<SavedMessagesEventContent>().await.ok()??;
			client.get_room(&content.deserialize().ok()?.room_id)?
		}
	};

	(room.state() == RoomState::Joined).then_some(room)
}

pub async fn is_saved(room: &Room) -> bool {
	find(&room.client()).await.is_some_and(|saved| saved.room_id() == room.room_id())
}

/// The row that stands for the chat until the user opens it
pub fn describe_unused() -> Value {
	json!({"id": "", "name": gettext(NAME), "preview": gettext(DESCRIPTION), "avatar": PICTURE_REQUEST,
		"is-favourite": true, "is-saved": true, "members": 1})
}

/// The row of the chat, which looks like the one that stood for it from the start, while its parts arrive one by one
pub async fn dress(room: &Room, described: &mut Value) {
	if matches!(room.cached_display_name(), None | Some(RoomDisplayName::Empty)) {
		described["name"] = json!(gettext(NAME));
	}
	let url = room.avatar_url();
	if url.is_none() || url == *UPLOADED.read().await {
		described["avatar"] = json!(PICTURE_REQUEST);
	}
	if IS_BARE.load(Ordering::Relaxed) {
		described["is-favourite"] = json!(true);
	}
}

async fn set_picture(room: &Room) -> matrix_sdk::Result<()> {
	let url = room.client().media().upload(&mime::IMAGE_PNG, PICTURE.to_vec(), None).await?.content_uri;

	*UPLOADED.write().await = Some(url.clone());
	room.set_avatar_url(&url, None).await?;
	Ok(())
}

/// The chat works without its pin and its picture
async fn decorate(room: Room) {
	let _ = room.set_is_favourite(true, None).await;
	let _ = set_picture(&room).await;
	IS_BARE.store(false, Ordering::Relaxed);
}

/// The pin and the picture follow on their own, so the chat opens without waiting for them
async fn create(client: &Client) -> matrix_sdk::Result<Room> {
	let mut request = Request::new();
	request.name = Some(NAME.to_owned());
	request.topic = Some(DESCRIPTION.to_owned());
	request.preset = Some(RoomPreset::PrivateChat);
	request.initial_state = vec![
		InitialStateEvent::with_empty_state_key(RoomEncryptionEventContent::with_recommended_defaults()).to_raw_any(),
	];
	let room = client.create_room(request).await?;
	let room_id = room.room_id().to_owned();
	IS_BARE.store(true, Ordering::Relaxed);
	named().send_replace(Some(room_id.clone()));
	if let Err(error) = client.account().set_account_data(SavedMessagesEventContent { room_id }).await {
		named().send_replace(None);
		return Err(error);
	}
	tokio::spawn(decorate(room.clone()));
	Ok(room)
}

/// The chat, made now when the account has none yet. The server has the last word, since another device may have just
/// made it, and only one search runs at a time, so an impatient second click makes no second chat
pub async fn find_or_create(client: &Client) -> matrix_sdk::Result<Room> {
	static SEARCH: Mutex<()> = Mutex::const_new(());

	if let Some(room) = find(client).await {
		return Ok(room);
	}
	let _search = SEARCH.lock().await;
	let Some(content) = client.account().fetch_account_data_static::<SavedMessagesEventContent>().await? else {
		return create(client).await;
	};
	// This also gives a room that the user is in and this device has not heard of yet
	match client.join_room_by_id(&content.deserialize()?.room_id).await {
		Err(error) if is_final(&error) => create(client).await,
		joined => joined,
	}
}

/// Answers with a "chat-found" event
pub async fn open(client: Client, events: EventSink) {
	const REQUEST: &str = "saved-messages";

	match find_or_create(&client).await {
		Ok(room) => events.send(json!({"event": "chat-found", "request": REQUEST, "room": room.room_id().as_str()})),
		Err(error) => {
			let message = events.plain(gettext("Saved Messages could not be opened."), error);
			events.send(json!({"event": "chat-found", "request": REQUEST, "message": message}));
		}
	}
}
