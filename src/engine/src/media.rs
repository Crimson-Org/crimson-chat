//! Pictures, videos and files in messages. Each message names its media by requests the SDK understands, as JSON
//! text the app hands back, so the SDK's own media store is the only cache and the app never learns Matrix sources.

use std::{
	ffi::c_char,
	fs::File,
	io::{self, BufReader},
	path::{Path, PathBuf},
	pin::pin,
	time::Duration,
};

use futures_util::{StreamExt, stream};
use glib::{Bytes, Variant, VariantDict, translate::{IntoGlib, ToGlibPtr, from_glib_none}};
use image::ImageFormat;
use matrix_sdk::{
	Client, Error, Room,
	attachment::{AttachmentConfig, AttachmentInfo, BaseAudioInfo, BaseFileInfo, BaseImageInfo, BaseVideoInfo, Thumbnail},
	media::{MediaFormat, MediaRequestParameters, MediaThumbnailSettings},
	room::reply::{EnforceThread, Reply},
	ruma::{
		EventId, MxcUri, OwnedEventId, OwnedTransactionId, TransactionId, UInt,
		events::{
			room::{
				ImageInfo, MediaSource,
				message::{
					AddMentions, AudioMessageEventContent, FormattedBody, MessageFormat, MessageType, ReplyWithinThread,
					RoomMessageEventContent, TextMessageEventContent, VideoInfo, VideoMessageEventContent,
				},
			},
			sticker::StickerEventContent,
		},
		serde::Base64,
	},
	send_queue::SendHandle,
};
use matrix_sdk_ui::timeline::TimelineItemContent;
use serde::Deserialize;
use serde_json::{Value, json};
use tokio::{io::AsyncWriteExt, sync::{Semaphore, mpsc::{UnboundedReceiver, UnboundedSender, unbounded_channel}}, time::timeout};

use crate::{
	animation::Animation,
	compose::{Words, compose_words},
	drafts::{self, About},
	emoji::count_sent,
	events::EventSink,
	gifs::{self, is_gif},
	maps,
	markup::{preview_from_html, preview_plain},
	places,
	patience::Patience,
	read_text,
	saved,
	shrink::{Drawing, is_shrinkable, shrink},
	texts::{gettext, gettext_f},
	unsent,
	variant::to_variant,
};

fn describe_request(source: &MediaSource, format: MediaFormat) -> String {
	serde_json::to_string(&MediaRequestParameters { source: source.clone(), format }).unwrap_or_default()
}

/// A picture that is small as it is. Its request says so, since it looks like one for a whole file
pub fn describe_thumbnail(source: &MediaSource) -> String {
	let mut request = json!(MediaRequestParameters { source: source.clone(), format: MediaFormat::File });
	request["is_preview"] = json!(true);
	request.to_string()
}

fn is_scaled(request: &str) -> bool {
	serde_json::from_str::<MediaRequestParameters>(request)
		.is_ok_and(|request| matches!(request.format, MediaFormat::Thumbnail(_)))
}

fn is_preview(request: &str) -> bool {
	is_gif(request)
		|| maps::read_tile(request).is_some()
		|| serde_json::from_str::<Value>(request).is_ok_and(|request| request["is_preview"] == true)
		|| is_scaled(request)
}

/// Whether the picture may move, which only the file itself shows, since servers and senders scale the first frame.
/// Senders seldom say it, so the kind of file decides. A large one moves only when the user opens it
fn may_move(info: &ImageInfo) -> bool {
	const LARGEST_SIZE: i64 = 20_000_000;
	let is_moving_kind = matches!(info.mimetype.as_deref(), Some("image/gif" | "image/webp" | "image/apng"));

	info.is_animated.unwrap_or(is_moving_kind) && (1..=LARGEST_SIZE).contains(&to_number(info.size))
}

