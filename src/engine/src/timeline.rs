//! The open chat: its messages as the timeline of matrix-sdk-ui shows them, sent to the app as splices like the
//! chat list. Only the open chat has a timeline, so its room stays subscribed in the sliding sync while it is open.

use std::{collections::HashMap, sync::Arc, time::Duration};

use futures_util::{FutureExt, StreamExt, future::select_ok, pin_mut};
use matrix_sdk::{
	Room, RoomState,
	deserialized_responses::TimelineEvent,
	room::{MessagesOptions, edit::EditedContent, reply::{EnforceThread, Reply as Answered}},
	ruma::{
		EventId, MilliSecondsSinceUnixEpoch, MxcUri, OwnedEventId, OwnedMxcUri, OwnedUserId, RoomId, UserId,
		api::client::{config::get_room_account_data, receipt::create_receipt::v3::ReceiptType},
		events::{
			AnyMessageLikeEventContent, AnySyncTimelineEvent, RoomAccountDataEventType, StateEventContentChange,
			fully_read::FullyReadEventContent,
			location::AssetType,
			receipt::{ReceiptThread, ReceiptType as KeptReceipt},
			relation::{Reply, Thread},
			room::pinned_events::RoomPinnedEventsEventContent,
			room::message::{
				AddMentions, FormattedBody, LocationMessageEventContent, MessageFormat, MessageType, Relation, ReplyWithinThread,
				RoomMessageEventContentWithoutRelation,
			},
		},
		room_version_rules::RoomVersionRules,
		uint,
	},
};
use matrix_sdk_common::serde_helpers::extract_thread_root;
use matrix_sdk_ui::timeline::{
	AnyOtherStateEventContentChange, EventSendState, EventTimelineItem, LiveLocationState, MembershipChange, MsgLikeKind, PollState,
	RoomExt, Timeline, TimelineDetails, TimelineEventFocusThreadMode, TimelineEventItemId, TimelineFocus, TimelineItem,
	TimelineItemContent, TimelineItemKind, TimelineReadReceiptTracking, VirtualTimelineItem, default_event_filter,
};
use matrix_sdk_ui::eyeball_im::Vector;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use tokio::{
	sync::{mpsc::{UnboundedSender, unbounded_channel}, watch},
	task::JoinHandle,
};
use unicode_segmentation::UnicodeSegmentation;

use crate::{
	compose::{compose, write_whole_html},
	directory::describe_person,
	distrust::{describe_distrust, follow_trust},
	drafts::{About, give_back},
	emphasis::ACTION,
	events::EventSink,
	gifs::is_gif,
	just_read,
	media::{describe_avatar, describe_emoji, describe_web_picture, find_caption},
	markup::{self, Block, Kind, Markup},
	mentions::Mentions,
	packs::follow_packs,
	patience::{Patience, is_final},
	pinned::follow_pinned,
	polls::describe_poll,
	rights::follow_rights,
	places::{self, Coordinates},
	rooms::{describe_content, describe_profile_name, follow_open_room, list_anew},
	sending::{find_block, is_blocked, is_held},
	shown_rows::{Opening, Request, Shown, follow_rows},
	statuses::{Statuses, follow_direct},
	texts::{gettext, gettext_f, marked},
	threads::{Extent, find_newest_outside, follow_threads},
};

type Failure = Box<dyn std::error::Error + Send + Sync>;

pub struct OpenTimeline {
	pub timeline: Arc<Timeline>,
	/// The first message of the thread that is open, or None for the chat itself
	pub thread: Option<OwnedEventId>,
	/// The newest event when the user last saw the end of the chat
	pub seen: Option<OwnedEventId>,
	/// What follows the chat while it is open
	tasks: [JoinHandle<()>; 9],
	pub requests: UnboundedSender<Request>,
}

/// What the user writes or picks to send. The answer names the event ID of a message, or is empty
pub enum Outgoing {
	Text { text: String, reply_to: String },
	/// A sticker of the user's own or of a pack, by its code
	Sticker { code: String, reply_to: String },
}

impl OpenTimeline {
	/// Asks for other rows, which the task that follows the chat then sends
	pub fn request_rows(&self, request: Request) {
		let _ = self.requests.send(request);
	}

	/// Closes the chat at once. What this returns moves the line above the new messages
	pub fn leave(mut self, events: EventSink) -> impl Future<Output = ()> + Send + use<> {
		self.stop_tasks();
		async move {
			// Its row shows what the user left in the box
			list_anew(self.timeline.room()).await;
			if let Some(seen) = self.seen.take() {
				move_new_line(self.timeline.clone(), seen, events).await;
			}
		}
	}

	fn stop_tasks(&self) {
		for task in &self.tasks {
			task.abort();
		}
	}
}

impl Drop for OpenTimeline {
	fn drop(&mut self) {
		self.stop_tasks();
	}
}

/// What a change of a membership is to another and to the user
fn describe_membership(change: Option<MembershipChange>) -> Option<(&'static str, &'static str)> {
	use MembershipChange as To;
	Some(match change? {
		To::Joined | To::InvitationAccepted | To::KnockAccepted => (marked("{name} joined"), marked("You joined")),
		To::Left => (marked("{name} left"), marked("You left")),
		To::Invited => (marked("{name} was invited"), marked("You were invited")),
		To::Kicked => (marked("{name} was removed"), marked("You were removed")),
		To::Banned | To::KickedAndBanned => (marked("{name} was banned"), marked("You were banned")),
		To::Unbanned => (marked("{name} was let back in"), marked("You were let back in")),
		To::InvitationRejected => (marked("{name} declined the invite"), marked("You declined the invite")),
		To::InvitationRevoked => (marked("{name} is no longer invited"), marked("You are no longer invited")),
		To::Knocked => (marked("{name} asked to join"), marked("You asked to join")),
		To::KnockRetracted | To::KnockDenied => (marked("{name} no longer asks to join"), marked("You no longer ask to join")),
		_ => return None,
	})
}

/// Whoever a change is about, who may be another than the one who made it
pub struct Affected {
	pub id: OwnedUserId,
	pub name: String,
	avatar: Option<OwnedMxcUri>,
}

/// Something that happened in a chat other than a message
pub struct Change {
	/// Whoever it is about, or None for whoever did it
	pub who: Option<Affected>,
	/// What happened, as a sentence about "{name}" and as one about the user
	sentences: (&'static str, &'static str),
	/// What they are called now, or empty
	new_name: String,
	/// Why it happened, or empty
	reason: String,
	pub kind: ChangeKind,
}

impl Change {
	fn new(kind: ChangeKind, sentences: (&'static str, &'static str)) -> Self {
		Self { who: None, sentences, new_name: String::new(), reason: String::new(), kind }
	}

	/// The change as a sentence about whoever has the name, or about the user
	pub fn tell(&self, name: &str, is_user: bool) -> String {
		write_change(if is_user { self.sentences.1 } else { self.sentences.0 }, name, &self.new_name, &self.reason)
	}

	/// The change as markup, where the name, which stands anywhere in the sentence, is a link to its person
	fn link(&self, name: &str) -> String {
		let [name, new_name, reason] = [name, &self.new_name, &self.reason].map(glib::markup_escape_text);
		write_change(self.sentences.0, &format!("<a href=\"person:\">{name}</a>"), &new_name, &reason)
	}
}

fn write_change(sentence: &str, name: &str, new_name: &str, reason: &str) -> String {
	let told = gettext_f(sentence, &[("name", name), ("new", new_name)]);

	if reason.is_empty() {
		return told;
	}
	gettext_f("{change}: {reason}", &[("change", &told), ("reason", reason)])
}

/// The kinds of change that the user can show or hide on their own, by the names that the app reads
#[derive(Clone, Copy, Debug, Deserialize, Eq, Hash, PartialEq)]
#[serde(rename_all = "kebab-case")]
pub enum ChangeKind {
	/// Always shows, on a line of its own, since the user would miss it, such as a call
	Notable,
	Members,
	Names,
	Pictures,
	Chat,
	Pins,
	Settings,
	Deleted,
}

