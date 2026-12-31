//! My Stickers and My Emoji: packs of the user's own in Saved Messages, so every device has them, and other apps too,
//! since the account turns them on everywhere

use std::{
	collections::BTreeMap,
	fmt::Display,
	io::Cursor,
	path::Path,
	sync::{Arc, MutexGuard, PoisonError},
};

use futures_util::{StreamExt, pin_mut};
use glib::Bytes;
use image::{ImageReader, ImageResult};
use matrix_sdk::{
	Client, Room,
	media::{MediaFormat, MediaRequestParameters, store::IgnoreMediaRetentionPolicy},
	ruma::{
		EventId, MilliSecondsSinceUnixEpoch, MxcUri, OwnedMxcUri, UInt,
		api::client::state::get_state_events::v3::Request as StateRequest,
		events::{
			AnyStateEvent, StateEvent, SyncStateEvent,
			room::{ImageInfo, MediaSource, image_pack::{ImagePackImage, PackUsage, RoomImagePackEventContent}},
			sticker::{StickerEventContent, StickerMediaSource},
		},
	},
};
use matrix_sdk_ui::Timeline;
use serde_json::{Value, json};
use tokio::sync::Mutex;

use crate::{
	animation::Animation,
	events::EventSink,
	markup::find_emoji_code,
	media::{describe_emoji, describe_thumbnail, describe_tile, find_emoji_address},
	packs::{RoomPacks, describe_packs, find_sticker, is_for, make_sticker, read_room_packs, set_everywhere},
	saved,
	shrink::{Drawing, draw},
	texts::{gettext, marked},
	timeline::find_words,
};

const NAME: &str = "My Stickers";
pub const EMOJI_NAME: &str = marked("My Emoji");

/// The user's own packs of one kind
async fn read_packs(client: &Client, usage: PackUsage) -> RoomPacks {
	let mut packs = match saved::find(client).await {
		Some(room) => read_room_packs(&room).await,
		None => RoomPacks::new(),
	};

	packs.retain(|_, pack| is_for(pack, &usage));
	packs
}

/// The packs as the server has them, which a change starts from, since the sync may still bring the last one
async fn fetch_packs(room: &Room) -> matrix_sdk::Result<RoomPacks> {
	let state = room.client().send(StateRequest::new(room.room_id().to_owned())).await?.room_state;

	Ok(state.iter().filter_map(|event| match event.deserialize().ok()? {
		AnyStateEvent::RoomImagePack(StateEvent::Original(event)) => Some((event.state_key, event.content)),
		_ => None,
	}).collect())
}

/// The stickers on their way to the server, and those that the sync has yet to bring back, by their codes
static ADDING: std::sync::Mutex<BTreeMap<String, Value>> = std::sync::Mutex::new(BTreeMap::new());

fn adding() -> MutexGuard<'static, BTreeMap<String, Value>> {
	ADDING.lock().unwrap_or_else(PoisonError::into_inner)
}

/// Sends every sticker in a "stickers" event, the newest first
async fn send_stickers(client: &Client, events: &EventSink) {
	let mut stickers: BTreeMap<String, Value> = BTreeMap::new();
	for (code, image) in read_packs(client, PackUsage::Sticker).await.into_values().flat_map(|pack| pack.images) {
		let sticker = describe_tile(&code, image.body.as_ref().unwrap_or(&code), &describe_emoji(image.url.as_str()), false);
		stickers.insert(code, sticker);
	}
	{
		let mut adding = adding();
		adding.retain(|code, _| !stickers.contains_key(code));
		stickers.extend(adding.clone());
	}
	events.send(json!({"event": "stickers", "stickers": stickers.into_values().rev().collect::<Vec<_>>()}));
}

pub async fn follow_stickers(client: Client, events: EventSink) {
	let changes = client.observe_events::<SyncStateEvent<RoomImagePackEventContent>, Room>();
	let changes = changes.subscribe();

	adding().clear();
	send_stickers(&client, &events).await;
	pin_mut!(changes);
	while let Some((_, room)) = changes.next().await {
		if saved::is_saved(&room).await {
			send_stickers(&client, &events).await;
		}
	}
}

