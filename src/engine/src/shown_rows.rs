//! The rows of the open chat that the app shows. A busy chat holds thousands of joins and changes that the user hides,
//! so the app only ever gets what shows: the newest rows, and older ones a page at a time once the user nears them. A
//! run of changes is one row until the user opens it.

use std::{
	collections::{HashMap, HashSet},
	sync::Arc,
};

use futures_util::{FutureExt, Stream, StreamExt, future::BoxFuture, pin_mut};
use matrix_sdk::ruma::{OwnedEventId, OwnedUserId};
use matrix_sdk_ui::{
	eyeball_im::{Vector, VectorDiff},
	timeline::{EventTimelineItem, Timeline, TimelineDetails, TimelineItem, TimelineItemKind, VirtualTimelineItem},
};
use serde_json::{Value, json};
use tokio::sync::{mpsc::UnboundedReceiver, watch};

use crate::{
	compare::{ListRow, compare},
	deletions::{Deleted, Deletions},
	events::EventSink,
	hiding,
	links::LinkPreviews,
	mentions::Mentions,
	people::name_person,
	picture_rules::{PictureConfig, PictureRules, Waiting, hide_pictures},
	rooms::{describe_profile_name, find_other},
	seen::{Seen, find_seen, tell_seen},
	threads::{self, ReplyCounts, ShownThreads},
	timeline::{
		ChangeKind, Place, Upload, add_fields, describe_event_change, describe_gif, describe_item, describe_map,
		fetch_missing_reply, find_link, find_upload, is_new_line, is_read, name_day, read_up_to, says_anything, send_part,
		shows_new_line,
	},
};

pub enum Request {
	/// Another page of older rows
	Older,
	/// Newer rows, of a part of the chat apart from its end
	Newer,
	/// The first rows of a chat that waited with them while its new messages were looked for: those from the line above
	/// them on, or else the newest
	First { are_new: bool },
	/// All rows from the day of this event on, which answers a request for the part with this number
	Around { event_id: OwnedEventId, part: i64 },
	/// Opens the run of changes that holds the row with this ID, or closes it
	ToggleRun(String),
}

/// What the app gets before the first page has loaded
pub enum Opening {
	/// The newest rows that are known
	Newest,
	/// Those from the day of the line above the new messages on
	New,
	/// None until the newest are asked for
	Held,
	/// All of a part apart from the end of the chat, which is in this other timeline
	Whole(Option<Arc<Timeline>>),
	/// The message that heads a thread, when its chat has it, since a thread loads slowly the first time
	Head(Option<Arc<TimelineItem>>),
}

/// What the user lets the chats show besides the messages
#[derive(Clone, Default)]
pub struct Shown {
	pub changes: HashSet<ChangeKind>,
	pub links: LinkPreviews,
	/// Words that the user is told about in any chat
	pub keywords: Vec<String>,
	/// Pictures of those who read a message show under it, in place of a mark in the user's own
	pub names_readers: bool,
}

#[derive(Clone)]
struct Row {
	id: String,
	item: Arc<TimelineItem>,
	is_read: bool,
	/// How many more changes a folded run holds
	more: usize,
	/// A click opens or closes its run
	is_in_run: bool,
	/// A preview of its link shows
	previews_link: bool,
	/// A GIF shows in place of its address
	shows_gif: bool,
	/// A map shows in place of the link to one
	shows_map: bool,
	waiting: Waiting,
	/// How many replies the thread under it has
	replies: i64,
	/// What it answers was deleted
	answers_deleted: bool,
	/// Who wrote what it answers, when the library does not say
	answered_name: Option<String>,
}

impl ListRow for Row {
	fn id(&self) -> &str {
		&self.id
	}

	fn looks_like(&self, other: &Self) -> bool {
		(Arc::ptr_eq(&self.item, &other.item) || matches!(self.item.kind(), TimelineItemKind::Virtual(_)))
			&& (self.is_read, self.more, self.is_in_run, self.previews_link, self.shows_gif, self.shows_map,
				self.waiting, self.replies, self.answers_deleted, &self.answered_name)
				== (other.is_read, other.more, other.is_in_run, other.previews_link, other.shows_gif, other.shows_map,
					other.waiting, other.replies, other.answers_deleted, &other.answered_name)
	}
}