impl ChangeKind {
	/// Whether the chat list may show it as the last thing that happened
	pub fn is_news(self) -> bool {
		matches!(self, Self::Notable | Self::Members | Self::Names | Self::Chat)
	}
}

/// What the events are called that someone wrote or sent, on the way to the server
pub const MESSAGE_TYPES: [&str; 4] = ["m.room.message", "m.room.encrypted", "m.sticker", "org.matrix.msc3381.poll.start"];

/// Whether events of this type only carry a comparison of emoji or a call along, which says nothing to whoever reads the
/// chat
fn is_step(kind: &str) -> bool {
	kind.starts_with("m.key.verification.") || kind.ends_with("rtc.decline")
		|| (kind.contains(".call.") && kind != "m.call.invite")
}

/// The room that the chat was before it moved, which the first event of the new one names
fn find_old_room(content: &TimelineItemContent) -> Option<&RoomId> {
	let TimelineItemContent::OtherState(state) = content else { return None };
	let AnyOtherStateEventContentChange::RoomCreate(StateEventContentChange::Original { content, .. }) = state.content() else {
		return None;
	};
	content.predecessor.as_ref().map(|old| old.room_id.as_ref())
}

pub fn describe_change(content: &TimelineItemContent) -> Option<Change> {
	use ChangeKind::*;
	const UNKNOWN: (&str, &str) =
		(marked("{name} sent something this app cannot show"), marked("You sent something this app cannot show"));
	let news = |kind: ChangeKind, other: &'static str, own: &'static str| Some(Change::new(kind, (other, own)));
	// The chat list, which alone calls the user "you", never shows these
	let change = |kind: ChangeKind, sentence: &'static str| Some(Change::new(kind, (sentence, sentence)));
	match content {
		TimelineItemContent::MembershipChange(member) => {
			let name = member.display_name().unwrap_or_else(|| member.user_id().localpart().to_owned());
			let who = Affected { id: member.user_id().to_owned(), name, avatar: member.avatar_url() };
			describe_membership(member.change()).map(|told| Change { who: Some(who), ..Change::new(Members, told) })
		}
		TimelineItemContent::ProfileChange(profile) => {
			let fallback = || profile.user_id().localpart().to_owned();
			let Some(names) = profile.displayname_change() else {
				return change(Pictures, marked("{name} changed their picture"));
			};
			let avatar = profile.avatar_url_change().and_then(|avatars| avatars.new.clone());
			let who = Affected { id: profile.user_id().to_owned(), name: names.old.clone().unwrap_or_else(fallback), avatar };
			let told = (marked("{name} is now called {new}"), marked("You are now called {new}"));
			let new_name = names.new.clone().unwrap_or_else(fallback);
			Some(Change { who: Some(who), new_name, ..Change::new(Names, told) })
		}
		TimelineItemContent::OtherState(state) => match state.content().event_type().to_string().as_str() {
			"m.room.create" if find_old_room(content).is_some() => news(Notable,
				marked("{name} moved the chat here from an old one"), marked("You moved the chat here from an old one")),
			"m.room.create" => news(Chat, marked("{name} created the chat"), marked("You created the chat")),
			"m.room.name" => news(Chat, marked("{name} renamed the chat"), marked("You renamed the chat")),
			"m.room.topic" => news(Chat, marked("{name} changed the description"), marked("You changed the description")),
			"m.room.avatar" => news(Chat, marked("{name} changed the picture"), marked("You changed the picture")),
			"m.room.tombstone" => {
				news(Notable, marked("{name} moved the chat to a new one"), marked("You moved the chat to a new one"))
			}
			"m.room.encryption" => change(Settings, marked("{name} turned on encryption")),
			"m.room.join_rules" | "m.room.guest_access" => change(Settings, marked("{name} changed who can join")),
			"m.room.history_visibility" => change(Settings, marked("{name} changed who can read older messages")),
			"m.room.power_levels" => change(Settings, marked("{name} changed what members may do")),
			"m.room.pinned_events" => change(Pins, marked("{name} changed the pinned messages")),
			"m.room.canonical_alias" => change(Settings, marked("{name} changed the address of the chat")),
			"m.room.server_acl" => change(Settings, marked("{name} changed which servers can take part")),
			"m.room.third_party_invite" => change(Settings, marked("{name} invited someone by email")),
			"m.space.parent" | "m.space.child" => change(Settings, marked("{name} changed which space the chat is in")),
			_ => change(Settings, marked("{name} changed a setting of the chat")),
		},
		// A call of an older kind, which this app cannot answer
		TimelineItemContent::CallInvite => news(Notable, marked("{name} called"), marked("You called")),
		TimelineItemContent::RtcNotification { declined_by, .. } if declined_by.is_empty() => {
			news(Notable, marked("{name} started a voice chat"), marked("You started a voice chat"))
		}
		TimelineItemContent::RtcNotification { .. } => news(Notable, marked("{name} started a voice chat that was declined"),
			marked("You started a voice chat that was declined")),
		TimelineItemContent::MsgLike(message) => match &message.kind {
			MsgLikeKind::Redacted => change(Deleted, marked("{name} wrote a message that was deleted")),
			MsgLikeKind::Message(message) if matches!(message.msgtype(), MessageType::VerificationRequest(_)) => {
				news(Notable, marked("{name} asked to compare emoji"), marked("You asked to compare emoji"))
			}
			MsgLikeKind::UnableToDecrypt(message) => describe_distrust(message).map(|told| Change::new(Notable, told)),
			MsgLikeKind::Other(_) => Some(Change::new(Notable, UNKNOWN)),
			_ => None,
		},
		// The filter of the timeline never sees these
		TimelineItemContent::FailedToParseMessageLike { event_type, .. } if is_step(&event_type.to_string()) => None,
		TimelineItemContent::FailedToParseState { event_type, .. } if is_step(&event_type.to_string()) => None,
		TimelineItemContent::FailedToParseMessageLike { .. } => Some(Change::new(Notable, UNKNOWN)),
		TimelineItemContent::FailedToParseState { .. } => change(Settings, marked("{name} changed a setting of the chat")),
	}
}

/// Why the change of this kind was made, or an empty text
fn find_reason(item: &EventTimelineItem, kind: ChangeKind) -> String {
	let reason = match item.content() {
		TimelineItemContent::MembershipChange(member) => match member.content() {
			StateEventContentChange::Original { content, .. } => content.reason.as_deref(),
			StateEventContentChange::Redacted(_) => None,
		},
		_ if kind == ChangeKind::Deleted => item.redaction_reason(),
		_ => None,
	};
	markup::to_line(reason.unwrap_or_default())
}

/// The change that an event of a timeline made. Whoever deletes a message or removes a member with a reason wants the
/// others to read it, while a member who comes and goes with one is as much news as any other
pub fn describe_event_change(item: &EventTimelineItem) -> Option<Change> {
	let change = describe_change(item.content())?;
	let reason = find_reason(item, change.kind);
	if reason.is_empty() {
		return Some(change);
	}
	let is_own_act = change.who.as_ref().is_some_and(|who| who.id == item.sender());
	let kind = if is_own_act { change.kind } else { ChangeKind::Notable };

	Some(Change { reason, kind, ..change })
}

/// The position of the newest item that another member has read, since a read receipt marks everything before it
/// as read too
pub fn read_up_to(items: &Vector<Arc<TimelineItem>>, own_user: &UserId) -> Option<usize> {
	items.iter().rposition(|item| {
		item.as_event().is_some_and(|event| event.read_receipts().keys().any(|user| user != own_user))
	})
}

/// Whether the item at the position is the user's own message, sent and read by another member
pub fn is_read(items: &Vector<Arc<TimelineItem>>, position: usize, read_up_to: Option<usize>) -> bool {
	let is_sent_own = |event: &EventTimelineItem| {
		event.is_own() && event.send_state().is_none_or(|state| matches!(state, EventSendState::Sent { .. }))
	};
	read_up_to.is_some_and(|read| position <= read) && items[position].as_event().is_some_and(is_sent_own)
}

