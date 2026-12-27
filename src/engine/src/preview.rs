//! Reads a chat that lets anyone read it before they join. The timeline of matrix-sdk-ui only knows the chats that the
//! user is in, so this asks the server for the messages itself and sends them as the open chat's rows.

use std::collections::{BTreeMap, HashMap};

use matrix_sdk::{
	Client, HttpResult,
	ruma::{
		OwnedEventId, OwnedMxcUri, OwnedRoomId, OwnedUserId, UInt, UserId,
		api::client::{
			filter::{LazyLoadOptions, RoomEventFilter},
			message::get_message_events::v3::{Request as MessagesRequest, Response as MessagesResponse},
		},
		events::{
			AnyMessageLikeEvent, AnyMessageLikeEventContent, AnyStateEvent, AnyTimelineEvent,
			room::message::{MessageType, Relation, RoomMessageEventContent},
		},
		html::{HtmlSanitizerMode, RemoveReplyFallback},
	},
};
use serde_json::{Value, json};
use tokio::sync::mpsc::UnboundedReceiver;

use crate::{
	events::EventSink,
	hiding,
	media::{describe_avatar, describe_file_of, describe_message, describe_sticker},
	picture_rules::{PictureConfig, PictureRules},
	polls,
	ready_row::{ReadyRow, describe_changes},
	shown_rows::Request,
	texts::gettext,
	timeline::{MESSAGE_TYPES, add_fields, describe_time, describe_words, name_day},
};

struct Person {
	name: Option<String>,
	avatar: Option<OwnedMxcUri>,
}

/// The latest words of a message that its writer changed
struct Edit {
	writer: OwnedUserId,
	words: MessageType,
}

struct Preview {
	client: Client,
	room: OwnedRoomId,
	/// Where the next page starts, or None before the first
	from: Option<String>,
	is_complete: bool,
	/// Newest first
	messages: Vec<AnyMessageLikeEvent>,
	people: HashMap<OwnedUserId, Person>,
	edits: HashMap<OwnedEventId, Edit>,
	/// How many reacted to a message with each emoji
	reactions: HashMap<OwnedEventId, BTreeMap<String, i64>>,
	sent: Vec<ReadyRow>,
}

async fn load_page(client: &Client, room: &OwnedRoomId, from: Option<&str>, limit: u32) -> HttpResult<MessagesResponse> {
	let mut filter = RoomEventFilter::default();
	filter.types = Some(MESSAGE_TYPES.into_iter().chain(["m.reaction"]).map(str::to_owned).collect());
	filter.lazy_load_options = LazyLoadOptions::Enabled { include_redundant_members: false };
	let mut request = MessagesRequest::backward(room.clone()).from(from.map(str::to_owned));
	request.limit = UInt::from(limit);
	request.filter = filter;

	client.send(request).await
}

/// Tells in a "preview-checked" event whether the server shows the chat before the user joins. A server that nobody in
/// the chat uses has no messages of it, whatever the chat allows
pub async fn check_preview(client: Client, room: OwnedRoomId, events: EventSink) {
	let page = load_page(&client, &room, None, 1).await;

	if let Err(error) = &page {
		events.log(&format!("a chat cannot be previewed: {error}"));
	}
	events.send(json!({"event": "preview-checked", "room": room.as_str(), "can-preview": page.is_ok()}));
}

/// The message that this one answers, or the first one of its thread
fn find_answered(message: &RoomMessageEventContent) -> Option<&OwnedEventId> {
	match message.relates_to.as_ref()? {
		Relation::Reply(reply) => Some(&reply.in_reply_to.event_id),
		Relation::Thread(thread) => {
			let reply = thread.in_reply_to.as_ref().filter(|_| !thread.is_falling_back);
			Some(reply.map_or(&thread.event_id, |reply| &reply.event_id))
		}
		_ => None,
	}
}