/// What an item of the timeline is to the chat
#[derive(Clone, Copy, PartialEq)]
enum Part {
	Hidden,
	Change,
	Day,
	Row,
}

struct ShownRows {
	items: Vector<Arc<TimelineItem>>,
	/// What the user read last, which the line above the new messages is under
	read: Option<OwnedEventId>,
	/// Heads the thread until the thread itself has loaded up to it
	head: Option<Arc<TimelineItem>>,
	own_user: OwnedUserId,
	own_name: String,
	changes: HashSet<ChangeKind>,
	/// Words that the user is told about in any chat
	keywords: Vec<String>,
	names_readers: bool,
	previews_links: bool,
	shows_gifs: bool,
	shows_maps: bool,
	pictures: Arc<PictureRules>,
	/// What the user chose for the pictures of this chat alone
	own_pictures: PictureConfig,
	hides_in_chat: bool,
	/// The ID that each event got first, since the timeline names them anew when it starts over after a gap
	names: HashMap<OwnedEventId, String>,
	/// Every change of the runs that the user opened, so a run that grows stays open
	open_runs: HashSet<String>,
	/// What the app has, oldest first
	sent: Vec<Row>,
	/// The newest event that others have read, when it was at the end of the chat while this is a part apart from it
	read_below: Option<OwnedEventId>,
	deleted: Deleted,
	threads: ShownThreads,
	replies: Arc<ReplyCounts>,
	loaded_replies: Option<(OwnedEventId, i64)>,
	/// Who has read these, or None before the first
	seen: watch::Sender<Option<Seen>>,
}

impl ShownRows {
	/// Follows the user's choices, and whether the chat is encrypted, which may change while it is open
	fn choose(&mut self, choices: &Shown, pictures: &Arc<PictureRules>, timeline: &Timeline) {
		self.changes = choices.changes.clone();
		self.keywords = choices.keywords.clone();
		self.names_readers = choices.names_readers;
		self.previews_links = choices.links.show_in(timeline.room());
		self.shows_gifs = choices.links.shows_gifs;
		self.shows_maps = choices.links.shows_maps;
		self.pictures = pictures.clone();
		self.hides_in_chat = pictures.hides_in(self.own_pictures, hiding::is_private(timeline.room()));
	}

	/// What singles the user out here, where other apps may write their name without a link
	fn list_mentions(&self) -> Mentions {
		const EVERYONE: &str = "@room";
		let addresses = [self.own_user.matrix_to_uri().to_string(), self.own_user.matrix_uri(false).to_string(),
			self.own_user.matrix_uri(true).to_string()];
		let names = [EVERYONE, self.own_name.as_str(), self.own_user.localpart()].map(str::to_owned);

		Mentions::new(&addresses, &[&names, self.keywords.as_slice()].concat())
	}

	fn find_waiting(&self, item: &TimelineItem) -> Waiting {
		item.as_event().map_or(Waiting::None, |event| {
			let id = event.event_id().map(|id| id.as_str()).unwrap_or_default();
			self.pictures.find_waiting(id, event.is_own(), self.hides_in_chat)
		})
	}

	fn classify(&self, item: &TimelineItem) -> Part {
		match item.kind() {
			TimelineItemKind::Virtual(VirtualTimelineItem::DateDivider(_)) => Part::Day,
			TimelineItemKind::Virtual(VirtualTimelineItem::ReadMarker) => Part::Row,
			TimelineItemKind::Virtual(VirtualTimelineItem::TimelineStart) => Part::Hidden,
			TimelineItemKind::Event(event) => match describe_event_change(event) {
				Some(change) if change.kind == ChangeKind::Notable => Part::Row,
				Some(change) if self.changes.contains(&change.kind) => Part::Change,
				None if self.has_words(event) => Part::Row,
				_ => Part::Hidden,
			},
		}
	}

	fn has_words(&self, event: &EventTimelineItem) -> bool {
		says_anything(event.content()) && !event.event_id().is_some_and(|id| self.deleted.contains(id))
	}