/// Any server names any time, and a calendar ends with the year 9999
pub fn describe_time(time: MilliSecondsSinceUnixEpoch) -> i64 {
	const LAST: i64 = 253_370_764_800_000;

	i64::from(time.0).min(LAST)
}

/// The day of the time where the user is
pub fn name_day(time: MilliSecondsSinceUnixEpoch) -> String {
	glib::DateTime::from_unix_local(describe_time(time) / 1000)
		.and_then(|time| time.format("%Y-%m-%d"))
		.map(String::from)
		.unwrap_or_default()
}

/// Who besides its sender and the user has read a message, the first to read it first. A person's receipt moves on to
/// the newest message they read, so the time is 0 and they come last when they read a later one too. The parts are what
/// is loaded of the chat, and one without the message starts after it
fn list_receipts(parts: &[Vector<Arc<TimelineItem>>], event_id: &str, own_user: &UserId) -> Vec<(OwnedUserId, i64)> {
	let is_asked = |event: &EventTimelineItem| event.event_id().is_some_and(|id| id == event_id);
	let parts: Vec<Vec<_>> = parts.iter().map(|part| part.iter().filter_map(|item| item.as_event()).collect()).collect();
	let Some(asked) = parts.iter().flatten().find(|event| is_asked(event)) else { return Vec::new() };
	let mut receipts = HashMap::new();
	for part in &parts {
		let first = part.iter().position(|event| is_asked(event)).unwrap_or(0);
		for event in &part[first..] {
			for (user, receipt) in event.read_receipts().iter().filter(|(user, _)| *user != own_user && *user != asked.sender()) {
				let time = if is_asked(event) { receipt.ts.map(describe_time).unwrap_or_default() } else { 0 };
				receipts.entry(user.clone()).or_insert(time);
			}
		}
	}
	let mut receipts: Vec<_> = receipts.into_iter().collect();
	receipts.sort_by(|(user, time), (other, later)| (*time == 0, time, user).cmp(&(*later == 0, later, other)));
	receipts
}

/// Tells who has read a message in a "readers" event, with only the first of them named and all of them counted. The
/// newest messages, where most receipts are, are apart from those that show after a jump to an old message
pub async fn find_readers(timeline: Arc<Timeline>, newest: Option<Arc<Timeline>>, event_id: String, most: usize,
	events: EventSink) {
	let room = timeline.room();
	let mut parts = vec![timeline.items().await];
	if let Some(newest) = newest {
		parts.push(newest.items().await);
	}
	let receipts = list_receipts(&parts, &event_id, room.own_user_id());
	let mut people = Vec::new();
	for (user, time) in receipts.iter().take(most) {
		let mut person = describe_member_of(room, user).await;
		person["time"] = json!(time);
		people.push(person);
	}
	tell_readers(&events, &event_id, people, receipts.len());
}

pub fn tell_readers(events: &EventSink, event_id: &str, people: Vec<Value>, count: usize) {
	events.send(json!({"event": "readers", "event-id": event_id, "people": people,
		"count": i64::try_from(count).unwrap_or(i64::MAX)}));
}

/// A person as the chat knows them, without asking the server
pub async fn describe_member_of(room: &Room, user: &UserId) -> Value {
	let member = room.get_member_no_sync(user).await.ok().flatten();
	let name = member.as_ref().and_then(|member| member.display_name());

	describe_person(user, name, member.as_ref().and_then(|member| member.avatar_url()))
}

pub fn add_fields(value: &mut Value, added: Value) {
	if let (Some(fields), Value::Object(added)) = (value.as_object_mut(), added) {
		fields.extend(added);
	}
}

/// The words of a message, or the caption of its media
pub struct Written {
	/// Without any formatting
	pub text: String,
	markup: Markup,
}

impl Written {
	fn plain(text: String) -> Self {
		Self { markup: markup::from_plain(&text), text }
	}

	/// The words as fields of the message's row
	pub fn describe(&self) -> Value {
		let describe = |blocks: &[Block]| -> Vec<Value> {
			blocks.iter().map(|block| {
				let pictures: Vec<String> = block.pictures.iter().map(|address| describe_emoji(address)).collect();
				let mut described = json!({"is-quote": block.kind == Kind::Quote, "markup": block.markup, "pictures": pictures});
				if block.kind == Kind::Code {
					described["language"] = json!(block.language);
				}
				if let Kind::Cell { row, column, is_heading } = block.kind {
					described["row"] = json!(row);
					described["column"] = json!(column);
					described["is-heading"] = json!(is_heading);
				}
				described
			}).collect()
		};

		json!({"text": self.text, "blocks": describe(&self.markup.shown), "revealed-blocks": describe(&self.markup.revealed)})
	}
}

/// The place as a link to a map of it, or as its words alone when its address says no place
fn describe_location(location: &LocationMessageEventContent) -> Written {
	let text = places::name(location);

	match Coordinates::read(location.geo_uri()) {
		Some(place) => Written { markup: markup::from_place(&text, &place.link()), text },
		None => Written::plain(text),
	}
}

/// The place where a live share is now as a link to a map of it, or as words alone while it has none
fn describe_share(share: &LiveLocationState) -> Written {
	let text = gettext(if share.is_live() { marked("Live location") } else { marked("Live location ended") });

	match find_shared(share) {
		Some(place) => Written { markup: markup::from_place(&text, &place.link()), text },
		None => Written::plain(text),
	}
}

fn find_shared(share: &LiveLocationState) -> Option<Coordinates> {
	share.latest_location().and_then(|location| Coordinates::read(location.geo_uri()))
}

fn describe_place(place: Coordinates) -> Value {
	json!({"place-link": place.link(), "latitude": place.latitude, "longitude": place.longitude})
}

/// The fields of a live share, whose words the app writes, since they change once the time is up
fn describe_live_map(share: &LiveLocationState) -> Value {
	let end = i64::from(share.ts().0).saturating_add(i64::try_from(share.timeout().as_millis()).unwrap_or(i64::MAX));
	let mut map = find_shared(share).map(describe_place).unwrap_or_else(|| json!({}));

	add_fields(&mut map, json!({
		"is-live-place": true,
		"live-until": if share.is_live() { end } else { 0 },
		"place-time": share.latest_location().map_or(0, |location| i64::from(location.ts().0)),
	}));
	map
}

/// The fields that show a map in place of the link to one
pub fn describe_map(item: &TimelineItem) -> Option<Value> {
	if let Some(share) = item.as_event()?.content().as_live_location_state() {
		return Some(describe_live_map(share));
	}
	let MessageType::Location(location) = item.as_event()?.content().as_message()?.msgtype() else { return None };
	let place = Coordinates::read(location.geo_uri())?;
	let words = places::read_words(location);
	let mut map = describe_place(place);

	add_fields(&mut map, json!({"is-place-of-sender": location.asset_type() == AssetType::Self_}));
	add_fields(&mut map, Written::plain(words).describe());
	Some(map)
}

/// The web page that a message links to first
pub fn find_link(item: &TimelineItem) -> Option<String> {
	describe_written(item.as_event()?.content(), "").markup.link
}

/// The fields that show a GIF in place of its address, for a message that holds nothing else
pub fn describe_gif(item: &TimelineItem) -> Option<Value> {
	let MessageType::Text(text) = item.as_event()?.content().as_message()?.msgtype() else { return None };
	let mut gif = is_gif(&text.body).then(|| describe_web_picture(&text.body))?;

	add_fields(&mut gif, Written::plain(String::new()).describe());
	add_fields(&mut gif, json!({"is-gif": true, "is-editable": false}));
	Some(gif)
}

/// The words of a message as they were typed, and as HTML when it has them so
pub fn find_words(message: &MessageType) -> (&str, Option<&str>) {
	let (source, formatted) = match message {
		MessageType::Text(text) => (text.body.as_str(), text.formatted.as_ref()),
		MessageType::Notice(notice) => (notice.body.as_str(), notice.formatted.as_ref()),
		MessageType::Emote(emote) => (emote.body.as_str(), emote.formatted.as_ref()),
		MessageType::Image(_) | MessageType::Video(_) | MessageType::Audio(_) | MessageType::File(_) => {
			find_caption(message).unwrap_or_default()
		}
		_ => (message.body(), None),
	};
	let is_html = |formatted: &&FormattedBody| formatted.format == MessageFormat::Html;

	(source, formatted.filter(is_html).map(|formatted| formatted.body.as_str()))
}