/// Servers refuse an event over 64 KiB, so a full pack is followed by another
fn has_room(pack: &RoomImagePackEventContent) -> bool {
	const LARGEST: usize = 48 * 1024;

	serde_json::to_string(pack).is_ok_and(|text| text.len() < LARGEST)
}

fn new_pack(usage: &PackUsage) -> RoomImagePackEventContent {
	let name = if *usage == PackUsage::Emoticon { EMOJI_NAME } else { NAME };
	let mut pack = RoomImagePackEventContent::default();

	pack.pack.display_name = Some(name.to_owned());
	pack.pack.usage.insert(usage.clone());
	pack
}

/// One change at a time, since each writes a whole pack
static CHANGING: Mutex<()> = Mutex::const_new(());

fn has_picture<'a>(packs: impl IntoIterator<Item = &'a RoomImagePackEventContent>, url: &MxcUri) -> bool {
	packs.into_iter().flat_map(|pack| pack.images.values()).any(|image| image.url == url)
}

/// Emoji from different packs may share a short name, so a later one gets a number too
fn find_free_code(packs: &RoomPacks, code: &str) -> String {
	let is_taken = |code: &str| packs.values().any(|pack| pack.images.contains_key(code));
	let mut free = code.to_owned();
	let mut number = 1;

	while is_taken(&free) {
		number += 1;
		free = format!("{code}_{number}");
	}
	free
}

/// Puts the picture in the first pack of its kind with room for it, unless one has it already
async fn save(client: &Client, usage: PackUsage, code: &str, image: ImagePackImage) -> matrix_sdk::Result<()> {
	let _changing = CHANGING.lock().await;
	let room = saved::find_or_create(client).await?;
	let mut packs = fetch_packs(&room).await?;
	if has_picture(packs.values().filter(|pack| is_for(pack, &usage)), &image.url) {
		adding().remove(code);
		return Ok(());
	}
	let mut number = 0;
	let mut key = String::new();
	while packs.get(&key).is_some_and(|pack| !is_for(pack, &usage) || !has_room(pack)) {
		number += 1;
		key = number.to_string();
	}
	let code = find_free_code(&packs, code);
	let mut pack = packs.remove(&key).unwrap_or_else(|| new_pack(&usage));

	pack.images.insert(code, image);
	room.send_state_event_for_key(&key, pack).await?;
	// Other apps only offer a pack outside its room once the account says so
	set_everywhere(client, room.room_id().to_owned(), &key, true).await
}

/// The time in it sorts a sticker before the older ones
fn make_code() -> String {
	format!("sticker_{}", MilliSecondsSinceUnixEpoch::now().get())
}

async fn show_adding(client: &Client, code: &str, name: &str, picture: &str, events: &EventSink) {
	adding().insert(code.to_owned(), describe_tile(code, name, picture, true));
	send_stickers(client, events).await;
}

async fn give_up(client: &Client, code: &str, message: String, error: impl Display, events: &EventSink) {
	adding().remove(code);
	events.notice_failure(message, error);
	send_stickers(client, events).await;
}

/// Shows the sticker as added, or takes it away with a notice when that failed
async fn finish(client: &Client, code: &str, result: matrix_sdk::Result<()>, events: &EventSink) {
	if let Err(error) = result {
		return give_up(client, code, gettext("The sticker could not be added."), error, events).await;
	}
	if let Some(sticker) = adding().get_mut(code) {
		sticker["is-adding"] = json!(false);
	}
	send_stickers(client, events).await;
}

fn whole(source: MediaSource) -> MediaRequestParameters {
	MediaRequestParameters { source, format: MediaFormat::File }
}

/// Keeps a picture as if the server had sent it, so it shows without a download
async fn cache(client: &Client, url: OwnedMxcUri, bytes: Vec<u8>) -> matrix_sdk::Result<()> {
	let request = whole(MediaSource::Plain(url));

	client.media_store().lock().await?.add_media_content(&request, bytes, IgnoreMediaRetentionPolicy::No).await?;
	Ok(())
}