	fn answers_deleted(&self, item: &TimelineItem) -> bool {
		item.as_event().and_then(|event| event.content().in_reply_to())
			.is_some_and(|reply| self.deleted.contains(&reply.event_id))
	}

	/// The server counts every reply, while the library only knows of those that it has
	fn count_replies(&self, item: &TimelineItem) -> i64 {
		let Some(event) = item.as_event() else { return 0 };
		let Some(id) = event.event_id() else { return 0 };
		let known = event.content().thread_summary().map_or(0, |summary| i64::from(summary.num_replies));
		let loaded = self.loaded_replies.as_ref().filter(|(thread, _)| thread == id).map_or(0, |(_, count)| *count);

		self.replies.get(id).copied().unwrap_or(known).max(loaded)
	}

	/// The open thread, by its first message, and how many of its replies are here. One on its way does not count yet
	fn count_loaded_replies(&self) -> Option<(OwnedEventId, i64)> {
		let is_reply = |event: &&EventTimelineItem| {
			event.event_id().is_some() && event.content().thread_root().is_some() && self.has_words(event)
		};
		let mut replies = self.items.iter().filter_map(|item| item.as_event()).filter(is_reply).peekable();
		let thread = replies.peek()?.content().thread_root()?;

		Some((thread, replies.count() as i64))
	}

	/// Shows the head of the thread, unless the thread itself has messages already. Returns whether that is all of it
	fn put_head(&mut self, head: Option<Arc<TimelineItem>>) -> bool {
		// The chat's timeline numbers its items just as the thread's does
		const NAME: &str = "head";
		let is_empty = !self.items.iter().any(|item| item.as_event().is_some());

		self.head = head.filter(|_| is_empty);
		if let Some(id) = self.head.as_ref().and_then(|head| head.as_event()?.event_id()) {
			self.names.insert(id.to_owned(), NAME.to_owned());
		}
		self.head.as_ref().is_some_and(|head| self.count_replies(head) == 0)
	}

	/// Tells of the threads in these rows, newest first
	fn name_threads(&self, rows: &[Row]) {
		for row in rows.iter().rev().filter(|row| row.replies > 0) {
			if let Some(id) = row.item.as_event().and_then(|event| event.event_id()) {
				self.threads.see(id.to_owned());
			}
		}
	}

	fn list_items(&self) -> Vector<Arc<TimelineItem>> {
		let find_id = |item: &Arc<TimelineItem>| Some(item.as_event()?.event_id()?.to_owned());
		let mut items = self.items.clone();
		let missing = self.head.as_ref().filter(|head| !items.iter().any(|item| find_id(item) == find_id(head)));

		if let Some(head) = missing {
			items.push_front(head.clone());
		}
		self.place_new_line(&mut items);
		items
	}

	/// Puts the line right above the first thing of someone else that shows after what the user read last
	fn place_new_line(&self, items: &mut Vector<Arc<TimelineItem>>) {
		let is_read = |item: &Arc<TimelineItem>| {
			self.read.is_some() && item.as_event().and_then(|event| event.event_id()) == self.read.as_deref()
		};
		let is_new = |item: &Arc<TimelineItem>| {
			item.as_event().is_some_and(|event| !event.is_own()) && matches!(self.classify(item), Part::Change | Part::Row)
		};
		let Some(line) = items.iter().position(|item| is_new_line(item)) else { return };
		let Some(read) = items.iter().rposition(is_read) else { return };
		let Some(first) = (read + 1..items.len()).find(|&position| is_new(&items[position])) else { return };

		let line_item = items.remove(line);
		items.insert(if line < first { first - 1 } else { first }, line_item);
	}

	/// The position of the newest item that another member has read
	fn find_read(&self, items: &Vector<Arc<TimelineItem>>) -> Option<usize> {
		let below = self.read_below.as_ref().and_then(|id| {
			let is_read = |item: &Arc<TimelineItem>| item.as_event().and_then(|event| event.event_id()) == Some(id);
			// A part without it ends above it
			items.iter().rposition(is_read).or(items.len().checked_sub(1))
		});

		read_up_to(items, &self.own_user).max(below)
	}