impl Preview {
	async fn load_more(&mut self) -> HttpResult<()> {
		// A server may have to ask others for old messages, and answers sooner when it needs fewer
		const PAGE: u32 = 40;
		let page = load_page(&self.client, &self.room, self.from.as_deref(), PAGE).await?;

		for state in &page.state {
			if let Ok(AnyStateEvent::RoomMember(member)) = state.deserialize()
				&& let Some(content) = member.as_original().map(|member| &member.content) {
				let person = Person { name: content.displayname.clone(), avatar: content.avatar_url.clone() };
				self.people.entry(member.state_key().to_owned()).or_insert(person);
			}
		}
		for event in &page.chunk {
			if let Ok(AnyTimelineEvent::MessageLike(message)) = event.deserialize() {
				self.add(message);
			}
		}
		self.is_complete = page.end.is_none() || page.end == self.from;
		self.from = page.end;
		Ok(())
	}

	fn add(&mut self, message: AnyMessageLikeEvent) {
		match message.original_content() {
			// A deleted message
			None => {}
			Some(AnyMessageLikeEventContent::Reaction(reaction)) => {
				let target = reaction.relates_to;
				*self.reactions.entry(target.event_id).or_default().entry(target.key).or_default() += 1;
			}
			Some(AnyMessageLikeEventContent::RoomMessage(RoomMessageEventContent {
				relates_to: Some(Relation::Replacement(change)), ..
			})) => {
				// The newest change comes first
				let edit = Edit { writer: message.sender().to_owned(), words: change.new_content.msgtype };
				self.edits.entry(change.event_id).or_insert(edit);
			}
			Some(_) => self.messages.push(message),
		}
	}

	fn find_name(&self, person: &UserId) -> String {
		self.people.get(person).and_then(|person| person.name.clone()).unwrap_or_else(|| person.localpart().to_owned())
	}

	fn find_edit(&self, message: &AnyMessageLikeEvent) -> Option<&MessageType> {
		self.edits.get(message.event_id()).filter(|edit| edit.writer == message.sender()).map(|edit| &edit.words)
	}

	/// What the message says now, without the copy of the answered message that some apps put in a reply
	fn read_words(&self, message: &AnyMessageLikeEvent, content: &RoomMessageEventContent) -> MessageType {
		let edit = self.find_edit(message);
		let has_copy = edit.is_none() && find_answered(content).is_some();
		let mut words = edit.unwrap_or(&content.msgtype).clone();

		words.sanitize(HtmlSanitizerMode::Compat, if has_copy { RemoveReplyFallback::Yes } else { RemoveReplyFallback::No });
		words
	}

	fn describe_answered(&self, id: &OwnedEventId) -> Option<Value> {
		let message = self.messages.iter().find(|message| message.event_id() == id)?;
		let text = match message.original_content()? {
			AnyMessageLikeEventContent::RoomMessage(content) => describe_message(&self.read_words(message, &content)),
			_ => String::new(),
		};

		Some(json!({"reply-id": id.as_str(), "reply-sender-id": message.sender().as_str(),
			"reply-sender": self.find_name(message.sender()), "reply-text": text}))
	}

	/// The words and media of a message, as fields of its row
	fn describe_content(&self, message: &AnyMessageLikeEvent, sender: &str) -> Option<Value> {
		let describe_line = |line: &str| describe_words(&MessageType::text_plain(line), sender).describe();
		match message.original_content()? {
			AnyMessageLikeEventContent::RoomMessage(content) => {
				let words = self.read_words(message, &content);
				let mut value = describe_words(&words, sender).describe();
				value["is-edited"] = json!(self.find_edit(message).is_some());
				let answered = find_answered(&content).and_then(|id| self.describe_answered(id));
				for part in [describe_file_of(&words), answered].into_iter().flatten() {
					add_fields(&mut value, part);
				}
				Some(value)
			}
			AnyMessageLikeEventContent::Sticker(sticker) => {
				let mut value = describe_sticker(&sticker);
				value["is-sticker"] = json!(true);
				Some(value)
			}
			AnyMessageLikeEventContent::RoomEncrypted(_) => {
				let mut value = describe_line(&gettext("Encrypted message"));
				value["is-encrypted-failure"] = json!(true);
				Some(value)
			}
			AnyMessageLikeEventContent::UnstablePollStart(poll) => {
				Some(describe_line(&polls::name(&poll.poll_start().question.text)))
			}
			_ => None,
		}
	}

