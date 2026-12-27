//! Knows the threads of the open chat before the user opens one. The library forgets how many replies a thread has once
//! it was stored or opened, so the numbers come from the server. The library also waits three seconds before it loads a
//! thread for the first time, so each thread that shows loads ahead of time.

use std::{
	collections::{HashMap, HashSet},
	sync::{Arc, LazyLock},
};

use futures_util::{FutureExt, StreamExt, future, stream};
use matrix_sdk::{
	Error, HttpError, Room,
	deserialized_responses::TimelineEvent,
	event_cache::{EventCacheError, EventsOrigin, RoomEventCache, RoomEventCacheUpdate, Subscriber},
	room::{ListThreadsOptions, ThreadRoots},
	ruma::{MilliSecondsSinceUnixEpoch, OwnedEventId},
};
use matrix_sdk_common::serde_helpers::extract_thread_root;
use matrix_sdk_ui::eyeball_im::VectorDiff;
use tokio::sync::{
	broadcast::error::RecvError,
	mpsc::{UnboundedReceiver, UnboundedSender, unbounded_channel},
	watch,
};

use crate::{
	deletions::{Deleted, Deletions, read_deletions},
	events::EventSink,
	patience::Patience,
	splice::list_added,
};

/// How many replies each thread has, by its first message
pub type ReplyCounts = HashMap<OwnedEventId, i64>;

/// What the server told of the threads in every chat that was open
fn told_counts() -> &'static watch::Sender<Arc<ReplyCounts>> {
	static TOLD: LazyLock<watch::Sender<Arc<ReplyCounts>>> = LazyLock::new(Default::default);
	&TOLD
}

pub fn follow_counts() -> watch::Receiver<Arc<ReplyCounts>> {
	told_counts().subscribe()
}

/// What of the chat is open
#[derive(Clone, Copy, PartialEq)]
pub enum Extent {
	Whole,
	/// One thread, or a part of the chat apart from its end, which may be years old
	Part,
}

/// Where the open chat tells what it shows
pub struct ShownThreads {
	to_load: UnboundedSender<OwnedEventId>,
	to_count: UnboundedSender<OwnedEventId>,
	oldest: watch::Sender<Option<MilliSecondsSinceUnixEpoch>>,
}

impl ShownThreads {
	/// The first message of a thread shows. The chat may close meanwhile, and then nobody waits for its threads
	pub fn see(&self, thread: OwnedEventId) {
		let _ = self.to_load.send(thread.clone());
		let _ = self.to_count.send(thread);
	}

	/// The chat shows messages from this time on
	pub fn reach(&self, time: MilliSecondsSinceUnixEpoch) {
		self.oldest.send_if_modified(|oldest| oldest.replace(time) != Some(time));
	}
}

/// Returns where the chat tells what it shows, and the work to do until it closes
pub fn follow_threads(room: Room, extent: Extent, events: EventSink) -> (ShownThreads, impl Future<Output = ()> + Send) {
	let (to_load, loading) = unbounded_channel();
	let (to_count, counting) = unbounded_channel();
	let (oldest, reached) = watch::channel(None);
	let work = async move {
		tokio::join!(
			load_threads(&room, loading, &events),
			async {
				if let Err(error) = count_replies(&room, extent, reached, counting, &events).await {
					events.log(&format!("the replies of a chat were not counted: {error}"));
				}
			},
		);
	};

	(ShownThreads { to_load, to_count, oldest }, work)
}

async fn load_threads(room: &Room, mut seen: UnboundedReceiver<OwnedEventId>, events: &EventSink) {
	const AT_ONCE: usize = 16;
	stream::poll_fn(|context| seen.poll_recv(context))
		.for_each_concurrent(AT_ONCE, async |thread| {
			if let Err(error) = load_thread(room, &thread).await {
				events.log(&format!("a thread did not load ahead of time: {error}"));
			}
		})
		.await;
}

/// The newest replies, unless enough of them are here. A thread that is all here has no more to load
async fn load_thread(room: &Room, thread: &OwnedEventId) -> Result<(), EventCacheError> {
	const PAGE_EVENTS: u16 = 50;
	const ENOUGH: usize = 20;
	let client = room.client();
	let Some(cache) = client.event_cache() else { return Ok(()) };
	let (thread, _handles) = cache.thread(room.room_id(), thread).await?;
	let (known, _changes) = thread.subscribe().await?;
	if known.len() < ENOUGH {
		thread.pagination().run_backwards_once(PAGE_EVENTS).await?;
	}

	Ok(())
}

