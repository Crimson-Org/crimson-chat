//! Goes back through a chat for its pictures and files or for its threads, a page at a time as the user scrolls

use std::sync::Arc;

use futures_util::FutureExt;
use matrix_sdk::{
	Room,
	room::MessagesOptions,
	ruma::{
		EventId,
		api::client::filter::UrlFilter,
		events::{
			AnyMessageLikeEventContent, AnySyncMessageLikeEvent, AnySyncTimelineEvent,
			room::message::{MessageType, Relation},
		},
	},
};
use matrix_sdk_ui::timeline::{
	self, RoomExt, Timeline, TimelineDetails, TimelineFocus, TimelineReadReceiptTracking, default_event_filter,
	thread_list_service::{ThreadListItem, ThreadListPaginationState, ThreadListService, ThreadListServiceError},
};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use tokio::sync::Notify;

use crate::{
	deletions::Deletions,
	events::EventSink,
	hiding,
	media::{describe_avatar, describe_file_of},
	patience::Patience,
	picture_rules::{PictureConfig, PictureRules},
	pinned::describe_line,
	compare::ListRow,
	ready_row::{ReadyRow, describe_changes},
	rooms::{describe_content, describe_profile_name},
	timeline::{describe_event, describe_time},
};

#[derive(Clone, Copy, Debug, Deserialize, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Collection {
	Files,
	Threads,
}

pub fn is_file(event: &AnySyncTimelineEvent) -> bool {
	let AnySyncTimelineEvent::MessageLike(message) = event else { return false };
	let Some(AnyMessageLikeEventContent::RoomMessage(content)) = message.original_content() else { return false };

	matches!(content.msgtype,
		MessageType::Image(_) | MessageType::Video(_) | MessageType::Audio(_) | MessageType::File(_))
}

/// Sends what changed since the messages sent before, a few at a time, so the window draws between them
pub fn send(open: i64, sent: &mut Vec<ReadyRow>, rows: Vec<ReadyRow>, is_complete: bool, events: &EventSink) {
	const MOST_AT_ONCE: usize = 12;
	let tell = |splices: Vec<Value>, is_complete: bool| {
		events.send(json!({"event": "browsed", "open": open, "splices": splices, "is-complete": is_complete}));
	};
	let (mut waiting, mut count) = (Vec::new(), 0);

	for splice in describe_changes(sent, &rows, MOST_AT_ONCE) {
		let added = splice["added"].as_array().map_or(0, Vec::len);
		if count + added > MOST_AT_ONCE {
			tell(std::mem::take(&mut waiting), false);
			count = 0;
		}
		count += added;
		waiting.push(splice);
	}
	tell(waiting, is_complete);
	*sent = rows;
}

pub fn to_row(mut message: Value) -> ReadyRow {
	message["id"] = message["event-id"].clone();
	ReadyRow(message)
}

/// Where the files of a chat come from, the newest first
enum Files {
	/// The server picks out the messages with files, and goes on from the token
	Server { from: Option<String>, found: Vec<Value> },
	/// The server cannot tell which messages of an encrypted chat hold files, so this looks through all of them
	Messages(Timeline),
}

impl Files {
	const PAGE: u16 = 100;

	async fn open(room: &Room) -> Result<Self, timeline::Error> {
		if !room.encryption_state().is_encrypted() {
			return Ok(Self::Server { from: None, found: Vec::new() });
		}
		room.timeline_builder()
			.with_focus(TimelineFocus::Live { hide_threaded_events: false })
			.event_filter(|event, rules| default_event_filter(event, rules) && is_file(event))
			.track_read_marker_and_receipts(TimelineReadReceiptTracking::Disabled)
			.build()
			.await
			.map(Self::Messages)
	}

	/// Goes a page further back, and tells whether that was the last
	async fn load_more(&mut self, room: &Room) -> Result<bool, String> {
		match self {
			Self::Server { from, found } => {
				let mut options = MessagesOptions::backward().from(from.as_deref());
				options.limit = Self::PAGE.into();
				options.filter.types = Some(vec!["m.room.message".to_owned()]);
				options.filter.url_filter = Some(UrlFilter::EventsWithUrl);
				let page = room.messages(options).await.map_err(|error| error.to_string())?;
				for event in &page.chunk {
					if let Ok(AnySyncTimelineEvent::MessageLike(message)) = event.raw().deserialize() {
						found.extend(describe_file(room, &message).await);
					}
				}
				*from = page.end;
				Ok(from.is_none())
			}
			Self::Messages(timeline) => {
				timeline.paginate_backwards(Self::PAGE).await.map_err(|error| error.to_string())
			}
		}
	}

	/// The files, where the pictures that have to wait are without what loads them
	async fn describe(&self, room: &Room, rules: &PictureRules, chat: PictureConfig) -> Vec<ReadyRow> {
		let hides_in_chat = rules.hides_in(chat, hiding::is_private(room));
		let mut files = self.describe_all(room).await;

		for file in &mut files {
			rules.apply(file, hides_in_chat);
		}
		files.into_iter().map(to_row).collect()
	}