/// A preview the server made when the file was sent, or else one the server scales now, which it can only do for a
/// file it can read. An encrypted picture without a preview shows the file itself
fn describe_preview(source: &MediaSource, info: Option<&ImageInfo>) -> String {
	// Large enough for a bubble on a sharp screen
	const PREVIEW_WIDTH: u32 = 800;
	const PREVIEW_HEIGHT: u32 = 600;
	if info.is_some_and(may_move) {
		return describe_request(source, MediaFormat::File);
	}
	match (info.and_then(|info| info.thumbnail_source.as_ref()), source) {
		(Some(thumbnail), _) => describe_thumbnail(thumbnail),
		(None, MediaSource::Plain(_)) => {
			let settings = MediaThumbnailSettings::new(UInt::from(PREVIEW_WIDTH), UInt::from(PREVIEW_HEIGHT));
			describe_request(source, MediaFormat::Thumbnail(settings))
		}
		(None, MediaSource::Encrypted(_)) => describe_request(source, MediaFormat::File),
	}
}

/// The words sent with a picture, video or file, and their formatting
pub fn find_caption(msgtype: &MessageType) -> Option<(&str, Option<&FormattedBody>)> {
	let (caption, formatted) = match msgtype {
		MessageType::Image(image) => (image.caption(), image.formatted_caption()),
		MessageType::Video(video) => (video.caption(), video.formatted_caption()),
		MessageType::Audio(audio) => (audio.caption(), audio.formatted_caption()),
		MessageType::File(file) => (file.caption(), file.formatted_caption()),
		_ => return None,
	};
	caption.map(|caption| (caption, formatted))
}

fn to_number(value: Option<UInt>) -> i64 {
	value.map_or(0, i64::from)
}

/// The kind, name, request, size in bytes, width, height and preview of a message's media
type Described<'a> = (&'static str, &'a str, String, i64, i64, i64, String);

fn describe_whole(source: &MediaSource) -> String {
	describe_request(source, MediaFormat::File)
}

/// A picture that the app gets from the web itself, whose address is its request
pub fn describe_web_picture(address: &str) -> Value {
	const NAME: &str = "GIF";

	describe_fields(("image", NAME, address.to_owned(), 0, 0, 0, address.to_owned()))
}

fn describe_fields((kind, name, file, size, width, height, preview): Described<'_>) -> Value {
	json!({
		"media-kind": kind,
		"media-name": name,
		"media-size": size,
		"media-width": width,
		"media-height": height,
		"media-preview": preview,
		"media-file": file,
	})
}

fn describe_picture<'a>(name: &'a str, source: &MediaSource, info: Option<&ImageInfo>) -> Described<'a> {
	let number = |read: fn(&ImageInfo) -> Option<UInt>| to_number(info.and_then(read));
	("image", name, describe_whole(source), number(|info| info.size), number(|info| info.width), number(|info| info.height),
		describe_preview(source, info))
}

fn describe_video(video: &VideoMessageEventContent) -> Described<'_> {
	let info = video.info.as_deref();
	let number = |read: fn(&VideoInfo) -> Option<UInt>| to_number(info.and_then(read));
	let preview = info.and_then(|info| info.thumbnail_source.as_ref())
		.map_or_else(String::new, describe_thumbnail);
	("video", video.filename(), describe_whole(&video.source), number(|info| info.size), number(|info| info.width),
		number(|info| info.height), preview)
}

pub fn describe_sticker(content: &StickerEventContent) -> Value {
	describe_fields(describe_picture(&content.body, &MediaSource::from(content.source.clone()), Some(&content.info)))
}

/// The media of a message as item fields: its kind, file name, size in bytes, width and height in pixels, the
/// request of a preview to show at once, and the request of the whole file. Messages without media give none
pub fn describe_media(content: &TimelineItemContent) -> Option<Value> {
	if let Some(sticker) = content.as_sticker() {
		return Some(describe_sticker(sticker.content()));
	}
	describe_file_of(content.as_message()?.msgtype())
}

/// The size of a file that is not on the server yet, or None for a message without one. The SDK gives such a file an
/// address on a server that cannot exist
pub fn find_waiting_size(content: &TimelineItemContent) -> Option<i64> {
	const NO_SERVER: &str = ".localhost";
	let (source, size) = match content.as_message()?.msgtype() {
		MessageType::Image(image) => (&image.source, image.info.as_ref().and_then(|info| info.size)),
		MessageType::Video(video) => (&video.source, video.info.as_ref().and_then(|info| info.size)),
		MessageType::Audio(audio) => (&audio.source, audio.info.as_ref().and_then(|info| info.size)),
		MessageType::File(file) => (&file.source, file.info.as_ref().and_then(|info| info.size)),
		_ => return None,
	};
	let address = match source {
		MediaSource::Plain(address) => address,
		MediaSource::Encrypted(file) => &file.url,
	};

	address.server_name().is_ok_and(|server| server.as_str().ends_with(NO_SERVER)).then(|| to_number(size))
}