	fn name(&mut self, item: &TimelineItem) -> String {
		let id = item.unique_id().0.clone();

		match item.as_event().and_then(|event| event.event_id()) {
			Some(event) => self.names.entry(event.to_owned()).or_insert(id).clone(),
			None => id,
		}
	}

	/// A run of changes, newest first, as its rows
	fn list_run(&mut self, run: Vec<(String, Arc<TimelineItem>)>) -> Vec<Row> {
		let is_in_run = run.len() > 1;
		let is_open = run.iter().any(|(id, _)| self.open_runs.contains(id));
		let more = if is_open { 0 } else { run.len().saturating_sub(1) };

		if is_open {
			self.open_runs.extend(run.iter().map(|(id, _)| id.clone()));
		}
		run.into_iter().skip(more)
			.map(|(id, item)| Row { id, item, is_read: false, more, is_in_run, previews_link: false, shows_gif: false,
				shows_map: false, waiting: Waiting::None, replies: 0, answers_deleted: false, answered_name: None })
			.collect()
	}

	/// The newest rows, oldest first: at least this many, and all from the row with the oldest ID on
	fn list(&mut self, least: usize, oldest: Option<&str>) -> Vec<Row> {
		let items = self.list_items();
		let read = self.find_read(&items);
		let mut has_oldest = oldest.is_none();
		let mut rows: Vec<Row> = Vec::new();
		let mut run = Vec::new();
		let mut days: HashMap<String, usize> = HashMap::new();
		let mut is_under_day = true;

		for (position, item) in items.iter().enumerate().rev() {
			let part = self.classify(item);
			let id = match item.kind() {
				// The library makes the line of a day anew as older messages load, while its date stays. A chat with
				// messages from elsewhere can come back to the same date
				TimelineItemKind::Virtual(VirtualTimelineItem::DateDivider(time)) => {
					let day = name_day(*time);
					let below = days.entry(day.clone()).or_default();
					*below += 1;
					format!("{day} {below}")
				}
				_ => self.name(item),
			};
			let is_oldest = oldest == Some(id.as_str());
			if part == Part::Change {
				run.push((id, item.clone()));
				is_under_day = false;
			} else if part != Part::Hidden {
				rows.extend(self.list_run(std::mem::take(&mut run)));
				let is_enough = has_oldest && rows.len() >= least;
				let is_marker = is_new_line(item);
				// A day heads what happened on it, so one of which nothing shows stays away, as does the line above
				// the new messages when none of them shows
				let is_empty = (part == Part::Day && is_under_day) || (is_marker && rows.is_empty());
				if !(is_enough && part == Part::Row) && !is_empty {
					let is_read = !self.names_readers && is_read(&items, position, read);
					rows.push(Row { id, item: item.clone(), is_read, more: 0, is_in_run: false,
						previews_link: self.previews_links, shows_gif: self.shows_gifs, shows_map: self.shows_maps,
						waiting: self.find_waiting(item), replies: self.count_replies(item),
						answers_deleted: self.answers_deleted(item), answered_name: find_answered_name(item, &items) });
					is_under_day = part == Part::Day || (is_under_day && item.as_event().is_none());
				}
				if is_enough {
					break;
				}
			}
			has_oldest |= is_oldest;
		}
		rows.extend(self.list_run(run));
		rows.reverse();
		rows
	}

	fn toggle_run(&mut self, id: &str) {
		let named: Vec<(Part, String)> = self.list_items().iter()
			.map(|item| (self.classify(item), self.name(item)))
			.collect();
		let Some(position) = named.iter().position(|(_, name)| name == id) else { return };
		let is_outside = |(part, _): &(Part, String)| matches!(part, Part::Day | Part::Row);
		let start = named[..position].iter().rposition(is_outside).map_or(0, |outside| outside + 1);
		let end = named[position..].iter().position(is_outside).map_or(named.len(), |length| position + length);
		let run: HashSet<String> = named[start..end].iter().map(|(_, name)| name.clone()).collect();

		if self.open_runs.is_disjoint(&run) {
			self.open_runs.extend(run);
		} else {
			self.open_runs.retain(|open| !run.contains(open));
		}
	}

	/// The oldest row that the app has, by which the shown part of the chat keeps its start
	fn find_oldest(&self) -> Option<String> {
		self.sent.iter().find(|row| row.item.as_event().is_some()).map(|row| row.id.clone())
	}