fn describe_written(content: &TimelineItemContent, sender: &str) -> Written {
	if content.is_sticker() {
		return Written::plain(String::new());
	}
	if let Some(share) = content.as_live_location_state() {
		return describe_share(share);
	}
	let Some(message) = content.as_message() else {
		return Written::plain(describe_content(content));
	};
	describe_words(message.msgtype(), sender)
}

pub fn describe_words(message: &MessageType, sender: &str) -> Written {
	if let MessageType::Location(location) = message {
		return describe_location(location);
	}
	// Its own text says that this app cannot compare
	if matches!(message, MessageType::VerificationRequest(_)) {
		return Written::plain(gettext("Asked to compare emoji"));
	}
	let (source, html) = find_words(message);
	// HTML that shows nothing stands behind the plain words, so no message with words is empty
	let shown = html.map(|html| (markup::plain_from_html(html), html)).filter(|(text, _)| !text.is_empty());
	let mut written = match shown {
		Some((text, html)) => {
			Written { text, markup: markup::from_html(html) }
		}
		None => Written { text: source.to_owned(), markup: markup::from_plain(source) },
	};
	if matches!(message, MessageType::Emote(_)) {
		written.text = format!("{sender} {}", written.text);
		written.markup.name_actor(sender);
	}
	written
}

/// The words of a message as the user writes them, for a change of them
pub fn read_typed(message: &MessageType) -> String {
	let (source, html) = find_words(message);
	let written = || markup::markdown_from_html(&write_whole_html(source));
	// The plain words do not tell what a spoiler hides, and other apps have other signs
	let typed = html.map(markup::markdown_from_html).filter(|typed| !typed.is_empty() && *typed != written());
	let start = if matches!(message, MessageType::Emote(_)) { ACTION } else { "" };

	[start, typed.as_deref().unwrap_or(source)].concat()
}

/// Whether the message has anything to show, which one that only another app understands lacks. Every message of the
/// chat is asked on each change, so only one without plain words has its HTML read
pub fn says_anything(content: &TimelineItemContent) -> bool {
	let has_words = || match content.as_message().map(|message| find_words(message.msgtype())) {
		Some((source, html)) => !source.is_empty() || html.is_some_and(|html| !markup::plain_from_html(html).is_empty()),
		None => !describe_content(content).is_empty(),
	};

	has_words() || crate::media::describe_media(content).is_some()
}

fn find_sender_avatar(item: &EventTimelineItem) -> Option<&MxcUri> {
	match item.sender_profile() {
		TimelineDetails::Ready(profile) => profile.avatar_url.as_deref(),
		_ => None,
	}
}

/// A poll and a place have no words to change
fn has_words(content: &TimelineItemContent) -> bool {
	content.as_message().is_some_and(|message| !matches!(message.msgtype(), MessageType::Location(_)))
}

/// One emoji written as a message of its own, never the caption of a picture or file
fn is_single_emoji(item: &EventTimelineItem) -> bool {
	item.contains_only_emojis()
		&& item.content().as_message().is_some_and(|message| {
			matches!(message.msgtype(), MessageType::Text(text) if text.body.trim().graphemes(true).count() == 1)
		})
}

/// How many bytes of a file went up, and of how many
#[derive(Clone, Copy, Default, PartialEq)]
pub struct Upload {
	pub sent: i64,
	pub total: i64,
}

/// How far the file of the message is, or None when the message is sent or has no file to upload
pub fn find_upload(item: &EventTimelineItem) -> Option<Upload> {
	let Some(EventSendState::NotSentYet { progress }) = item.send_state() else { return None };
	// A file that is up keeps its last progress until the message with it is sent
	if let Some(known) = progress.as_ref().map(|upload| upload.progress).filter(|progress| progress.total > 0) {
		return Some(Upload { sent: known.current as i64, total: known.total as i64 });
	}
	crate::media::find_waiting_size(item.content()).map(|size| Upload { sent: 0, total: size })
}

/// A message that singles the user out comes with what does so in it
pub fn describe_event(item: &EventTimelineItem, own_user: &UserId, is_read: bool, mentions: Option<&Mentions>) -> Value {
	let sender = describe_profile_name(item.sender_profile(), item.sender().localpart());
	// After a passing failure, such as a lost connection, the message goes out by itself
	let is_sending = matches!(item.send_state(),
		Some(EventSendState::NotSentYet { .. } | EventSendState::SendingFailed { is_recoverable: true, .. }));
	let failed = matches!(item.send_state(), Some(EventSendState::SendingFailed { is_recoverable: false, .. }));
	let upload = find_upload(item).unwrap_or_default();
	let time = describe_time(item.timestamp());
	if let Some(change) = describe_event_change(item) {
		let (id, name, avatar) = match &change.who {
			Some(who) => (who.id.as_ref(), who.name.as_str(), who.avatar.as_deref()),
			None => (item.sender(), sender.as_str(), find_sender_avatar(item)),
		};
		// Whoever moved the chat was in the old room, so their server knows it
		let old_room = find_old_room(item.content()).map(|old| old.matrix_to_uri_via([item.sender().server_name().to_owned()]));
		return json!({"kind": "change", "text": change.tell(name, false), "markup": change.link(name), "time": time,
			"sender-id": id.as_str(), "sender": name, "avatar": describe_avatar(avatar),
			"old-room": old_room.map(|link| link.to_string()).unwrap_or_default()});
	}
	let media = crate::media::describe_media(item.content());
	let mut written = describe_written(item.content(), &sender);
	let poll = item.content().as_poll().map(|poll| {
		let (fields, state) = describe_poll(poll, own_user);
		// The question and the answers stand above this line
		written.markup = markup::from_plain(&state);
		fields
	});
	if let Some(mentions) = mentions {
		written.markup.mark_mentions(mentions);
	}
	let is_edited = item.content().as_message().is_some_and(|message| message.is_edited())
		|| item.content().as_poll().is_some_and(PollState::is_edit);
	let reply_id = item.content().in_reply_to().map(|reply| reply.event_id.to_string()).unwrap_or_default();
	let (reply_sender_id, reply_sender, reply_text) = describe_reply(item.content());
	let reactions: Vec<Value> = item
		.reactions()
		.iter()
		.map(|(key, senders)| {
			let is_own = senders.contains_key(own_user);
			let picture = key.starts_with("mxc://").then(|| describe_emoji(key));
			json!({"key": key, "picture": picture.unwrap_or_default(), "count": senders.len() as i64, "is-own": is_own})
		})
		.collect();
	let lone_emoji = written.markup.count_lone_emoji();
	let is_editable = item.is_editable() && has_words(item.content());
	let mut value = json!({
		"kind": "message",
		"event-id": item.event_id().map(|id| id.as_str()).unwrap_or_default(),
		"transaction": item.transaction_id().map(|id| id.as_str()).unwrap_or_default(),
		"reply-id": reply_id,
		"reply-sender-id": reply_sender_id,
		"reply-sender": reply_sender,
		"reply-text": reply_text,
		"summary": describe_content(item.content()),
		"reactions": reactions,
		"sender-id": item.sender().as_str(),
		"sender": sender,
		"avatar": describe_avatar(find_sender_avatar(item)),
		"is-emoji-only": item.contains_only_emojis() || lone_emoji > 0,
		"is-single-emoji": is_single_emoji(item) || (lone_emoji == 1 && media.is_none()),
		"is-mention": mentions.is_some(),
		"time": time,
		"is-sticker": item.content().is_sticker(),
		"is-own": item.is_own(),
		"is-editable": is_editable,
		"is-sending": is_sending,
		"upload-sent": upload.sent,
		"upload-total": upload.total,
		"failed": failed,
		"is-edited": is_edited,
		"is-read": is_read,
		"is-encrypted-failure": item.content().as_unable_to_decrypt().is_some(),
	});
	if let Some(message) = item.content().as_message().filter(|_| is_editable) {
		value["source"] = json!(read_typed(message.msgtype()));
	}
	if let Some(poll) = poll {
		value["poll"] = poll;
	}
	for part in [Some(written.describe()), media].into_iter().flatten() {
		add_fields(&mut value, part);
	}
	value
}