/// Tells the app how large a file the server takes, so nobody waits for one that it refuses
pub async fn find_upload_limit(client: Client, events: EventSink) {
	let mut patience = Patience::new();

	loop {
		match client.load_or_fetch_max_upload_size().await {
			Ok(size) => return events.send(json!({"event": "upload-limit", "bytes": to_number(Some(size))})),
			// A server may keep its limit to itself
			Err(Error::Media(_)) => return,
			Err(error) => events.log(&format!("the largest upload is not known yet: {error}")),
		}
		patience.wait().await;
	}
}

/// The words that stand under the file of a message
pub fn read_words(message: &RoomMessageEventContent) -> Option<Words> {
	let (body, formatted) = find_caption(&message.msgtype)?;
	let mut words = TextMessageEventContent::plain(body);
	words.formatted = formatted.cloned();

	Some(Words { content: words, mentions: message.mentions.clone().unwrap_or_default() })
}

/// The media fields of a message with a file, or None for one without
pub fn describe_file_of(message: &MessageType) -> Option<Value> {
	let described = match message {
		MessageType::Image(image) => describe_picture(image.filename(), &image.source, image.info.as_deref()),
		MessageType::Video(video) => describe_video(video),
		MessageType::Audio(audio) => {
			let size = to_number(audio.info.as_deref().and_then(|info| info.size));
			("audio", audio.filename(), describe_whole(&audio.source), size, 0, 0, String::new())
		}
		MessageType::File(file) => {
			let size = to_number(file.info.as_deref().and_then(|info| info.size));
			("file", file.filename(), describe_whole(&file.source), size, 0, 0, String::new())
		}
		_ => return None,
	};
	let mut media = describe_fields(described);
	if let MessageType::Audio(audio) = message {
		add_sound(&mut media, audio);
	}
	Some(media)
}

/// How long a sound plays, in milliseconds, and how loud it is along the way, from 0 to 1024, as far as its sender said
fn add_sound(media: &mut Value, audio: &AudioMessageEventContent) {
	let told = audio.info.as_deref().and_then(|info| info.duration);
	let duration = told.or(audio.audio.as_ref().map(|details| details.duration)).unwrap_or_default();
	let waveform: Vec<i64> = audio.audio.iter().flat_map(|details| &details.waveform)
		.map(|loudness| i64::from(loudness.get())).collect();
	media["media-duration"] = json!(i64::try_from(duration.as_millis()).unwrap_or(0));
	media["media-waveform"] = json!(waveform);
	media["is-voice"] = json!(audio.voice.is_some());
}

/// The request of the picture of a person, a chat or a space, small enough for lists but sharp on any screen, or
/// empty when there is none. Servers crop only to tiny sizes, so the server scales it and the app crops
pub fn describe_avatar(url: Option<&MxcUri>) -> String {
	const SIDE: u32 = 160;
	let settings = MediaThumbnailSettings::new(UInt::from(SIDE), UInt::from(SIDE));

	url.filter(|url| url.is_valid())
		.map_or_else(String::new, |url| describe_request(&MediaSource::Plain(url.to_owned()), MediaFormat::Thumbnail(settings)))
}

/// The request of a custom emoji, whole since many move, or empty for an address that is none
pub fn describe_emoji(url: &str) -> String {
	let url = <&MxcUri>::from(url);

	if url.is_valid() { describe_thumbnail(&MediaSource::Plain(url.to_owned())) } else { String::new() }
}

/// A picture to pick, such as a sticker, by its code
pub fn describe_tile(code: &str, name: &str, picture: &str, is_adding: bool) -> Value {
	json!({"code": code, "name": name, "picture": picture, "whole": find_whole(picture), "is-adding": is_adding})
}

/// The request of the same file as it is, for the request of a preview
fn find_whole(preview: &str) -> String {
	serde_json::from_str::<MediaRequestParameters>(preview)
		.map_or_else(|_| preview.to_owned(), |request| describe_whole(&request.source))
}