	/// The rows from the oldest one that the app has on. What a page brings above it waits for the whole page, and so
	/// does what heads it, such as its day, which moves up as older messages come in
	fn list_from_oldest(&mut self) -> Vec<Row> {
		let oldest = self.find_oldest();
		let is_head = |row: &Row| row.item.as_event().is_none();
		let rows: Vec<Row> = self.list(0, oldest.as_deref()).into_iter().skip_while(is_head).collect();
		// The line above the new messages moves on as another device reads, and then it is no longer part of the head
		let is_lower = |row: &&Row| rows.iter().any(|lower| lower.id == row.id);
		let head: Vec<Row> =
			self.sent.iter().take_while(|row| is_head(row)).filter(|row| !is_lower(row)).cloned().collect();

		head.into_iter().chain(rows).collect()
	}

	/// The rows from the day of the event on, or None when it has no row, such as a deleted message
	fn list_from(&mut self, event_id: &OwnedEventId, least: usize) -> Option<Vec<Row>> {
		let is_wanted = |item: &&Arc<TimelineItem>| {
			item.as_event().and_then(|event| event.event_id()).is_some_and(|id| id == event_id)
		};
		let items = self.list_items();
		let position = items.iter().position(|item| is_wanted(&item))?;
		let id = self.name(&items[position]);
		let rows = self.list_from_day_of(&items, position, least)?;

		rows.iter().any(|row| row.id == id).then_some(rows)
	}

	/// The rows from the day of the line above the new messages on
	fn list_new(&mut self, least: usize) -> Option<Vec<Row>> {
		let items = self.list_items();
		let position = items.iter().position(|item| is_new_line(item))?;

		self.list_from_day_of(&items, position, least)
	}

	fn list_from_day_of(&mut self, items: &Vector<Arc<TimelineItem>>, position: usize, least: usize) -> Option<Vec<Row>> {
		let day = (0..position).rev().find(|&above| self.classify(&items[above]) == Part::Day).unwrap_or_default();
		let is_shown = |item: &&Arc<TimelineItem>| matches!(self.classify(item), Part::Change | Part::Row);
		let first = items.iter().skip(day).find(is_shown).cloned()?;
		let first = self.name(&first);

		Some(self.list(least, Some(&first)))
	}

	/// Applies the next changes that are more than files on their way, which change many times a second
	async fn follow_changes(&mut self, changes: &mut (impl Stream<Item = Vec<VectorDiff<Arc<TimelineItem>>>> + Unpin),
		open: i64, events: &EventSink) -> Option<()> {
		loop {
			let mut has_changed = false;
			for diff in changes.next().await? {
				has_changed |= !self.follow_upload(&diff, open, events);
				diff.apply(&mut self.items);
			}
			if has_changed {
				self.loaded_replies = self.count_loaded_replies();
				return Some(());
			}
		}
	}

	/// Whether all that changed is how much of a file went up, which the app hears while the row stays
	fn follow_upload(&mut self, diff: &VectorDiff<Arc<TimelineItem>>, open: i64, events: &EventSink) -> bool {
		// More would only change what nobody can see
		const STEPS: i64 = 200;
		let VectorDiff::Set { index, value } = diff else { return false };
		let Some(before) = self.items.get(*index) else { return false };
		let find = |item: &TimelineItem| item.as_event().and_then(find_upload);
		let (Some(old), Some(new)) = (find(before), find(value)) else { return false };
		let step = |upload: Upload| upload.sent * STEPS / upload.total.max(1);
		let row = self.sent.iter_mut().find(|row| Arc::ptr_eq(&row.item, before));
		let Some(row) = row.filter(|_| old != new) else { return false };

		row.item = value.clone();
		if step(old) != step(new) {
			events.send(json!({"event": "upload", "open": open, "id": row.id, "sent": new.sent, "total": new.total}));
		}
		true
	}

