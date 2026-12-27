//! Finds messages by their words, in one chat or in all. What this computer knows is in an encrypted index, which
//! answers at once. The server searches all of the chats it can read

use std::{cmp::Reverse, collections::HashSet, time::Duration};

use futures_util::{StreamExt, pin_mut};
use matrix_sdk::{
	Client, Room,
	config::RequestConfig,
	ruma::{
		OwnedEventId, OwnedRoomId,
		api::client::{
			filter::RoomEventFilter,
			search::search_events::v3::{Categories, Criteria, OrderBy, Request, SearchKeys},
		},
		events::{AnySyncMessageLikeEvent, AnySyncTimelineEvent, AnyTimelineEvent},
	},
};
use serde_json::{Value, json};

use crate::{
	events::EventSink,
	pinned::{describe_line, load_message, read_message},
	rooms::describe_room,
};

const SHOWN: usize = 50;
/// The server only searches once the user stops typing
const TYPING_PAUSE: Duration = Duration::from_millis(500);

type Message = (Room, AnySyncMessageLikeEvent);

fn split_words(text: &str) -> Vec<String> {
	text.to_lowercase()
		.split(|letter: char| !letter.is_alphanumeric())
		.filter(|word| !word.is_empty())
		.map(str::to_owned)
		.collect()
}

/// Matches every message with words that start as these do. The index only knows whole words, so each start becomes
/// the range of words up to the last letter there is
fn write_query(words: &[String]) -> String {
	const LAST_LETTER: char = '\u{2FA1D}';
	let ranges: Vec<String> = words.iter().map(|word| format!("+body:[{word} TO {word}{LAST_LETTER}]")).collect();

	ranges.join(" ")
}

/// The newest messages with the words that the server finds, in the room or in all of the user's, or None when it does
/// not answer. A big server takes long, and asking again while it still searches only slows it further
async fn ask_server(client: &Client, words: &[String], room: Option<OwnedRoomId>, events: &EventSink)
	-> Option<Vec<Message>> {
	const LONGEST_WAIT: Duration = Duration::from_secs(60);
	let mut criteria = Criteria::new(words.join(" "));
	let mut filter = RoomEventFilter::default();
	filter.rooms = room.map(|room| vec![room]);
	filter.limit = u32::try_from(SHOWN).ok().map(Into::into);
	criteria.keys = Some(vec![SearchKeys::ContentBody]);
	criteria.filter = filter;
	criteria.order_by = Some(OrderBy::Recent);
	let mut categories = Categories::new();
	categories.room_events = Some(criteria);

	let patient = RequestConfig::new().timeout(LONGEST_WAIT).disable_retry();
	let answer = match client.send(Request::new(categories)).with_request_config(patient).await {
		Ok(answer) => answer,
		Err(error) => {
			events.log(&format!("the server could not search the messages: {error}"));
			return None;
		}
	};
	let results = answer.search_categories.room_events.results;
	let found = results.into_iter().filter_map(|result| match result.result?.deserialize().ok()? {
		AnyTimelineEvent::MessageLike(message) => {
			let room = client.get_room(message.room_id())?;
			match AnySyncTimelineEvent::from(AnyTimelineEvent::MessageLike(message)) {
				AnySyncTimelineEvent::MessageLike(message) => Some((room, message)),
				AnySyncTimelineEvent::State(_) => None,
			}
		}
		AnyTimelineEvent::State(_) => None,
	});
	Some(found.collect())
}

async fn load_found(client: &Client, ids: Vec<(OwnedRoomId, OwnedEventId)>, events: &EventSink) -> Vec<Message> {
	let mut found = Vec::new();
	for (room, id) in ids {
		let Some(room) = client.get_room(&room) else { continue };
		match load_message(&room, &id).await {
			Ok(message) => found.extend(message.map(|message| (room, message))),
			Err(error) => events.log(&format!("a found message did not load: {error}")),
		}
	}
	found
}

/// The newest messages with the words in the index of the chat
async fn ask_index(room: &Room, words: &[String], events: &EventSink) -> Vec<Message> {
	match room.search(&write_query(words), SHOWN, None).await {
		Ok(result) => {
			let ids = result.events.into_iter().map(|(_, id)| (room.room_id().to_owned(), id)).collect();
			load_found(&room.client(), ids, events).await
		}
		Err(error) => {
			events.log(&format!("the messages could not be searched: {error}"));
			Vec::new()
		}
	}
}

/// The newest messages with the words in the index of every chat
async fn ask_every_index(client: &Client, words: &[String], events: &EventSink) -> Vec<Message> {
	let pages = client.search_messages(write_query(words)).build();
	let mut ids = Vec::new();

	pin_mut!(pages);
	while ids.len() < SHOWN {
		match pages.next().await {
			Some(Ok(page)) => ids.extend(page.into_iter().map(|(room, _, id)| (room, id))),
			Some(Err(error)) => {
				events.log(&format!("the messages could not be searched: {error}"));
				break;
			}
			None => break,
		}
	}
	load_found(client, ids, events).await
}