	fn describe(&self, message: &AnyMessageLikeEvent) -> Option<Value> {
		let (id, sender) = (message.event_id(), message.sender());
		let name = self.find_name(sender);
		let avatar = self.people.get(sender).and_then(|person| person.avatar.as_deref());
		let mut value = self.describe_content(message, &name)?;
		let reactions: Vec<Value> = self.reactions.get(id).into_iter().flatten()
			.map(|(key, count)| {
				let picture = key.starts_with("mxc://").then(|| describe_avatar(Some(key.as_str().into())));
				json!({"key": key, "picture": picture.unwrap_or_default(), "count": count, "is-own": false})
			})
			.collect();

		add_fields(&mut value, json!({"kind": "message", "id": id.as_str(), "event-id": id.as_str(),
			"sender-id": sender.as_str(), "sender": name, "avatar": describe_avatar(avatar),
			"is-own": self.client.user_id() == Some(sender), "time": describe_time(message.origin_server_ts()),
			"reactions": reactions}));
		Some(value)
	}

	/// The rows, oldest first, with a line above each day
	fn list(&self, rules: &PictureRules) -> Vec<ReadyRow> {
		// Only those in a chat know who may join it, so it counts as one that anyone may
		let hides_pictures = rules.hides_in(PictureConfig::default(), false);
		let mut rows = Vec::new();
		let mut day = String::new();

		for message in self.messages.iter().rev() {
			let Some(mut value) = self.describe(message) else { continue };
			let time = message.origin_server_ts();
			let own_day = name_day(time);
			if own_day != day {
				let id = format!("{own_day} {}", message.event_id());
				rows.push(ReadyRow(json!({"kind": "day", "id": id, "time": describe_time(time)})));
				day = own_day;
			}
			rules.apply(&mut value, hides_pictures);
			rows.push(ReadyRow(value));
		}
		rows
	}

	/// Sends what differs from the rows that the app has
	fn send(&mut self, open: i64, events: &EventSink) {
		let rows = self.list(&hiding::get_rules());
		let splices = describe_changes(&self.sent, &rows, usize::MAX);

		self.sent = rows;
		if !splices.is_empty() {
			events.send(json!({"event": "timeline", "open": open, "splices": splices}));
		}
	}
}

/// Shows the newest messages of the chat as the open chat's rows, and older ones on request
pub async fn preview_chat(client: Client, room: OwnedRoomId, open: i64, mut requests: UnboundedReceiver<Request>,
	events: EventSink) {
	const PAGE_ROWS: usize = 40;
	let mut preview = Preview { client, room, from: None, is_complete: false, messages: Vec::new(), people: HashMap::new(),
		edits: HashMap::new(), reactions: HashMap::new(), sent: Vec::new() };
	let mut rules = hiding::follow_rules();

	loop {
		let wanted = preview.messages.len() + PAGE_ROWS;
		let mut has_failed = false;
		while !preview.is_complete && !has_failed && preview.messages.len() < wanted {
			if let Err(error) = preview.load_more().await {
				events.log(&format!("the messages of a previewed chat did not load: {error}"));
				has_failed = true;
			}
			preview.send(open, &events);
		}
		events.send(json!({"event": "history", "open": open, "complete": preview.is_complete, "failed": has_failed}));
		loop {
			tokio::select! {
				request = requests.recv() => match request {
					None => return,
					Some(Request::Older) => break,
					Some(_) => {}
				},
				_ = rules.changed() => preview.send(open, &events),
			}
		}
	}
}