	/// The row of a message stays as it is when nothing that it shows changed, such as when someone read it
	fn keep_rows(&mut self, rows: &[Row]) {
		let items: HashMap<&str, &Arc<TimelineItem>> = rows.iter().map(|row| (row.id.as_str(), &row.item)).collect();
		let describe = |item: &TimelineItem| describe_item(item, &self.own_user, false, None);

		for row in &mut self.sent {
			let Some(item) = items.get(row.id.as_str()).filter(|item| !Arc::ptr_eq(item, &row.item)) else { continue };
			if describe(item) == describe(&row.item) {
				row.item = Arc::clone(item);
			}
		}
	}

	/// Who read messages at the end of the chat shows there, and not in a part apart from it
	fn tell_seen(&self) {
		let rows: Vec<_> = self.sent.iter().map(|row| (row.id.as_str(), &row.item)).collect();
		let shows_readers = self.names_readers && self.read_below.is_none();
		let seen = if shows_readers { find_seen(&self.list_items(), &rows, &self.own_user) } else { Seen::default() };

		self.seen.send_if_modified(|told| {
			let is_new = told.as_ref() != Some(&seen);
			*told = Some(seen);
			is_new
		});
	}

	/// Whether the timeline lost what the app has, since it starts over after a gap. The head of a thread stays
	fn has_restarted(&self) -> bool {
		let find_id = |item: &Arc<TimelineItem>| Some(item.as_event()?.event_id()?.to_owned());
		let head = self.head.as_ref().and_then(find_id);
		let events = self.sent.iter().filter(|row| row.item.as_event().is_some());
		let Some(oldest) = events.map(|row| &row.item).find(|item| head.is_none() || find_id(item) != head) else {
			return false;
		};

		let is_same = |item: &Arc<TimelineItem>| match find_id(oldest) {
			Some(id) => find_id(item).as_ref() == Some(&id),
			None => item.unique_id() == oldest.unique_id(),
		};
		!self.items.iter().rev().any(is_same)
	}
}

async fn find_newest_read(timeline: &Timeline) -> Option<OwnedEventId> {
	let items = timeline.items().await;
	let newest = read_up_to(&items, timeline.room().own_user_id())?;

	items[newest].as_event()?.event_id().map(ToOwned::to_owned)
}

/// The library never learns the name in a quote that came before the members of the chat, so it is that of any message
/// they wrote
fn find_answered_name(item: &TimelineItem, items: &Vector<Arc<TimelineItem>>) -> Option<String> {
	let TimelineDetails::Ready(answered) = item.as_event()?.content().in_reply_to()?.event else { return None };
	if answered.sender_profile.is_ready() {
		return None;
	}
	let mut written = items.iter().rev().filter_map(|item| item.as_event()).filter(|event| event.sender() == answered.sender);
	let known = written.find(|event| event.sender_profile().is_ready())?;
	Some(describe_profile_name(known.sender_profile(), answered.sender.localpart()))
}

/// Sends what differs from the rows that the app has
fn send_rows(shown: &mut ShownRows, rows: Vec<Row>, timeline: &Arc<Timeline>, open: i64, events: &EventSink) {
	if let Some(oldest) = rows.iter().find_map(|row| row.item.as_event()) {
		shown.threads.reach(oldest.timestamp());
	}
	shown.keep_rows(&rows);
	// Everything in a direct chat is for the user, so nothing there stands out
	let mentions = find_other(timeline.room()).is_none().then(|| shown.list_mentions());
	let splices: Vec<Value> = compare(&shown.sent, &rows)
		.iter()
		.map(|splice| {
			shown.name_threads(&splice.added);
			let added = splice.added.iter().map(|row| {
				let is_mention = row.item.as_event().is_some_and(|event| event.is_highlighted());
				let mut value = describe_item(&row.item, &shown.own_user, row.is_read, mentions.as_ref().filter(|_| is_mention));
				fetch_missing_reply(timeline, &row.item, events);
				value["id"] = json!(row.id);
				value["more-changes"] = json!(row.more as i64);
				value["is-in-run"] = json!(row.is_in_run);
				value["thread-replies"] = json!(row.replies);
				if let Some(gif) = row.shows_gif.then(|| describe_gif(&row.item)).flatten() {
					add_fields(&mut value, gif);
				} else if let Some(map) = row.shows_map.then(|| describe_map(&row.item)).flatten() {
					add_fields(&mut value, map);
				} else if let Some(link) = row.previews_link.then(|| find_link(&row.item)).flatten() {
					value["link"] = json!(link);
				}
				if let Some(name) = &row.answered_name {
					value["reply-sender"] = json!(name);
				}
				if row.answers_deleted {
					value["reply-text"] = json!("");
				}
				hide_pictures(&mut value, row.waiting);
				value
			});
			splice.describe(added.collect())
		})
		.collect();

	shown.sent = rows;
	if !splices.is_empty() {
		events.send(json!({"event": "timeline", "open": open, "splices": splices}));
	}
}