/// Who wrote the message this one answers, by ID and name, and what it said, or empty texts when it answers none or
/// the message has not loaded yet
fn describe_reply(content: &TimelineItemContent) -> (String, String, String) {
	match content.in_reply_to().map(|reply| reply.event) {
		Some(TimelineDetails::Ready(event)) => (
			event.sender.to_string(),
			describe_profile_name(&event.sender_profile, event.sender.localpart()),
			describe_content(&event.content),
		),
		_ => (String::new(), String::new(), String::new()),
	}
}

/// A reply arrives without the message it answers when that one is not loaded, so the engine fetches it, and the
/// timeline sends the reply again once it is there
pub fn fetch_missing_reply(timeline: &Arc<Timeline>, item: &TimelineItem, events: &EventSink) {
	let Some(event) = item.as_event() else { return };
	let is_missing = matches!(event.content().in_reply_to().map(|reply| reply.event), Some(TimelineDetails::Unavailable));
	let Some(event_id) = event.event_id().filter(|_| is_missing).map(ToOwned::to_owned) else { return };
	let (timeline, events) = (timeline.clone(), events.clone());
	tokio::spawn(async move {
		if let Err(error) = timeline.fetch_details_for_event(&event_id).await {
			events.log(&format!("the message a reply answers did not load: {error}"));
		}
	});
}

pub fn describe_item(item: &TimelineItem, own_user: &UserId, is_read: bool, mentions: Option<&Mentions>) -> Value {
	let mut value = match item.kind() {
		TimelineItemKind::Event(event) => describe_event(event, own_user, is_read, mentions),
		TimelineItemKind::Virtual(VirtualTimelineItem::DateDivider(time)) => {
			json!({"kind": "day", "time": describe_time(*time)})
		}
		TimelineItemKind::Virtual(VirtualTimelineItem::ReadMarker) => json!({"kind": "read-marker"}),
		TimelineItemKind::Virtual(VirtualTimelineItem::TimelineStart) => json!({"kind": "start"}),
	};
	value["id"] = json!(item.unique_id().0);
	value
}

/// Tells the others that the user types, or stopped, which the SDK sends only when the server would forget it
pub async fn send_typing_notice(room: Room, is_typing: bool, events: EventSink) {
	if let Err(error) = room.typing_notice(is_typing).await {
		events.log(&format!("the typing notice did not go out: {error}"));
	}
}

fn receipt_type(is_private: bool) -> ReceiptType {
	if is_private { ReceiptType::ReadPrivate } else { ReceiptType::Read }
}

/// Tells the server that the user read the chat up to this event, and tries again until the server hears of it
pub async fn mark_read(timeline: Arc<Timeline>, read: Option<OwnedEventId>, is_private: bool, events: EventSink) {
	let room = timeline.room();
	let mut patience = Patience::new();
	// A thread counts its messages apart from the chat
	let number = if timeline.is_threaded() { None } else { Some(just_read::add(room)) };
	let is_waiting = || number.is_some_and(|number| just_read::is_waiting(room, number));
	let (mut sent, ()) = tokio::join!(timeline.mark_as_read(receipt_type(is_private)), list_anew(room));

	while let Err(error) = sent {
		events.log(&format!("the chat could not be marked read: {error}"));
		if is_final(&error) && is_waiting() {
			just_read::forget(room);
			return list_anew(room).await;
		}
		patience.wait().await;
		let Some(read) = read.clone().filter(|_| is_waiting()) else { return };
		// Newer messages may have come since, which the user has not seen
		sent = timeline.send_single_receipt(receipt_type(is_private), read).await;
	}
}

/// Moves the line above the new messages once the user leaves the chat or its window, since it stays in place while they
/// read. A thread has no such line
pub async fn move_new_line(timeline: Arc<Timeline>, seen: OwnedEventId, events: EventSink) {
	if timeline.is_threaded() {
		return;
	}
	if let Err(error) = timeline.send_single_receipt(ReceiptType::FullyRead, seen).await {
		events.log(&format!("the place in the chat could not be kept: {error}"));
	}
}

pub fn is_new_line(item: &TimelineItem) -> bool {
	matches!(item.kind(), TimelineItemKind::Virtual(VirtualTimelineItem::ReadMarker))
}

pub async fn shows_new_line(timeline: &Timeline) -> bool {
	timeline.items().await.iter().any(|item| is_new_line(item))
}

/// The events that the user read last by each kind of receipt, the latest first. An app may send only one of the kinds, and
/// the line above the new messages moves later than all of them
async fn list_read(timeline: &Timeline) -> matrix_sdk::Result<Vec<OwnedEventId>> {
	let (room, own_user) = (timeline.room(), timeline.room().own_user_id());
	let mut receipts: Vec<_> = timeline.latest_user_read_receipt(own_user).await.into_iter().collect();
	// What the receipt is for may have no row, such as a reaction, while the message over it does
	if let (Some(latest), Some(shown)) =
		(receipts.first_mut(), timeline.latest_user_read_receipt_timeline_event_id(own_user).await) {
		latest.0 = shown;
	}
	for kind in [KeptReceipt::Read, KeptReceipt::ReadPrivate] {
		receipts.extend(room.load_user_receipt(kind, &ReceiptThread::Unthreaded, own_user).await?);
	}
	receipts.sort_by_key(|(_, receipt)| std::cmp::Reverse(receipt.ts));
	let mut read: Vec<OwnedEventId> = receipts.into_iter().map(|(id, _)| id).collect();
	if read.is_empty() {
		read.extend(timeline.fully_read_event_id());
	}
	read.dedup();
	Ok(read)
}

/// Whether the line above the new messages is loaded, and no receipt is for a message of others under it
async fn has_line(timeline: &Timeline, read: &[OwnedEventId]) -> bool {
	let items = timeline.items().await;
	let is_later = |item: &Arc<TimelineItem>| {
		item.as_event().is_some_and(|event| event.event_id().is_some_and(|id| read.iter().any(|read| read == id)))
	};
	let Some(line) = items.iter().position(|item| is_new_line(item)) else { return false };
	let Some(last) = items.iter().rposition(is_later) else { return true };

	!items.iter().take(last + 1).skip(line).any(|item| item.as_event().is_some_and(|event| !event.is_own()))
}

/// The event that the server keeps the line above the new messages under
async fn fetch_line(room: &Room) -> Result<OwnedEventId, Failure> {
	let request = get_room_account_data::v3::Request::new(
		room.own_user_id().to_owned(), room.room_id().to_owned(), RoomAccountDataEventType::FullyRead);
	let line = room.client().send(request).await?.account_data.deserialize_as_unchecked::<FullyReadEventContent>()?;

	Ok(line.event_id)
}

/// Puts the line under this event, and waits until the server says so. The server never moves it back, so it stays where
/// it is when the user has read further than this
async fn put_line(timeline: &Timeline, read: &EventId) -> Result<(), Failure> {
	let mut line = timeline.subscribe_fully_read_event_id();
	if timeline.fully_read_event_id().as_deref() == Some(read) {
		return Ok(());
	}
	timeline.room().send_single_receipt(ReceiptType::FullyRead, ReceiptThread::Unthreaded, read.to_owned()).await?;
	if fetch_line(timeline.room()).await? != read {
		return Ok(());
	}
	while line.next().await.ok_or("the chat closed")?.as_deref() != Some(read) {}
	Ok(())
}