/// The newest message of the chat that is in no thread, of those that the library counts as unread
pub async fn find_newest_outside(room: &Room) -> Result<Option<OwnedEventId>, EventCacheError> {
	let client = room.client();
	let Some(cache) = client.event_cache() else { return Ok(None) };
	let (cache, _handles) = cache.room(room.room_id()).await?;

	cache.rfind_map_event_in_memory_by(|event| {
		if extract_thread_root(event.raw()).is_some() { None } else { event.event_id().map(ToOwned::to_owned) }
	}).await
}

/// Asks the server for the threads that were answered last, and for more once the chat shows older messages. A thread
/// that changes, or that shows but is on no page yet, is asked for alone
async fn count_replies(room: &Room, extent: Extent, mut reached: watch::Receiver<Option<MilliSecondsSinceUnixEpoch>>,
	mut seen: UnboundedReceiver<OwnedEventId>, events: &EventSink) -> Result<(), EventCacheError> {
	let client = room.client();
	let Some(cache) = client.event_cache() else { return Ok(()) };
	let (cache, _handles) = cache.room(room.room_id()).await?;
	let (known, mut changes) = cache.subscribe().await?;
	read_deletions(room, &known);
	let (mut deleted, mut deletions) = Deletions::follow(room);
	let mut replies = CountedReplies::load(room, events).await;
	let mut page = if extent == Extent::Whole { replies.count_newest().await } else { None };

	loop {
		// Every thread further back was answered before this, and so was its first message sent
		let end = page.as_ref().and_then(|page| page.chunk.last()?.bundled_latest_thread_event()?.timestamp());
		let next = page.as_ref().and_then(|page| page.prev_batch_token.clone());
		let is_needed = |oldest: &Option<_>| oldest.is_some_and(|oldest| end.is_none_or(|end| oldest <= end));
		tokio::select! {
			// The pages come first, since they answer for many threads at once
			biased;
			true = async { reached.wait_for(is_needed).await.is_ok() }, if next.is_some() => {
				page = replies.count_page(next).await;
			}
			all = deletions.next() => {
				if has_message(&cache, all.difference(&deleted)).await {
					replies.count_again(extent).await;
				}
				deleted = all;
			}
			change = hear_change(room, &mut changes, &mut deleted) => match change {
				Change::Closed => return Ok(()),
				Change::Threads(threads) => replies.count_alone(threads).await,
				Change::Gap => replies.count_again(extent).await,
			},
			Some(thread) = seen.recv() => {
				replies.seen.insert(thread.clone());
				if !replies.told.contains(&thread) {
					replies.count_alone(HashSet::from([thread])).await;
				}
			}
		}
	}
}

/// Whether any of these is more than a reaction, which is deleted when someone takes it back
async fn has_message(cache: &RoomEventCache, ids: impl Iterator<Item = &OwnedEventId>) -> bool {
	stream::iter(ids)
		.any(async |id| {
			let kind = cache.find_event(id).await.ok().flatten().and_then(|event| event.raw().get_field::<String>("type").ok()?);
			kind.as_deref() != Some("m.reaction")
		})
		.await
}

enum Change {
	/// These may have more replies now
	Threads(HashSet<OwnedEventId>),
	/// Messages were missed, so any thread may have changed
	Gap,
	Closed,
}

/// Waits for the next changes. Those that wait already are part of the same answer. The server no longer counts what was
/// deleted in an older page, so that joins what is counted already
async fn hear_change(room: &Room, changes: &mut Subscriber<RoomEventCacheUpdate>, deleted: &mut Deleted) -> Change {
	loop {
		let mut next = Some(changes.recv().await);
		let mut threads = HashSet::new();
		let mut has_gap = false;
		while let Some(change) = next {
			match change {
				Ok(RoomEventCacheUpdate::UpdateThreadSummary { thread_root, .. }) => {
					threads.insert(thread_root);
				}
				Ok(RoomEventCacheUpdate::UpdateTimelineEvents(update)) => {
					has_gap |= update.diffs.iter().any(|diff| matches!(diff, VectorDiff::Clear));
					if !matches!(update.origin, EventsOrigin::Sync) {
						Arc::make_mut(deleted).extend(read_deletions(room, update.diffs.iter().flat_map(list_added)));
					}
				}
				Err(RecvError::Lagged(_)) => has_gap = true,
				Err(RecvError::Closed) => return Change::Closed,
				Ok(_) => {}
			}
			next = changes.recv().now_or_never();
		}
		if has_gap {
			return Change::Gap;
		} else if !threads.is_empty() {
			return Change::Threads(threads);
		}
	}
}

/// What the server told of the replies in one chat. It is kept for the next start, which then shows them at once
struct CountedReplies<'a> {
	room: &'a Room,
	events: &'a EventSink,
	kept: ReplyCounts,
	/// The threads that the server told of since the chat opened
	told: HashSet<OwnedEventId>,
	/// The threads that showed since the chat opened
	seen: HashSet<OwnedEventId>,
	/// Those that were answered last
	newest: HashSet<OwnedEventId>,
}