/// The newest first, and an edited message once, since both it and its change may hold the words
fn sort_found(mut found: Vec<Message>) -> Vec<Message> {
	let mut seen = HashSet::new();

	found.sort_by_key(|(_, message)| Reverse(message.origin_server_ts()));
	found.retain(|(_, message)| read_message(message).is_some_and(|written| seen.insert(written.id)));
	found.truncate(SHOWN);
	found
}

/// How far a search of one chat is
enum Progress {
	/// What this computer knows, while the server still searches
	Searching,
	/// All that this computer knows, and nobody else can read the chat
	Known,
	Complete,
	Failed,
}

async fn send_found(text: &str, found: &[Message], progress: Progress, events: &EventSink) {
	let mut messages = Vec::new();

	for (room, message) in found {
		messages.extend(describe_line(room, message).await);
	}
	events.send(json!({"event": "found-messages", "text": text, "messages": messages,
		"is-searching": matches!(progress, Progress::Searching), "has-failed": matches!(progress, Progress::Failed),
		"has-all": matches!(progress, Progress::Complete)}));
}

/// Sends the newest messages of the chat with the words, in a "found-messages" event: at once what this computer knows,
/// and then what the server adds
pub async fn find_messages(room: Room, text: String, events: EventSink) {
	let words = split_words(&text);
	if words.is_empty() {
		return send_found(&text, &[], Progress::Known, &events).await;
	}
	let can_server_read = !room.encryption_state().is_encrypted();
	let mut found = sort_found(ask_index(&room, &words, &events).await);
	send_found(&text, &found, if can_server_read { Progress::Searching } else { Progress::Known }, &events).await;
	if can_server_read {
		tokio::time::sleep(TYPING_PAUSE).await;
		let more = ask_server(&room.client(), &words, Some(room.room_id().to_owned()), &events).await;
		let progress = if more.is_some() { Progress::Complete } else { Progress::Failed };
		found.extend(more.unwrap_or_default());
		send_found(&text, &sort_found(found), progress, &events).await;
	}
}

/// The text from a little before the first of the words on, since a row shows only the start of its line
pub fn cut_to_words(text: &str, words: &[String]) -> String {
	const WORDS_BEFORE: usize = 1;
	let line: Vec<&str> = text.split_whitespace().collect();
	let is_wanted = |part: &str| split_words(part).iter().any(|word| words.iter().any(|start| word.starts_with(start)));
	let first = line.iter().position(|part| is_wanted(part)).unwrap_or(0).saturating_sub(WORDS_BEFORE);

	if first == 0 { line.join(" ") } else { format!("...{}", line[first..].join(" ")) }
}

/// A message as a row of the chat list, which is its chat with this message in place of the latest
async fn describe_found(room: &Room, message: &AnySyncMessageLikeEvent, words: &[String]) -> Option<Value> {
	let written = read_message(message)?;
	let sender = room.get_member_no_sync(message.sender()).await.ok().flatten();
	let mut found = describe_room(room).await;
	let shown = json!({
		"found-event": written.id.as_str(),
		"found-thread": written.thread,
		"sender": sender.as_ref().map_or_else(|| message.sender().localpart(), |member| member.name()),
		"preview": cut_to_words(&written.text, words),
		"time": crate::timeline::describe_time(message.origin_server_ts()),
		"is-own": message.sender() == room.own_user_id(),
		"is-action": false,
		"is-sending": false,
		"failed": false,
		"is-read": false,
		"is-favourite": false,
		"is-marked-unread": false,
		"unread": 0,
		"mentions": 0,
	});

	found.as_object_mut()?.extend(shown.as_object()?.clone());
	Some(found)
}

async fn send_everywhere(text: &str, words: &[String], found: &[Message], events: &EventSink) {
	let mut messages = Vec::new();

	for (room, message) in found {
		messages.extend(describe_found(room, message, words).await);
	}
	events.send(json!({"event": "found-everywhere", "text": text, "messages": messages}));
}

/// Sends the newest messages with the words in every chat, in a "found-everywhere" event: at once what this computer
/// knows, and then again when the server adds any
pub async fn find_everywhere(client: &Client, text: &str, events: &EventSink) {
	let words = split_words(text);
	if words.is_empty() {
		return;
	}
	let known = sort_found(ask_every_index(client, &words, events).await);
	send_everywhere(text, &words, &known, events).await;
	tokio::time::sleep(TYPING_PAUSE).await;
	let more = ask_server(client, &words, None, events).await.unwrap_or_default();
	let known_ids: Vec<_> = known.iter().map(|(_, message)| message.event_id().to_owned()).collect();
	let found = sort_found(known.into_iter().chain(more).collect());
	if !found.iter().map(|(_, message)| message.event_id()).eq(&known_ids) {
		send_everywhere(text, &words, &found, events).await;
	}
}