/// The last event that shows in the chat up to the one read, which may be a reaction, or an answer in a thread
async fn find_shown(room: &Room, read: &EventId) -> Result<OwnedEventId, Failure> {
	let rules = room.clone_info().room_version_rules_or_default();
	let is_shown = |event: &&TimelineEvent| {
		extract_thread_root(event.raw()).is_none() && event.raw().deserialize().is_ok_and(|event| has_row(&event, &rules))
	};
	// This device has most of them
	if is_shown(&&room.load_or_fetch_event(read, None).await?) {
		return Ok(read.to_owned());
	}
	let place = room.event_with_context(read, true, uint!(100), None).await?;
	let shown = place.events_before.iter().find(is_shown);

	Ok(shown.and_then(|event| event.event_id()).ok_or("nothing shows there")?.to_owned())
}

async fn is_line_in_thread(chat: &Timeline) -> bool {
	let Some(line) = chat.fully_read_event_id() else { return false };
	chat.room().load_or_fetch_event(&line, None).await.is_ok_and(|event| extract_thread_root(event.raw()).is_some())
}

/// Loads the chat back to where the user stopped reading, or opens the part around it, whichever is there first. What this
/// device has is there at once, while a long way back takes many pages
async fn reach(chat: &Timeline, read: &EventId) -> Result<Option<Arc<Timeline>>, Failure> {
	let shown = find_shown(chat.room(), read).await?;
	let load = async {
		if !load_back_to(chat, &shown).await? {
			return Err("the chat ends before it".into());
		}
		put_line(chat, &shown).await?;
		Ok(None)
	};
	// A part leaves out all threads, and the server never moves the line back out of one
	if is_line_in_thread(chat).await {
		return load.await;
	}
	let open = async {
		let part = open_around(chat.room().clone(), shown.clone()).await?;
		put_line(&part, &shown).await?;
		if !shows_new_line(&part).await {
			return Err("the line is further on than the part".into());
		}
		Ok(Some(part))
	};
	let (reached, _) = select_ok([load.boxed(), open.boxed()]).await?;

	Ok(reached)
}

/// Puts the line where the user stopped reading. Returns the part of the chat around it when the chat has not loaded it
pub async fn find_new(chat: &Timeline, read: Vec<OwnedEventId>) -> Result<Option<Arc<Timeline>>, Failure> {
	let mut failure = "no receipt is for a message of the chat".into();
	for read in read {
		if chat.item_by_event_id(&read).await.is_some() {
			put_line(chat, &read).await?;
			return Ok(None);
		}
		match reach(chat, &read).await {
			Ok(part) => return Ok(part),
			Err(error) => failure = error,
		}
	}
	Err(failure)
}

/// A receipt for the newest message covers the whole chat on the server. The library counts the messages outside threads on
/// its own, and finds no receipt that lies in a thread, so the newest one outside gets a receipt too
async fn send_receipts(room: &Room, is_private: bool) -> Result<(), Failure> {
	let mut options = MessagesOptions::backward();
	options.limit = 1u32.into();
	let page = room.messages(options).await?;
	let Some(newest) = page.chunk.first() else { return Ok(()) };

	if extract_thread_root(newest.raw()).is_some() && let Some(outside) = find_newest_outside(room).await? {
		room.send_single_receipt(receipt_type(is_private), ReceiptThread::Main, outside).await?;
	}
	if let Some(id) = newest.event_id() {
		room.send_single_receipt(receipt_type(is_private), ReceiptThread::Unthreaded, id.to_owned()).await?;
		room.send_single_receipt(ReceiptType::FullyRead, ReceiptThread::Unthreaded, id.to_owned()).await?;
	}
	Ok(())
}

/// Marks a chat read from the chat list, without opening it
pub async fn mark_room_read(room: Room, is_private: bool, events: EventSink) {
	just_read::add(&room);
	let (sent, ()) = tokio::join!(send_receipts(&room, is_private), list_anew(&room));
	if let Err(error) = sent {
		just_read::forget(&room);
		list_anew(&room).await;
		events.notice(events.explain(gettext("The chat could not be marked as read."), error));
	}
}

/// The timelines of the chats opened last, so going back to one of them shows it at once
#[derive(Default)]
pub struct RecentTimelines(Vec<Arc<Timeline>>);

impl RecentTimelines {
	const KEPT: usize = 20;

	/// The kept timeline of the room, or a new one
	pub async fn take(&mut self, room: &Room) -> Result<Arc<Timeline>, matrix_sdk_ui::timeline::Error> {
		let kept = self.0.iter().position(|timeline| timeline.room().room_id() == room.room_id());
		// Thread replies live in their thread, one click away from their first message
		let timeline = match kept {
			Some(index) => self.0.remove(index),
			None => build_timeline(room, TimelineFocus::Live { hide_threaded_events: true }).await?,
		};
		self.0.truncate(Self::KEPT - 1);
		self.0.insert(0, timeline.clone());
		Ok(timeline)
	}

	pub fn find(&self, room: &Room) -> Option<&Arc<Timeline>> {
		self.0.iter().find(|timeline| timeline.room().room_id() == room.room_id())
	}

	/// The message as its chat has it
	async fn find_item(&self, room: &Room, event_id: &EventId) -> Option<Arc<TimelineItem>> {
		let timeline = self.find(room)?;
		let is_wanted = |item: &Arc<TimelineItem>| item.as_event().and_then(|event| event.event_id()) == Some(event_id);

		timeline.items().await.into_iter().rev().find(is_wanted)
	}
}

/// Whether the event is more than a change of another one, also when its kind is unknown
fn stands_alone(event: &AnySyncTimelineEvent) -> bool {
	use AnyMessageLikeEventContent::*;
	let AnySyncTimelineEvent::MessageLike(event) = event else { return true };

	match event.original_content() {
		None | Some(RoomRedaction(_) | Reaction(_) | UnstablePollStart(_) | UnstablePollResponse(_) | UnstablePollEnd(_)
			| Beacon(_) | RtcDecline(_)) => false,
		Some(RoomMessage(message)) => !matches!(message.relates_to, Some(Relation::Replacement(_))),
		Some(_) => true,
	}
}

/// The app decides which changes show, since the user can ask for every one
fn has_row(event: &AnySyncTimelineEvent, rules: &RoomVersionRules) -> bool {
	(default_event_filter(event, rules) || stands_alone(event)) && !is_step(&event.event_type().to_string())
}

async fn build_timeline(room: &Room, focus: TimelineFocus) -> Result<Arc<Timeline>, matrix_sdk_ui::timeline::Error> {
	let timeline = room
		.timeline_builder()
		.with_focus(focus)
		// A receipt for an event that has no row, such as a deletion, moves to the row over it only when the filter leaves
		// that event out
		.event_filter(has_row)
		.track_read_marker_and_receipts(TimelineReadReceiptTracking::MessageLikeEvents)
		.build()
		.await?;

	Ok(Arc::new(timeline))
}

/// Where the open chat stands after a request for a part of it
#[derive(Clone, Copy, PartialEq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Place {
	End,
	/// Around a message far from the end, with a gap between them
	Apart,
	/// The message is not there, so the chat stays as it was
	Missing,
}

pub fn send_part(events: &EventSink, open: i64, place: Place) {
	events.send(json!({"event": "part", "open": open, "place": place}));
}

/// Where the message is
pub enum Found {
	Loaded,
	Apart(Arc<Timeline>),
	Nowhere,
}

/// Loads the timeline back to the message, and returns whether it has it. A page counts as loaded a moment before the
/// timeline has its messages, so the last one gets some time to bring them
async fn load_back_to(timeline: &Timeline, target: &EventId) -> Result<bool, matrix_sdk_ui::timeline::Error> {
	const PAGE_EVENTS: u16 = 100;
	const LONGEST_WAIT: Duration = Duration::from_secs(2);
	let (_, changes) = timeline.subscribe().await;
	let mut has_all = false;

	pin_mut!(changes);
	while timeline.item_by_event_id(target).await.is_none() {
		if !has_all {
			has_all = timeline.paginate_backwards(PAGE_EVENTS).await?;
		} else if !matches!(tokio::time::timeout(LONGEST_WAIT, changes.next()).await, Ok(Some(_))) {
			return Ok(false);
		}
	}
	Ok(true)
}