/// Follows the chat for the app: sends its rows, every change of them, and older ones on request. What a page brings
/// goes out in one piece, once it holds enough that shows, with a "history" event. A part apart from the end of the chat
/// goes out whole, and a "newer" event follows each page below it
pub async fn follow_rows(timeline: Arc<Timeline>, opening: Opening, open: i64, mut choices: watch::Receiver<Shown>,
	mut requests: UnboundedReceiver<Request>, threads: ShownThreads, events: EventSink) {
	const OPENING_ROWS: usize = 40;
	// Fewer do not fill the window, so older ones show as soon as they are there
	const FILLING_ROWS: usize = 12;
	const PAGE_ROWS: usize = 30;
	const PAGE_EVENTS: u16 = 100;
	// A chat where little shows never loads on and on for one request
	const MOST_PAGES: usize = 8;
	let (items, stream) = timeline.subscribe().await;
	let own_user = timeline.room().own_user_id().to_owned();
	let (_, own_name) = name_person(timeline.room(), Some(own_user.clone())).await;
	let mut pictures = hiding::follow_rules();
	let mut replies = threads::follow_counts();
	let (deleted, mut deletions) = Deletions::follow(timeline.room());
	let own_pictures = hiding::read_chat(timeline.room(), &events).await;
	let read_below = match &opening {
		Opening::Whole(Some(newest)) => find_newest_read(newest).await,
		_ => None,
	};
	let mut line = timeline.subscribe_fully_read_event_id();
	let mut shown = ShownRows { items, read: line.next_now(), head: None, own_user, own_name, changes: HashSet::new(),
		keywords: Vec::new(), names_readers: false, previews_links: false, shows_gifs: false, shows_maps: false, pictures: Arc::default(), own_pictures,
		hides_in_chat: true, names: HashMap::new(), open_runs: HashSet::new(), sent: Vec::new(), read_below, deleted,
		threads, replies: replies.borrow_and_update().clone(), loaded_replies: None, seen: watch::Sender::default() };
	let mut is_held = matches!(opening, Opening::Held);
	// The timeline first names only its last items, so the line may be a page away though it is loaded
	let mut seeks_line = matches!(opening, Opening::New);
	let mut wanted = Some(OPENING_ROWS);
	let mut loading: Option<BoxFuture<'static, _>> = None;
	let mut loading_newer: Option<BoxFuture<'static, _>> = None;
	let (mut pages, mut is_complete, mut is_failed, mut shows_all, mut is_restarting) = (0, false, false, false, false);

	shown.choose(&choices.borrow_and_update(), &pictures.borrow_and_update(), &timeline);
	shown.loaded_replies = shown.count_loaded_replies();
	match opening {
		Opening::Newest | Opening::New | Opening::Held => {}
		Opening::Whole(_) => {
			let rows = shown.list(usize::MAX, None);
			wanted = rows.is_empty().then_some(OPENING_ROWS);
			send_rows(&mut shown, rows, &timeline, open, &events);
		}
		Opening::Head(head) => if shown.put_head(head) {
			events.send(json!({"event": "history", "open": open, "complete": true, "failed": false}));
		},
	}
	// Ends with the rows, whose end of the channel closes
	tokio::spawn(tell_seen(timeline.room().clone(), shown.seen.subscribe(), open, events.clone()));
	pin_mut!(stream);
	loop {
		shown.choose(&choices.borrow_and_update(), &pictures.borrow_and_update(), &timeline);
		if let Some(goal) = wanted.filter(|_| !is_held) {
			let oldest = shown.find_oldest().filter(|_| !is_restarting);
			let from_line = if seeks_line { shown.list_new(goal) } else { None };
			seeks_line &= from_line.is_none() && !is_complete && !is_failed;
			let rows = from_line.unwrap_or_else(|| shown.list(goal, oldest.as_deref()));
			let is_enough = rows.len() >= goal && !seeks_line;
			if is_enough || is_complete || is_failed || (pages >= MOST_PAGES && !rows.is_empty() && !seeks_line) {
				shows_all = is_complete && !is_enough;
				send_rows(&mut shown, rows, &timeline, open, &events);
				events.send(json!({"event": "history", "open": open, "complete": shows_all, "failed": is_failed}));
				(wanted, is_restarting) = (None, false);
			} else {
				if shown.sent.len() < FILLING_ROWS && !is_restarting && !seeks_line {
					send_rows(&mut shown, rows, &timeline, open, &events);
				}
				let timeline = timeline.clone();
				loading.get_or_insert_with(|| async move {
					(timeline.paginate_backwards(PAGE_EVENTS).await, shows_new_line(&timeline).await)
				}.boxed());
			}
		}
		if !is_restarting && !is_held && !seeks_line {
			let rows = if shows_all {
				shown.list(usize::MAX, None)
			} else if shown.find_oldest().is_none() {
				shown.list(OPENING_ROWS, None)
			} else {
				shown.list_from_oldest()
			};
			send_rows(&mut shown, rows, &timeline, open, &events);
		}
		if !is_restarting && !shown.sent.is_empty() {
			shown.tell_seen();
		}
		tokio::select! {
			// What a page brought is in the list before the page counts as loaded
			biased;
			change = shown.follow_changes(&mut stream, open, &events) => {
				if change.is_none() {
					return;
				}
				if !is_restarting && shown.has_restarted() {
					(pages, is_complete, is_failed, shows_all, is_restarting) = (0, false, false, false, true);
					wanted = Some(shown.sent.len().max(OPENING_ROWS));
					// What it tells of the end of the chat is from before the gap
					loading = None;
				}
			}
			changed = choices.changed() => {
				if changed.is_err() {
					return;
				}
			}
			Ok(()) = pictures.changed() => {}
			Some(read) = line.next() => shown.read = read,
			deleted = deletions.next() => {
				shown.deleted = deleted;
				shown.loaded_replies = shown.count_loaded_replies();
			}
			Ok(()) = replies.changed() => shown.replies = replies.borrow_and_update().clone(),
			request = requests.recv() => match request {
				None => return,
				Some(Request::ToggleRun(id)) => shown.toggle_run(&id),
				Some(Request::Older) => {
					(pages, is_failed) = (0, false);
					wanted = Some(shown.sent.len() + PAGE_ROWS);
				}
				Some(Request::Newer) => {
					let timeline = timeline.clone();
					loading_newer
						.get_or_insert_with(|| async move { timeline.paginate_forwards(PAGE_EVENTS).await }.boxed());
				}
				Some(Request::First { are_new }) => {
					(is_held, seeks_line) = (false, are_new);
				}
				Some(Request::Around { event_id, part }) => {
					let least = shown.sent.len().max(OPENING_ROWS);
					match shown.list_from(&event_id, least) {
						Some(rows) => send_rows(&mut shown, rows, &timeline, open, &events),
						None => send_part(&events, part, Place::Missing),
					}
				}
			},
			page = async { loading_newer.as_mut().expect("the guard checks it").await }, if loading_newer.is_some() => {
				loading_newer = None;
				if let Err(error) = &page {
					events.log(&format!("newer messages did not load: {error}"));
				}
				events.send(json!({"event": "newer", "open": open, "complete": matches!(page, Ok(true)),
					"failed": page.is_err()}));
			}
			(page, has_line) = async { loading.as_mut().expect("the guard checks it").await }, if loading.is_some() => {
				loading = None;
				// Another device may read on, and then the line goes
				seeks_line &= has_line;
				pages += 1;
				is_complete = matches!(page, Ok(true));
				if let Err(error) = page {
					events.log(&format!("older messages did not load: {error}"));
					is_failed = true;
				}
			}
		}
	}
}