impl<'a> CountedReplies<'a> {
	async fn load(room: &'a Room, events: &'a EventSink) -> Self {
		let kept = match room.client().state_store().get_custom_value(&Self::name(room)).await {
			Ok(kept) => serde_json::from_slice(&kept.unwrap_or_else(|| b"{}".to_vec())).map_err(|error| error.to_string()),
			Err(error) => Err(error.to_string()),
		};
		let kept = kept.unwrap_or_else(|error| {
			events.log(&format!("the numbers of replies could not be read: {error}"));
			ReplyCounts::new()
		});

		tell(&kept);
		Self { room, events, kept, told: HashSet::new(), seen: HashSet::new(), newest: HashSet::new() }
	}

	fn name(room: &Room) -> Vec<u8> {
		format!("crimson.replies.{}", room.room_id()).into_bytes()
	}

	async fn keep(&mut self, counts: ReplyCounts) {
		self.told.extend(counts.keys().cloned());
		if counts.iter().all(|(thread, count)| self.kept.get(thread) == Some(count)) {
			return;
		}
		tell(&counts);
		self.kept.extend(counts);
		let kept = serde_json::to_vec(&self.kept).unwrap_or_default();
		if let Err(error) = self.room.client().state_store().set_custom_value_no_read(&Self::name(self.room), kept).await {
			self.events.log(&format!("the numbers of replies could not be kept: {error}"));
		}
	}

	async fn count_page(&mut self, from: Option<String>) -> Option<ThreadRoots> {
		const PAGE_THREADS: u32 = 100;
		let limit = Some(PAGE_THREADS.into());
		let list = || self.room.list_threads(ListThreadsOptions { from: from.clone(), limit, ..Default::default() });
		let page = insist(self.events, list).await?;

		self.keep(page.chunk.iter().filter_map(read_count).collect()).await;
		Some(page)
	}

	/// Counts the threads that were answered last. One that was among them and no longer is lost its replies, or others
	/// came before it. Only what the chat told since it opened is kept, so the numbers never pile up
	async fn count_newest(&mut self) -> Option<ThreadRoots> {
		let page = self.count_page(None).await?;
		let newest = page.chunk.iter().filter_map(read_count).map(|(thread, _)| thread).collect();
		let before = std::mem::replace(&mut self.newest, newest);
		self.kept.retain(|thread, _| self.told.contains(thread));

		self.count_alone(before.difference(&self.newest).cloned().collect()).await;
		Some(page)
	}

	/// Any thread may have lost a reply or got more
	async fn count_again(&mut self, extent: Extent) {
		if extent == Extent::Whole {
			self.count_newest().await;
		}
		self.count_alone(self.seen.difference(&self.newest).cloned().collect()).await;
	}

	async fn count_alone(&mut self, threads: HashSet<OwnedEventId>) {
		const AT_ONCE: usize = 8;
		let (room, events) = (self.room, self.events);
		let counts = stream::iter(threads)
			.map(|thread| async move {
				let event = insist(events, || room.event(&thread, None)).await?;
				Some((thread, event.thread_summary().map_or(0, |summary| i64::from(summary.num_replies))))
			})
			.buffer_unordered(AT_ONCE)
			.filter_map(future::ready)
			.collect()
			.await;

		self.keep(counts).await;
	}
}

/// Asks until the server is reached. One that answers with an error, such as one that knows no threads, counts nothing
async fn insist<T, Answer>(events: &EventSink, ask: impl Fn() -> Answer) -> Option<T>
where
	Answer: Future<Output = matrix_sdk::Result<T>>,
{
	let mut patience = Patience::new();
	loop {
		let error = match ask().await {
			Ok(answer) => return Some(answer),
			Err(error) => error,
		};
		events.log(&format!("the replies of a chat were not counted: {error}"));
		if !matches!(&error, Error::Http(error) if matches!(**error, HttpError::Reqwest(_))) {
			return None;
		}
		patience.wait().await;
	}
}

fn read_count(thread: &TimelineEvent) -> Option<(OwnedEventId, i64)> {
	Some((thread.event_id()?.to_owned(), i64::from(thread.thread_summary()?.num_replies)))
}

fn tell(counts: &ReplyCounts) {
	told_counts().send_if_modified(|told| {
		let is_new = counts.iter().any(|(thread, count)| told.get(thread) != Some(count));
		if is_new {
			Arc::make_mut(told).extend(counts.iter().map(|(thread, count)| (thread.clone(), *count)));
		}
		is_new
	});
}