/// Finds the message in the open timeline, or else what stands around it on the server. A thread has no such parts, so
/// it loads up to the message
pub async fn find_message(timeline: Arc<Timeline>, thread: Option<OwnedEventId>, target: OwnedEventId,
	events: &EventSink) -> Found {
	if thread.is_some() {
		return match load_back_to(&timeline, &target).await {
			Ok(true) => Found::Loaded,
			Ok(false) => Found::Nowhere,
			Err(error) => {
				events.log(&format!("a thread did not load up to a message: {error}"));
				Found::Nowhere
			}
		};
	}
	if timeline.item_by_event_id(&target).await.is_some() {
		return Found::Loaded;
	}
	match open_around(timeline.room().clone(), target).await {
		Ok(timeline) => Found::Apart(timeline),
		Err(error) => {
			events.log(&format!("a message did not load: {error}"));
			Found::Nowhere
		}
	}
}

/// Opens what stands around the message on the server. The library never opens it again after a time that failed or was
/// cut off, so the server first has to answer for the message, and the opening then runs to its end by itself
pub async fn open_around(room: Room, target: OwnedEventId) -> Result<Arc<Timeline>, Failure> {
	const EVENTS: u16 = 100;
	let thread_mode = TimelineEventFocusThreadMode::Automatic { hide_threaded_events: true };
	room.event(&target, None).await?;
	let focus = TimelineFocus::Event { target, num_context_events: EVENTS, thread_mode };

	Ok(tokio::spawn(async move { build_timeline(&room, focus).await }).await??)
}

/// The chat's own timeline, or the thread under the message with the thread's ID. A thread is opened anew each
/// time, since it is one click from its chat, which stays kept. While the line above the new messages is not where the user
/// stopped reading, the chat shows nothing until it is asked for its rows, and what they read last is returned
pub async fn open_timeline(
	recent: &mut RecentTimelines,
	room: Room,
	thread: Option<OwnedEventId>,
	open: i64,
	choices: watch::Receiver<Shown>,
	statuses: Statuses,
	events: EventSink,
) -> Result<(OpenTimeline, Vec<OwnedEventId>), String> {
	let has_new = thread.is_none() && just_read::count_unread(&room).messages > 0;
	let (opened, head) = match thread.clone() {
		Some(thread_id) => {
			let head = recent.find_item(&room, &thread_id).await;
			(build_timeline(&room, TimelineFocus::Thread { thread_id }).await, Some(head))
		}
		None => (recent.take(&room).await, None),
	};
	let timeline = opened.map_err(|error| events.plain(gettext("The chat could not be opened.\nTry again."), error))?;
	let mut read = Vec::new();
	if has_new {
		read = list_read(&timeline).await.unwrap_or_else(|error| {
			events.log(&format!("where the new messages start is not known: {error}"));
			Vec::new()
		});
	}
	let opening = if let Some(head) = head {
		Opening::Head(head)
	} else if read.is_empty() {
		Opening::Newest
	} else if has_line(&timeline, &read).await {
		read.clear();
		Opening::New
	} else {
		Opening::Held
	};
	if matches!(opening, Opening::New | Opening::Held) {
		// Before its rows, so the app holds them back until the line is among them
		events.send(json!({"event": "new-messages", "open": open, "count": just_read::count_unread(timeline.room()).messages}));
	}
	Ok((follow_timeline(timeline, thread, opening, open, choices, statuses, events), read))
}

pub fn follow_timeline(timeline: Arc<Timeline>, thread: Option<OwnedEventId>, opening: Opening, open: i64,
	choices: watch::Receiver<Shown>, statuses: Statuses, events: EventSink) -> OpenTimeline {
	let room = timeline.room().clone();
	let members = timeline.clone();
	let (requests, asked) = unbounded_channel();
	let is_whole = matches!(opening, Opening::Newest | Opening::New | Opening::Held);
	let extent = if is_whole { Extent::Whole } else { Extent::Part };
	let (threads, thread_work) = follow_threads(room.clone(), extent, events.clone());
	let tasks = [
		// First, so a chat the user cannot write in never shows a box to write in
		tokio::spawn(follow_rights(room.clone(), open, events.clone())),
		tokio::spawn(follow_rows(timeline.clone(), opening, open, choices, asked, threads, events.clone())),
		tokio::spawn(thread_work),
		tokio::spawn(follow_pinned(room.clone(), open, events.clone())),
		tokio::spawn(follow_direct(timeline.clone(), statuses)),
		tokio::spawn(follow_packs(room.clone(), open, events.clone())),
		tokio::spawn(follow_open_room(room.clone(), events.clone())),
		tokio::spawn(follow_trust(timeline.clone(), events.clone())),
		// The server only sends who wrote lately, so everyone else gets their name and picture once all members are here
		tokio::spawn(async move { members.fetch_members().await }),
	];
	OpenTimeline { timeline, thread, seen: None, tasks, requests }
}

/// What the user does to a message that is already in the chat
pub enum MessageChange {
	ToggleReaction(String),
	SetPinned(bool),
}

/// Marks one message, and what came before it in its chat or thread, as read
async fn mark_answered(room: &Room, thread: Option<OwnedEventId>, id: OwnedEventId, is_private: bool)
	-> matrix_sdk::Result<()> {
	let place = thread.map_or(ReceiptThread::Main, ReceiptThread::Thread);
	room.send_single_receipt(receipt_type(is_private), place, id).await?;
	if room.is_marked_unread() {
		room.set_unread_flag(false).await?;
	}
	Ok(())
}

/// Sends a message to a chat or thread that may not be open, and says whether it went out. When it could not, the text
/// goes to the draft there and a "message-blocked" event tells why
pub async fn send_elsewhere(room: &Room, thread: Option<OwnedEventId>, answered: Option<OwnedEventId>, text: &str,
	events: &EventSink) -> bool {
	let give_back = async |reason: String| {
		let about = answered.clone().map(About::Answered);
		give_back(room.clone(), thread.clone(), text.to_owned(), about, events.clone()).await;
		events.send(json!({"event": "message-blocked", "room": room.room_id().as_str(), "reason": reason}));
		false
	};
	if room.state() != RoomState::Joined {
		return give_back(gettext("This chat is not available.")).await;
	}
	if let Some(block) = find_block(room, events).await {
		return give_back(block).await;
	}
	let content = compose(room, text, false, events).await;
	let message = if let Some(id) = &answered {
		let enforce_thread =
			if thread.is_some() { EnforceThread::Threaded(ReplyWithinThread::Yes) } else { EnforceThread::Unthreaded };
		let answered = Answered { event_id: id.clone(), enforce_thread, add_mentions: AddMentions::Yes };
		room.make_reply_event(content.clone(), answered).await.unwrap_or_else(|error| {
			events.log(&format!("the message a reply answers did not load: {error}"));
			content.with_relation(relate(thread.as_ref(), Some(id.clone())))
		})
	} else {
		content.with_relation(relate(thread.as_ref(), None))
	};
	if let Err(error) = room.send_queue().send(message.into()).await {
		return give_back(events.plain(gettext("The message could not be sent."), error)).await;
	}
	crate::emoji::count_sent(room.client(), text, events.clone());
	true
}

/// Only a group has others writing in between, so only there the answer names its message
pub async fn answer(room: Room, thread: Option<OwnedEventId>, id: OwnedEventId, text: String, is_private: bool,
	events: EventSink) {
	let is_plain = thread.is_some() || room.is_direct().await.unwrap_or_default();
	if !send_elsewhere(&room, thread.clone(), (!is_plain).then(|| id.clone()), &text, &events).await {
		return;
	}
	// The next message to this chat waits for this one, never for the server
	tokio::spawn(async move {
		if let Err(error) = mark_answered(&room, thread, id, is_private).await {
			events.log(&format!("an answered message could not be marked read: {error}"));
		}
	});
}