	async fn describe_all(&self, room: &Room) -> Vec<Value> {
		match self {
			Self::Server { found, .. } => found.clone(),
			Self::Messages(timeline) => timeline
				.items()
				.await
				.iter()
				.rev()
				.filter_map(|item| item.as_event())
				.filter(|item| item.event_id().is_some())
				.filter_map(|item| {
					let mut file = describe_event(item, room.own_user_id(), true, None);
					file["thread-id"] = json!(item.content().thread_root().map(|id| id.to_string()).unwrap_or_default());
					file.get("media-file").is_some().then_some(file)
				})
				.collect(),
		}
	}
}

/// None for a message without a file, and for the change of one, whose first version stands for it
async fn describe_file(room: &Room, message: &AnySyncMessageLikeEvent) -> Option<Value> {
	let AnyMessageLikeEventContent::RoomMessage(content) = message.original_content()? else { return None };
	if matches!(content.relates_to, Some(Relation::Replacement(_))) {
		return None;
	}
	let media = describe_file_of(&content.msgtype)?;
	let mut file = describe_line(room, message).await?;

	file.as_object_mut()?.extend(media.as_object()?.clone());
	Some(file)
}

async fn browse_files(room: Room, open: i64, more: Arc<Notify>, events: EventSink) {
	const WANTED: usize = 40;
	let (mut deleted, mut deletions) = Deletions::follow(&room);
	let mut files = match Files::open(&room).await {
		Ok(files) => files,
		Err(error) => return events.log(&format!("the files of a chat did not load: {error}")),
	};
	let mut rules = hiding::follow_rules();
	let chat = hiding::read_chat(&room, &events).await;
	let mut patience = Patience::new();
	let (mut sent, mut wanted, mut is_complete) = (Vec::new(), WANTED, false);
	loop {
		let page = if is_complete || sent.len() >= wanted {
			tokio::select! {
				() = more.notified(), if !is_complete => {
					wanted = sent.len() + WANTED;
					continue;
				}
				_ = rules.changed() => Ok(false),
				more_deleted = deletions.next() => {
					deleted = more_deleted;
					Ok(false)
				}
			}
		} else {
			files.load_more(&room).await
		};
		let is_end = page == Ok(true);
		let current = rules.borrow_and_update().clone();
		if let Some(more_deleted) = deletions.next().now_or_never() {
			deleted = more_deleted;
		}
		let mut shown = files.describe(&room, &current, chat).await;
		shown.retain(|file| !<&EventId>::try_from(file.id()).is_ok_and(|id| deleted.contains(id)));
		is_complete |= is_end;
		if is_end || shown != sent {
			send(open, &mut sent, shown, is_complete, &events);
		}
		if let Err(error) = &page {
			events.log(&format!("older files of a chat did not load: {error}"));
			patience.wait().await;
		} else {
			patience = Patience::new();
		}
	}
}

fn describe_thread(thread: &ThreadListItem) -> Value {
	let root = &thread.root_event;
	let avatar = match &root.sender_profile {
		TimelineDetails::Ready(profile) => profile.avatar_url.as_deref(),
		_ => None,
	};
	let newest = thread.latest_event.as_ref().unwrap_or(root);

	json!({
		"kind": "message",
		"event-id": root.event_id.as_str(),
		"thread-id": root.event_id.as_str(),
		"sender": describe_profile_name(&root.sender_profile, root.sender.localpart()),
		"sender-id": root.sender.as_str(),
		"avatar": describe_avatar(avatar),
		"text": root.content.as_ref().map(describe_content).unwrap_or_default(),
		"time": describe_time(newest.timestamp),
		"thread-replies": i64::from(thread.num_replies),
	})
}

async fn browse_threads(room: Room, open: i64, more: Arc<Notify>, events: EventSink) {
	let service = ThreadListService::new(room.clone());
	let mut sent = Vec::new();
	let mut patience = Patience::new();
	loop {
		if let Err(ThreadListServiceError::Sdk(error)) = service.paginate().await {
			events.log(&format!("the threads of a chat did not load: {error}"));
			// A server that answers with a refusal, such as one that knows no threads, refuses the next time too
			if error.as_client_api_error().is_some() {
				return send(open, &mut sent, Vec::new(), true, &events);
			}
			patience.wait().await;
			continue;
		}
		patience = Patience::new();
		let is_complete = service.pagination_state() == ThreadListPaginationState::Idle { end_reached: true };
		let threads = service.items().iter().map(describe_thread).map(to_row).collect();
		send(open, &mut sent, threads, is_complete, &events);
		if is_complete {
			return;
		}
		more.notified().await;
	}
}

/// Sends the newest of the collection in "browsed" events, and older ones each time more are wanted
pub async fn browse(room: Room, collection: Collection, open: i64, more: Arc<Notify>, events: EventSink) {
	match collection {
		Collection::Files => browse_files(room, open, more, events).await,
		Collection::Threads => browse_threads(room, open, more, events).await,
	}
}