fn describe(drawing: &Drawing) -> ImageInfo {
	let mut info = ImageInfo::new();

	info.width = Some(drawing.width.into());
	info.height = Some(drawing.height.into());
	info.mimetype = Some(drawing.format.to_mime_type().to_owned());
	info.size = UInt::new(drawing.bytes.len() as u64);
	info
}

/// A picture that moves stays as it is
fn make_drawing(bytes: Vec<u8>) -> ImageResult<Drawing> {
	const LONGEST_SIDE: u32 = 512;
	let shared = Bytes::from_owned(bytes);
	let reader = ImageReader::new(Cursor::new(shared.clone())).with_guessed_format()?;

	if let (Some(format), Some(_)) = (reader.format(), Animation::open(shared.clone())) {
		let (width, height) = reader.into_dimensions()?;
		return Ok(Drawing { bytes: shared.to_vec(), format, width, height });
	}
	draw(&shared, LONGEST_SIDE)
}

fn read_drawing(path: &Path) -> Result<Drawing, String> {
	let bytes = std::fs::read(path).map_err(|error| error.to_string())?;

	make_drawing(bytes).map_err(|error| error.to_string())
}

async fn upload(client: &Client, mime: &str, bytes: Vec<u8>) -> matrix_sdk::Result<OwnedMxcUri> {
	let mime = mime.parse().unwrap_or(mime::APPLICATION_OCTET_STREAM);
	let url = client.media().upload(&mime, bytes.clone(), None).await?.content_uri;

	cache(client, url.clone(), bytes).await?;
	Ok(url)
}

/// Uploads the picture while it shows from an address that only this computer knows
async fn add_drawing(client: &Client, code: &str, name: &str, drawing: Drawing, events: &EventSink) -> matrix_sdk::Result<()> {
	let local = OwnedMxcUri::from(format!("mxc://sticker.invalid/{code}"));
	cache(client, local.clone(), drawing.bytes.clone()).await?;
	show_adding(client, code, name, &describe_emoji(local.as_str()), events).await;

	let info = describe(&drawing);
	let uploaded = upload(client, drawing.format.to_mime_type(), drawing.bytes).await;
	client.media().remove_media_content(&whole(MediaSource::Plain(local))).await?;

	let mut image = ImagePackImage::new(uploaded?);
	image.body = Some(name.to_owned());
	image.info = Some(info);
	save(client, PackUsage::Sticker, code, image).await
}

/// Makes a sticker of a picture on this computer, which its file name names
pub async fn add_file(client: Client, path: String, events: EventSink) {
	let code = make_code();
	let name = Path::new(&path).file_stem().map(|name| name.to_string_lossy().into_owned()).unwrap_or_default();
	show_adding(&client, &code, &name, "", &events).await;
	let read = tokio::task::spawn_blocking(move || read_drawing(Path::new(&path))).await;

	match read.map_err(|error| error.to_string()).flatten() {
		Ok(drawing) => {
			let added = add_drawing(&client, &code, &name, drawing, &events).await;
			finish(&client, &code, added, &events).await;
		}
		Err(error) => give_up(&client, &code, gettext("This picture cannot be a sticker."), error, &events).await,
	}
}

/// Packs only hold open files, so one that came encrypted is uploaded again
async fn open_up(client: &Client, sticker: &StickerEventContent) -> matrix_sdk::Result<OwnedMxcUri> {
	let source = match &sticker.source {
		StickerMediaSource::Plain(url) => return Ok(url.clone()),
		source => MediaSource::from(source.clone()),
	};
	let bytes = client.media().get_media_content(&whole(source), true).await?;

	upload(client, sticker.info.mimetype.as_deref().unwrap_or_default(), bytes).await
}

async fn add_open(client: &Client, code: &str, sticker: &StickerEventContent) -> matrix_sdk::Result<()> {
	let mut image = ImagePackImage::new(open_up(client, sticker).await?);
	let mut info = sticker.info.clone();

	// The preview of an encrypted sticker is encrypted too
	info.thumbnail_info = None;
	info.thumbnail_source = None;
	image.body = Some(sticker.body.clone());
	image.info = Some(info);
	save(client, PackUsage::Sticker, code, image).await
}