/// Whether the request is for a picture that the server scales, which stands still. One that the server cannot scale
/// comes whole instead, and may move
///
/// # Safety
/// The request must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn picture_is_scaled(request: *const c_char) -> glib::ffi::gboolean {
	// SAFETY: passed on from the caller
	is_scaled(&unsafe { read_text(request) }).into_glib()
}

/// # Safety
/// The path must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn picture_can_shrink(path: *const c_char) -> glib::ffi::gboolean {
	// SAFETY: passed on from the caller
	let path: PathBuf = unsafe { from_glib_none(path) };
	File::open(path).is_ok_and(|file| is_shrinkable(BufReader::new(file))).into_glib()
}

/// Gives a new text, which the caller frees
///
/// # Safety
/// The request must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn picture_find_whole(request: *const c_char) -> *mut c_char {
	// SAFETY: passed on from the caller
	find_whole(&unsafe { read_text(request) }).to_glib_full()
}

/// Gives an item both sizes of its picture: the scaled one, and the whole one to look at
pub fn add_avatar(item: &mut Value, url: Option<&MxcUri>) {
	item["avatar"] = json!(describe_avatar(url));
	item["whole-avatar"] = json!(url.filter(|url| url.is_valid())
		.map_or_else(String::new, |url| describe_request(&MediaSource::Plain(url.to_owned()), MediaFormat::File)));
}

/// A server cannot scale every picture, so one it does not scale comes whole. A file that waits to be sent is asked for
/// by its path
async fn fetch(client: &Client, request: &str) -> Result<Vec<u8>, String> {
	if request == saved::PICTURE_REQUEST {
		return Ok(saved::PICTURE.to_vec());
	}
	if Path::new(request).is_absolute() {
		return tokio::fs::read(request).await.map_err(|error| error.to_string());
	}
	if is_gif(request) {
		return gifs::load(request).await;
	}
	if let Some(tile) = maps::read_tile(request) {
		return maps::load(client, tile).await;
	}
	let request: MediaRequestParameters = serde_json::from_str(request).map_err(|error| error.to_string())?;
	let media = client.media();
	let mut fetched = media.get_media_content(&request, true).await;
	if fetched.is_err() && matches!(request.format, MediaFormat::Thumbnail(_)) {
		let whole = MediaRequestParameters { source: request.source, format: MediaFormat::File };
		fetched = media.get_media_content(&whole, true).await;
	}
	fetched.map_err(|error| error.to_string())
}

/// What this device already has. When it cannot be read, it loads as if it was not there
async fn find_kept(client: &Client, request: &str) -> Option<Vec<u8>> {
	let request: MediaRequestParameters = serde_json::from_str(request).ok()?;

	client.media().get_cached_media_content(&request).await.ok().flatten()
}

/// A few load at a time, since a server turns away an app that asks for the pictures of hundreds of members at once.
/// Whole files wait among themselves, since a large one takes long. A small picture that takes long is one that the
/// server itself waits for, so it no longer keeps the others waiting, and after a minute it never comes
async fn load_in_turn(client: &Client, request: &str) -> Result<Vec<u8>, String> {
	const LONGEST_PLACE: Duration = Duration::from_secs(2);
	const LONGEST_PREVIEW: Duration = Duration::from_secs(60);
	static PREVIEWS: Semaphore = Semaphore::const_new(8);
	static FILES: Semaphore = Semaphore::const_new(4);
	let is_preview = is_preview(request);
	// The semaphores never close, so a permit always comes
	let permit = if is_preview { PREVIEWS.acquire().await } else { FILES.acquire().await };
	let mut fetching = pin!(fetch(client, request));
	if !is_preview {
		return fetching.await;
	}
	if let Ok(loaded) = timeout(LONGEST_PLACE, &mut fetching).await {
		return loaded;
	}
	drop(permit);
	timeout(LONGEST_PREVIEW, fetching).await.unwrap_or_else(|late| Err(late.to_string()))
}