/// A message goes away at once also where new ones have to wait, since nobody can read more by it, and never waits behind
/// one that failed
async fn delete(room: &Room, id: &EventId, reason: Option<&str>) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
	if is_held(room).await? || is_blocked(room).await? {
		room.redact(id, reason, None).await?;
	} else {
		room.send_queue().redact(id.to_owned(), reason).await?;
	}
	Ok(())
}

pub async fn redact(room: Room, event_ids: Vec<String>, reason: String, events: EventSink) {
	let reason = Some(reason.trim()).filter(|reason| !reason.is_empty());
	for id in event_ids.iter().filter_map(|id| EventId::parse(id).ok()) {
		if let Err(error) = delete(&room, &id, reason).await {
			let failure = if event_ids.len() == 1 {
				gettext("The message could not be deleted.")
			} else {
				gettext("Some messages could not be deleted.")
			};
			return events.notice_failure(failure, error);
		}
		events.send(json!({"event": "deleted", "event-id": id.as_str()}));
	}
}

/// The words that go with a picture or a file, which stays as it is
fn caption(words: RoomMessageEventContentWithoutRelation) -> EditedContent {
	let formatted_caption = match &words.msgtype {
		MessageType::Text(text) => text.formatted.clone(),
		MessageType::Emote(emote) => emote.formatted.clone(),
		_ => None,
	};
	EditedContent::MediaCaption {
		caption: Some(words.msgtype.body().to_owned()),
		formatted_caption,
		mentions: words.mentions,
	}
}

/// Lists who reacted to a message in a "reactors" event, each person once for every reaction
pub async fn list_reactors(timeline: Arc<Timeline>, event_id: String, events: EventSink) {
	let items = timeline.items().await;
	let found = items.iter().filter_map(|item| item.as_event())
		.find(|item| item.event_id().is_some_and(|id| id.as_str() == event_id));
	let mut people = Vec::new();

	for (key, senders) in found.iter().flat_map(|item| item.reactions().iter()) {
		for sender in senders.keys() {
			let mut person = describe_member_of(timeline.room(), sender).await;
			person["preview"] = json!(key);
			people.push(person);
		}
	}
	events.send(json!({"event": "reactors", "event-id": event_id, "people": people}));
}

/// Tells how the text would look as a message of the user
pub async fn preview_message(room: Room, text: String, events: EventSink) {
	let user = room.own_user_id();
	let member = room.get_member_no_sync(user).await.ok().flatten();
	let sender = member.as_ref().map_or(user.localpart(), |member| member.name());
	let content = compose(&room, &text, false, &events).await;
	let mut preview = describe_words(&content.msgtype, sender).describe();

	add_fields(&mut preview, json!({"event": "message-preview", "kind": "message", "written": text}));
	events.send(preview);
}

/// Changes a message by its ID alone, since the timeline does not hold an old one, such as from a draft
async fn replace_words(room: &Room, id: &EventId, text: &str, events: &EventSink)
	-> Result<(), Box<dyn std::error::Error + Send + Sync>> {
	let words = compose(room, text, true, events).await;
	let message = room.load_or_fetch_event(id, None).await?;
	let has_file = message.raw().deserialize().is_ok_and(|message| crate::browse::is_file(&message));
	let content = if has_file { caption(words) } else { EditedContent::RoomMessage(words) };

	room.send_queue().send(room.make_edit_event(id, content).await?).await?;
	Ok(())
}

/// The words of an edit that fails go back to the chat or thread where the user wrote them
pub async fn edit(room: Room, thread: Option<OwnedEventId>, event_id: String, text: String, events: EventSink) {
	let Ok(id) = EventId::parse(&event_id) else {
		return events.log(&format!("an edit named no message: {event_id}"));
	};
	if let Err(error) = replace_words(&room, &id, &text, &events).await {
		give_back(room, thread, text, Some(About::Edited(id)), events.clone()).await;
		events.notice_failure(gettext("The message could not be changed."), error);
	}
}

/// Starts from the list that the server has, since the one here still lacks a change that just went out
async fn set_pinned(room: &Room, id: OwnedEventId, is_pinned: bool) -> matrix_sdk::Result<()> {
	let mut pinned = room.load_pinned_events().await?.unwrap_or_default();
	if pinned.contains(&id) == is_pinned {
		return Ok(());
	}
	if is_pinned {
		pinned.push(id);
	} else {
		pinned.retain(|other| *other != id);
	}
	room.send_state_event(RoomPinnedEventsEventContent::new(pinned)).await.map(drop)
}

/// Runs in a task of its own, since the server may take a while, and the timeline shows the result
pub async fn change_message(timeline: Arc<Timeline>, event_id: String, change: MessageChange, events: EventSink) {
	let Ok(event_id) = EventId::parse(&event_id) else {
		return events.log(&format!("a change named no message: {event_id}"));
	};
	let item = TimelineEventItemId::EventId(event_id);
	let (result, failure) = match change {
		MessageChange::ToggleReaction(key) => {
			let toggled = timeline.toggle_reaction(&item, &key).await;
			if matches!(toggled, Ok(true)) {
				crate::emoji::count_sent(timeline.room().client(), &key, events.clone());
			}
			(toggled.map(drop), gettext("The reaction could not be sent."))
		}
		MessageChange::SetPinned(is_pinned) => {
			let TimelineEventItemId::EventId(id) = item else { return };
			let result = set_pinned(timeline.room(), id, is_pinned).await;
			(result.map_err(Into::into), gettext("The pinned messages could not be changed."))
		}
	};
	if let Err(error) = result {
		events.notice_failure(failure, error);
	}
}

/// What puts a message in the thread and makes it the answer, by their IDs alone
pub fn relate<C>(thread: Option<&OwnedEventId>, answered: Option<OwnedEventId>) -> Option<Relation<C>> {
	match (thread, answered) {
		(Some(root), Some(answered)) => Some(Relation::Thread(Thread::reply(root.clone(), answered))),
		(Some(root), None) => Some(Relation::Thread(Thread::plain(root.clone(), root.clone()))),
		(None, answered) => answered.map(|answered| Relation::Reply(Reply::with_event_id(answered))),
	}
}

pub async fn send(timeline: Arc<Timeline>, thread: Option<OwnedEventId>, outgoing: Outgoing, events: EventSink) {
	match outgoing {
		Outgoing::Text { text, reply_to } => send_text(&timeline, thread.as_ref(), &text, &reply_to, &events).await,
		Outgoing::Sticker { code, reply_to } => send_sticker(&timeline, thread.as_ref(), &code, &reply_to, &events).await,
	}
}

async fn send_sticker(timeline: &Timeline, thread: Option<&OwnedEventId>, code: &str, reply_to: &str, events: &EventSink) {
	let Some(mut sticker) = crate::stickers::find(&timeline.room().client(), code).await else {
		return events.notice(gettext("This sticker was removed."));
	};
	sticker.relates_to = EventId::parse(reply_to).ok().and_then(|event_id| relate(thread, Some(event_id)));
	if let Err(error) = timeline.send(sticker.into()).await {
		events.notice_failure(gettext("The sticker could not be sent."), error);
	}
}

/// A reply whose message does not load, such as without a connection, still names it, so the text is never lost
async fn send_text(timeline: &Timeline, thread: Option<&OwnedEventId>, text: &str, reply_to: &str, events: &EventSink) {
	let content = compose(timeline.room(), text, false, events).await;
	let mut relation = None;
	if let Ok(event_id) = EventId::parse(reply_to) {
		match timeline.send_reply(content.clone(), event_id.clone()).await {
			Ok(_) => return crate::emoji::count_sent(timeline.room().client(), text, events.clone()),
			Err(error) => events.log(&format!("the message a reply answers did not load: {error}")),
		}
		relation = relate(thread, Some(event_id));
	}
	match timeline.send(content.with_relation(relation).into()).await {
		Ok(_) => crate::emoji::count_sent(timeline.room().client(), text, events.clone()),
		Err(error) => {
			let about = EventId::parse(reply_to).ok().map(About::Answered);
			give_back(timeline.room().clone(), thread.cloned(), text.to_owned(), about, events.clone()).await;
			events.notice_failure(gettext("The message could not be sent."), error);
		}
	}
}