/// Adds the sticker of a message in the chat, and tells so at once, since it already shows among the others
pub async fn add_sent(timeline: Arc<Timeline>, event_id: String, events: EventSink) {
	let Ok(event_id) = EventId::parse(&event_id) else { return };
	let item = timeline.item_by_event_id(&event_id).await;
	let Some(sticker) = item.as_ref().and_then(|item| item.content().as_sticker()).map(|sticker| sticker.content()) else {
		return events.log("a sticker to add is no longer loaded");
	};
	let client = timeline.room().client();
	if let StickerMediaSource::Plain(url) = &sticker.source
		&& has_picture(read_packs(&client, PackUsage::Sticker).await.values(), url)
	{
		return events.notice(gettext("This sticker is already in My Stickers."));
	}
	let code = make_code();
	let picture = describe_thumbnail(&MediaSource::from(sticker.source.clone()));

	show_adding(&client, &code, &sticker.body, &picture, &events).await;
	events.notice(gettext("Added to My Stickers"));
	let added = add_open(&client, &code, sticker).await;
	finish(&client, &code, added, &events).await;
}

/// Matrix takes only these letters in a short name
fn make_emoji_code(written: &str) -> String {
	const LONGEST: usize = 90;

	written.chars().take(LONGEST).map(|letter| match letter {
		'a'..='z' | 'A'..='Z' | '0'..='9' | '-' | '_' => letter,
		_ => '_',
	}).collect()
}

/// Adds the custom emoji of a message in the chat that shows the picture, under the short name that it has there
pub async fn add_sent_emoji(timeline: Arc<Timeline>, event_id: String, picture: String, events: EventSink) {
	let Some((event_id, url)) = EventId::parse(&event_id).ok().zip(find_emoji_address(&picture)) else { return };
	let item = timeline.item_by_event_id(&event_id).await;
	let html = item.as_ref().and_then(|item| item.content().as_message()).and_then(|message| find_words(message.msgtype()).1);
	let Some(code) = html.and_then(|html| find_emoji_code(html, url.as_str())) else {
		return events.log("an emoji to add is no longer loaded");
	};
	let client = timeline.room().client();
	if has_picture(read_packs(&client, PackUsage::Emoticon).await.values(), &url) {
		return events.notice(gettext("This emoji is already in My Emoji."));
	}

	events.notice(gettext("Added to My Emoji"));
	if let Err(error) = save(&client, PackUsage::Emoticon, &make_emoji_code(&code), ImagePackImage::new(url)).await {
		events.notice_failure(gettext("The emoji could not be added."), error);
	}
}

async fn take_out(client: &Client, code: &str) -> matrix_sdk::Result<()> {
	adding().remove(code);
	let _changing = CHANGING.lock().await;
	let Some(room) = saved::find(client).await else { return Ok(()) };

	for (key, mut pack) in fetch_packs(&room).await? {
		if pack.images.remove(code).is_some() {
			room.send_state_event_for_key(&key, pack).await?;
		}
	}
	Ok(())
}

/// The app takes the sticker away at once, so it gets all of them again when that failed
pub async fn remove(client: Client, code: String, events: EventSink) {
	if let Err(error) = take_out(&client, &code).await {
		events.notice_failure(gettext("The sticker could not be removed."), error);
		send_stickers(&client, &events).await;
	}
}

/// Takes the emoji that this text stands for out of My Emoji. The app does so at once, so it gets the packs of the chat
/// again when that failed
pub async fn remove_emoji(chat: Room, text: String, open: i64, events: EventSink) {
	if let Err(error) = take_out(&chat.client(), text.trim_matches(':')).await {
		events.notice_failure(gettext("The emoji could not be removed."), error);
		events.send(describe_packs(&chat, open).await);
	}
}

/// The message that sends the sticker, which can also be of a pack of the chat
pub async fn find(client: &Client, code: &str) -> Option<StickerEventContent> {
	if let Some(sticker) = find_sticker(client, code).await {
		return Some(sticker);
	}
	let image = read_packs(client, PackUsage::Sticker).await.into_values().find_map(|mut pack| pack.images.remove(code))?;

	Some(make_sticker(code, image))
}