/// Sends the bytes of the media with the request they answer, or a "media-failed" event, so the app can stop waiting
pub async fn load(client: Client, request: String, events: EventSink) {
	let loaded = match find_kept(&client, &request).await {
		Some(bytes) => Ok(bytes),
		None => load_in_turn(&client, &request).await,
	};
	match loaded {
		Ok(bytes) => {
			let event = VariantDict::new(Some(&to_variant(&json!({"event": "media", "request": request}))));
			event.insert_value("bytes", &Variant::array_from_fixed_array(&bytes));
			events.send_variant(&event.end());
		}
		Err(error) => {
			events.log(&format!("media did not load: {error}"));
			events.send(json!({"event": "media-failed", "request": request}));
		}
	}
}

/// Where a file goes: where the user chose, or in the folder under a name that no file there has
pub enum Target {
	File(PathBuf),
	Folder(PathBuf, String),
}

/// The names of people and chats end in no file type, so the bytes tell what their pictures are
fn read_file_type(bytes: &[u8]) -> &'static str {
	match image::guess_format(bytes) {
		Ok(ImageFormat::Png) => ".png",
		Ok(ImageFormat::Jpeg) => ".jpg",
		Ok(ImageFormat::Gif) => ".gif",
		Ok(ImageFormat::WebP) => ".webp",
		_ => "",
	}
}

/// The name as it is before and after the place for a number. What follows a dot is only a file type when it looks like
/// one, since "J. Smith" has none
fn split_name(name: &str, bytes: &[u8]) -> (String, String) {
	const LONGEST_TYPE: usize = 10;
	/// What file systems allow, less the room for a number
	const LONGEST_NAME: usize = 255 - 10;
	let name = name.replace('/', "_");
	let is_type = |end: &str| (1..=LONGEST_TYPE).contains(&end.len()) && end.chars().all(|letter| letter.is_ascii_alphanumeric());
	let (stem, file_type) = match name.rsplit_once('.') {
		Some((stem, end)) if !stem.is_empty() && is_type(end) => (stem, format!(".{end}")),
		_ => (name.as_str(), read_file_type(bytes).to_owned()),
	};
	let end = stem.floor_char_boundary(LONGEST_NAME - file_type.len());
	(stem[..end].to_owned(), file_type)
}

/// The sender names the file, so nothing in the name leads out of the folder. A file cut short, such as on a full disk,
/// does not stay
async fn write_new(folder: &Path, name: &str, bytes: &[u8]) -> io::Result<PathBuf> {
	let (stem, file_type) = split_name(name, bytes);
	let mut number = 1;
	loop {
		let count = if number == 1 { String::new() } else { format!(" ({number})") };
		let path = folder.join(format!("{stem}{count}{file_type}"));
		match tokio::fs::OpenOptions::new().write(true).create_new(true).open(&path).await {
			Ok(mut file) => {
				let written = match file.write_all(bytes).await {
					Ok(()) => file.flush().await,
					Err(error) => Err(error),
				};
				if written.is_err() {
					tokio::fs::remove_file(&path).await?;
				}
				return written.map(|()| path);
			}
			Err(error) if error.kind() == io::ErrorKind::AlreadyExists => number += 1,
			Err(error) => return Err(error),
		}
	}
}

async fn write(target: Target, bytes: &[u8]) -> io::Result<PathBuf> {
	match target {
		Target::File(path) => tokio::fs::write(&path, bytes).await.map(|()| path),
		Target::Folder(folder, name) => write_new(&folder, &name, bytes).await,
	}
}

/// Writes the whole file, and tells the user where it went
pub async fn save(client: Client, request: String, target: Target, events: EventSink) {
	let saved = match fetch(&client, &request).await {
		Ok(bytes) => write(target, &bytes).await.map_err(|error| error.to_string()),
		Err(error) => Err(error),
	};
	let message = match saved {
		Ok(path) => gettext_f("Saved to {path}", &[("path", &path.display().to_string())]),
		Err(error) => {
			events.log(&format!("saving media failed: {error}"));
			gettext("The file could not be saved.\nTry another folder.")
		}
	};
	events.notice(message);
}

/// Files to send with words under the last one, in the thread and as the answer that the IDs name. Each text is empty
/// for none, and each file is a number until the app has read it
#[derive(Debug, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub struct OutgoingFiles {
	pub room: String,
	thread: String,
	reply_to: String,
	words: String,
	pub files: Vec<i64>,
}

impl OutgoingFiles {
	/// Gives all of it back to the app, such as when the chat is gone
	pub fn give_back(self, events: &EventSink) {
		for number in self.files {
			report_left(number, false, events);
		}
		let answered = EventId::parse(&self.reply_to).ok().map(About::Answered);
		events.send(drafts::describe_returned(&self.room, &self.thread, &self.words, answered.as_ref()));
	}
}

/// Tells the app that nothing needs the file any more, or gives it back when it could not go out
fn report_left(number: i64, is_done: bool, events: &EventSink) {
	events.send(json!({"event": "file-left", "number": number, "is-done": is_done}));
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub struct OutgoingFile {
	path: String,
	mime: String,
	/// In pixels, or 0 when unknown
	width: u32,
	height: u32,
	/// In milliseconds, or 0 when unknown
	duration: u64,
	/// How loud a recorded voice message is along the way, from 0 to 1
	waveform: Option<Vec<f32>>,
	preview: Option<Preview>,
	/// It goes out exactly as it is, and otherwise a photo or screenshot may become smaller
	is_original: bool,
	/// The largest size that the server takes, or 0 when unknown
	most_bytes: u64,
}

/// A small picture that shows before the file itself is there
#[derive(Debug, Deserialize)]
struct Preview {
	data: Base64,
	mime: String,
	width: u32,
	height: u32,
}

impl Preview {
	fn into_thumbnail(self) -> Option<Thumbnail> {
		let data = self.data.into_inner();
		let size = UInt::new(data.len() as u64)?;

		Some(Thumbnail { content_type: self.mime.parse().ok()?, width: self.width.into(), height: self.height.into(), size, data })
	}
}

/// What puts a message in the thread and makes it the answer, or None for neither
fn describe_reply(thread: Option<&OwnedEventId>, answered: Option<&OwnedEventId>) -> Option<Reply> {
	let enforce_thread = match (thread, answered) {
		(Some(_), Some(_)) => EnforceThread::Threaded(ReplyWithinThread::Yes),
		(Some(_), None) => EnforceThread::Threaded(ReplyWithinThread::No),
		_ => EnforceThread::MaybeThreaded,
	};

	answered.or(thread).cloned().map(|event_id| Reply { event_id, enforce_thread, add_mentions: AddMentions::Yes })
}

/// What to tell about the file, since the SDK drops what is told about another kind than its own
fn describe_outgoing(file: &OutgoingFile, content: &Content) -> AttachmentInfo {
	let known = |pixels: u32| (pixels > 0).then(|| UInt::from(pixels));
	let (width, height, size) = (known(content.width), known(content.height), UInt::new(content.data.len() as u64));
	let duration = (file.duration > 0).then(|| Duration::from_millis(file.duration));

	if let Some(waveform) = &file.waveform {
		return AttachmentInfo::Voice(BaseAudioInfo { duration, size, waveform: Some(waveform.clone()) });
	}
	match content.mime.type_() {
		mime::IMAGE => {
			let is_animated = Some(content.is_animated);
			AttachmentInfo::Image(BaseImageInfo { width, height, size, is_animated, ..Default::default() })
		}
		mime::VIDEO => AttachmentInfo::Video(BaseVideoInfo { duration, width, height, size, ..Default::default() }),
		mime::AUDIO => AttachmentInfo::Audio(BaseAudioInfo { duration, size, waveform: None }),
		_ => AttachmentInfo::File(BaseFileInfo { size }),
	}
}

/// A file as it goes out
struct Content {
	name: String,
	mime: mime::Mime,
	data: Vec<u8>,
	/// In pixels, or 0 when unknown
	width: u32,
	height: u32,
	is_animated: bool,
}

impl Content {
	/// Tells why not when the file cannot go out
	fn read(file: &OutgoingFile, mime: mime::Mime, events: &EventSink) -> Result<Self, String> {
		let path = Path::new(&file.path);
		let name = path.file_name().map_or_else(|| file.path.clone(), |name| name.to_string_lossy().into_owned());
		let data = std::fs::read(path).map_err(|error| events.plain(gettext("The file could not be read."), error))?;
		if !file.is_original {
			let smaller = shrink(&data).map_err(|error| {
				let text = gettext_f("{name} cannot be made smaller.\nTurn on HQ on the picture to send it as it is.", &[("name", &name)]);
				events.plain(text, error)
			})?;
			if let Some(drawing) = smaller {
				let name = drawing.rename(&name);
				let mime = drawing.format.to_mime_type().parse().unwrap_or(mime);
				let Drawing { bytes: data, width, height, .. } = drawing;
				return Ok(Self { name, mime, data, width, height, is_animated: false });
			}
		}

		let is_animated = mime.type_() == mime::IMAGE && Animation::open(Bytes::from(&data)).is_some();
		Ok(Self { name, mime, data, width: file.width, height: file.height, is_animated })
	}

	/// The app cannot know how small a picture becomes
	fn check_size(&self, most_bytes: u64) -> Result<(), String> {
		if most_bytes == 0 || self.data.len() as u64 <= most_bytes {
			return Ok(());
		}
		let size = glib::format_size(most_bytes);
		Err(gettext_f("{name} is too large.\nYour server allows files up to {size}.", &[("name", &self.name), ("size", &size)]))
	}
}

/// Reads the file, or tells why it cannot go out
async fn prepare(file: OutgoingFile, events: &EventSink) -> Result<(OutgoingFile, Content), String> {
	let mime: mime::Mime = file.mime.parse().map_err(|_| events.plain(gettext("This kind of file cannot be sent."), &file.mime))?;
	let sink = events.clone();
	let read = move || Content::read(&file, mime, &sink).map(|content| (file, content));
	let (file, content) = tokio::task::spawn_blocking(read).await
		.unwrap_or_else(|error| Err(events.plain(gettext("The file could not be read."), error)))?;

	content.check_size(file.most_bytes)?;
	Ok((file, content))
}

/// Puts the file in the send queue with the words, or tells why not. The chat shows it at once, like a text
async fn queue(room: &Room, (mut file, content): (OutgoingFile, Content), transaction: OwnedTransactionId,
	words: Option<&Words>, reply: Option<Reply>, events: &EventSink) -> Result<SendHandle, String> {
	let config = AttachmentConfig {
		txn_id: Some(transaction),
		info: Some(describe_outgoing(&file, &content)),
		thumbnail: file.preview.take().and_then(Preview::into_thumbnail),
		caption: words.map(|words| words.content.clone()),
		mentions: words.map(|words| words.mentions.clone()),
		reply,
		..Default::default()
	};

	room.send_queue().send_attachment(content.name, content.mime, content.data, config).await
		.map_err(|error| events.plain(gettext("The file could not be sent.\nCheck your connection and try again."), error))
}

/// A file to send as the app reads it, which comes as None when the app cannot read it, or the user took it back
pub struct Reading {
	number: i64,
	files: UnboundedReceiver<Option<OutgoingFile>>,
}

impl Reading {
	pub fn new(number: i64) -> (UnboundedSender<Option<OutgoingFile>>, Self) {
		let (sender, files) = unbounded_channel();
		(sender, Self { number, files })
	}

	/// Whether the user took it back after the app had read it
	fn is_taken_back(&mut self) -> bool {
		matches!(self.files.try_recv(), Ok(None))
	}

	fn leave(self, is_done: bool, events: &EventSink) {
		report_left(self.number, is_done, events);
	}
}

/// The files that the app could read, or None when it quits before it read them all
async fn read_all(reading: Vec<Reading>, events: &EventSink) -> Option<Vec<(Reading, OutgoingFile)>> {
	let mut files = Vec::with_capacity(reading.len());
	for mut reading in reading {
		match reading.files.recv().await? {
			Some(file) => files.push((reading, file)),
			None => reading.leave(true, events),
		}
	}
	Some(files)
}

/// What became of files and their words
#[derive(Default)]
struct Queued {
	has_files: bool,
	has_words: bool,
	/// Some file could not go out, although the user wanted it to
	has_failed: bool,
}

/// Puts the files in the send queue in their order, with the words under the last one. The app keeps a file that could
/// not go there
async fn queue_all(room: &Room, files: Vec<(Reading, OutgoingFile)>, transactions: &[OwnedTransactionId],
	words: Option<&Words>, thread: Option<&OwnedEventId>, mut answered: Option<OwnedEventId>, events: &EventSink)
	-> Queued {
	/// A large photo takes a third of a second to make smaller, and hundreds of megabytes meanwhile
	const AT_ONCE: usize = 3;
	let mut queued = Queued::default();
	let prepared = stream::iter(files).map(|(reading, file)| async move { (reading, prepare(file, events).await) });
	let mut prepared = pin!(prepared.buffered(AT_ONCE).zip(stream::iter(transactions)));

	while let Some(((mut reading, prepared), transaction)) = prepared.next().await {
		let words = words.filter(|_| transactions.last() == Some(transaction));
		let reply = describe_reply(thread, answered.as_ref());
		let result = match prepared {
			Ok(file) => queue(room, file, transaction.clone(), words, reply, events).await,
			Err(message) => Err(message),
		};
		let is_taken_back = reading.is_taken_back();
		if result.is_err() || is_taken_back {
			unsent::leave_batch(&room.client(), transaction, events).await;
		}
		match result {
			Ok(handle) if is_taken_back && matches!(handle.abort().await, Ok(true)) => {}
			// It goes out, also when the user took it back too late
			Ok(_) => (answered, queued.has_files, queued.has_words) = (None, true, words.is_some()),
			Err(message) if !is_taken_back => {
				events.notice(message);
				queued.has_failed = true;
				reading.leave(false, events);
				continue;
			}
			Err(_) => {}
		}
		reading.leave(true, events);
	}
	queued
}

/// Each file is a message of its own. The first one answers, and the last one has the words, which so stand right below
/// the files. Words that no file could take go back to the box
pub async fn send(room: Room, outgoing: OutgoingFiles, reading: Vec<Reading>, events: EventSink) {
	let files = read_all(reading, &events).await.unwrap_or_default();
	let transactions: Vec<_> = files.iter().map(|_| TransactionId::new()).collect();
	let thread = EventId::parse(&outgoing.thread).ok();
	let answered = EventId::parse(&outgoing.reply_to).ok();
	let words = if outgoing.words.is_empty() { None } else { Some(compose_words(&room, &outgoing.words, false, &events).await) };
	if words.is_some() {
		unsent::keep_together(&room, transactions.clone(), &events).await;
	}

	let queued = queue_all(&room, files, &transactions, words.as_ref(), thread.as_ref(), answered.clone(), &events).await;
	if let Some(words) = words.filter(|_| !queued.has_words) {
		let is_settled =
			queued.has_files && unsent::settle_words(&room, words, &transactions, thread.as_ref(), &events).await;
		if !is_settled && (queued.has_failed || !queued.has_files) {
			return drafts::give_back(room, thread, outgoing.words, answered.map(About::Answered), events).await;
		}
	}
	count_sent(room.client(), &outgoing.words, events);
}

/// The words of a message as one line without any formatting, or what stands for its media, such as "Photo" with its
/// caption
pub fn describe_message(msgtype: &MessageType) -> String {
	let formatted = match msgtype {
		MessageType::Text(text) => text.formatted.as_ref(),
		MessageType::Notice(notice) => notice.formatted.as_ref(),
		MessageType::Emote(emote) => emote.formatted.as_ref(),
		_ => None,
	};
	let text = describe_preview_text(msgtype).unwrap_or_else(|| describe_plain(msgtype.body(), formatted));
	text.split_whitespace().collect::<Vec<_>>().join(" ")
}

fn describe_plain(body: &str, formatted: Option<&FormattedBody>) -> String {
	match formatted.filter(|formatted| formatted.format == MessageFormat::Html) {
		Some(formatted) => preview_from_html(&formatted.body),
		None => preview_plain(body),
	}
}

fn describe_preview_text(msgtype: &MessageType) -> Option<String> {
	let kind = match msgtype {
		MessageType::Text(text) if is_gif(&text.body) => gettext("GIF"),
		MessageType::Image(_) => gettext("Photo"),
		MessageType::Video(_) => gettext("Video"),
		MessageType::Audio(audio) if audio.voice.is_some() => gettext("Voice message"),
		MessageType::Audio(_) => gettext("Audio"),
		MessageType::File(file) => return Some(file.filename().to_owned()),
		MessageType::Location(location) => return Some(places::name(location)),
		_ => return None,
	};
	let caption = find_caption(msgtype).map(|(caption, formatted)| describe_plain(caption, formatted));
	Some(match caption {
		Some(caption) => gettext_f("{kind}: {caption}", &[("kind", &kind), ("caption", &caption)]),
		None => kind,
	})
}
