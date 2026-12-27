//! Tells the app who is active right now, as far as what they do shows it. Every server passes on who types, reads and
//! writes, while many keep to themselves who is online.

use std::{
	collections::HashMap,
	sync::{Arc, atomic::{AtomicU64, Ordering}},
	time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

use futures_util::{StreamExt, stream};
use matrix_sdk::{
	Client, Room,
	sync::RoomUpdates,
	ruma::{
		OwnedUserId, UserId,
		events::{AnySyncMessageLikeEvent, receipt::SyncReceiptEvent, typing::SyncTypingEvent},
		presence::PresenceState,
	},
};
use matrix_sdk_ui::Timeline;
use serde_json::{Value, json};
use tokio::{
	sync::{broadcast::{self, error::RecvError}, mpsc::{UnboundedReceiver, UnboundedSender, unbounded_channel}, watch},
	time::{sleep, timeout},
};

use crate::{
	activity::{Activity, Sign},
	events::EventSink,
	patience::is_final,
	rooms::find_other,
	timeline::describe_time,
};

fn read_clock() -> i64 {
	SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_millis() as i64
}

/// Tells others for as long as it runs. A server forgets it after half a minute, since the way the library syncs does not
/// say it again
pub async fn share_presence(client: Client, presence: PresenceState, events: EventSink) {
	const KEPT_BY_SERVER: Duration = Duration::from_secs(25);
	let mut is_failing = false;
	loop {
		match client.set_presence(presence.clone(), None, true).await {
			Ok(()) if presence == PresenceState::Offline => return,
			Ok(()) => is_failing = false,
			Err(error) => {
				if !is_failing {
					events.log(&format!("others may not see whether the user is online: {error}"));
				}
				// The server answered, and would say the same again
				if is_final(&error) {
					return;
				}
				is_failing = true;
			}
		}
		tokio::time::sleep(KEPT_BY_SERVER).await;
	}
}

/// Hears of each sign of life
#[derive(Clone)]
pub struct Statuses {
	signs: UnboundedSender<Sign>,
	watches: Arc<AtomicU64>,
}

impl Statuses {
	fn hear(&self, sign: Sign) {
		// After the session ended nobody listens, and nobody has to
		let _ = self.signs.send(sign);
	}

	pub fn lose_touch(&self) {
		self.hear(Sign::LostTouch);
	}

	/// Each watch has a number of its own, since one that ends may be dropped after the next one began
	pub fn watch(&self) -> Watch {
		Watch { number: self.watches.fetch_add(1, Ordering::Relaxed), statuses: self.clone() }
	}
}

/// The people that a part of the app shows, for as long as this is kept
pub struct Watch {
	number: u64,
	statuses: Statuses,
}

impl Watch {
	pub fn follow(&self, people: Vec<String>) {
		self.statuses.hear(Sign::Watched { watch: self.number, people });
	}
}

impl Drop for Watch {
	fn drop(&mut self) {
		self.follow(Vec::new());
	}
}

/// Listens as long as the client lasts, and returns the work that tells the app, which goes on until it is aborted
pub fn follow_statuses(client: Client, events: EventSink) -> (Statuses, impl Future<Output = ()> + use<>) {
	let (signs, heard) = unbounded_channel();
	let statuses = Statuses { signs, watches: Arc::default() };
	let (typing, receipts, messages) = (statuses.clone(), statuses.clone(), statuses.clone());

	client.add_event_handler(move |event: SyncTypingEvent, room: Room| {
		let people = event.content.user_ids.iter().map(ToString::to_string).collect();
		typing.hear(Sign::Typing { room: room.room_id().to_string(), people });
		std::future::ready(())
	});
	client.add_event_handler(move |event: SyncReceiptEvent| {
		let read = event.content.0.into_values().flat_map(|receipts| receipts.into_values()).flatten();
		let people = read.filter_map(|(person, receipt)| Some((person.to_string(), describe_time(receipt.ts?)))).collect();
		receipts.hear(Sign::Did { people });
		std::future::ready(())
	});
	client.add_event_handler(move |event: AnySyncMessageLikeEvent| {
		messages.hear(Sign::Did { people: vec![(event.sender().to_string(), describe_time(event.origin_server_ts()))] });
		std::future::ready(())
	});
	let (watched, wanted) = watch::channel(Vec::new());
	let left = client.subscribe_to_all_room_updates();
	let telling = statuses.clone();
	let work = async move {
		let Some(own) = client.user_id() else { return };
		tokio::join!(
			tell_app(own, heard, watched, &events),
			ask_server(&client, wanted, &telling, &events),
			follow_left_rooms(left, &telling),
		);
	};
	(statuses, work)
}

async fn tell_app(own: &UserId, mut heard: UnboundedReceiver<Sign>, watched: watch::Sender<Vec<String>>, events: &EventSink) {
	/// The first sync brings the receipts of every chat, which the app hears of in few events
	const MOST_AT_ONCE: usize = 256;
	let mut activity = Activity::new(own.to_string());
	let mut signs = Vec::new();

	loop {
		let end = activity.next_end();
		let left = Duration::from_millis(end.map_or(0, |end| end.saturating_sub(read_clock()).max(0) as u64));
		tokio::select! {
			count = heard.recv_many(&mut signs, MOST_AT_ONCE) => if count == 0 {
				return;
			},
			() = sleep(left), if end.is_some() => {}
		}
		let now = read_clock();
		for sign in signs.drain(..) {
			activity.take_in(sign, now);
		}
		let people: Vec<Value> = activity.find_news(now).into_iter().map(|(person, status)| json!({
			"id": person,
			"is-active": status.is_active,
			"is-online": status.is_online,
			"seen": status.seen,
		})).collect();
		if !people.is_empty() {
			events.send(json!({"event": "statuses", "people": people}));
		}
		let wanted = activity.list_watched();
		watched.send_if_modified(|asked| {
			let is_new = *asked != wanted;
			*asked = wanted;
			is_new
		});
	}
}

struct Answer {
	is_online: bool,
	seen: Option<i64>,
}

async fn ask(client: &Client, person: &UserId) -> matrix_sdk::Result<Answer> {
	let presence = client.fetch_presence(person).await?;

	Ok(Answer {
		is_online: presence.presence == PresenceState::Online,
		seen: presence.last_active_ago.map(|ago| read_clock() - ago.as_millis() as i64),
	})
}

/// Asks the server about the watched people for as long as they are, since it tells of nobody by itself. Many servers keep
/// to themselves who is online, so only a few are asked about until it told of someone, each time those who waited longest
async fn ask_server(client: &Client, mut watched: watch::Receiver<Vec<String>>, statuses: &Statuses, events: &EventSink) {
	const PAUSE: Duration = Duration::from_secs(60);
	const PAUSE_IN_SILENCE: Duration = Duration::from_secs(600);
	const FEW: usize = 4;
	const AT_ONCE: usize = 4;
	/// Such as while a list scrolls, or on the way through several chats
	const PASSING: Duration = Duration::from_millis(300);
	let mut asked: HashMap<OwnedUserId, Instant> = HashMap::new();
	let mut tells = false;

	'rounds: loop {
		while let Ok(change) = timeout(PASSING, watched.changed()).await {
			if change.is_err() {
				return;
			}
		}
		let (start, was_silent) = (Instant::now(), !tells);
		let pause = if tells { PAUSE } else { PAUSE_IN_SILENCE };
		let people = watched.borrow_and_update().clone();
		let mut due: Vec<OwnedUserId> = people.into_iter().filter_map(|person| OwnedUserId::try_from(person).ok())
			.filter(|person| asked.get(person).is_none_or(|at| at.elapsed() >= pause)).collect();
		due.sort_by_key(|person| asked.get(person).copied());
		if !tells {
			due.truncate(FEW);
		}
		let mut answers = stream::iter(due).map(async |person| (ask(client, &person).await, person)).buffer_unordered(AT_ONCE);
		let (mut refusal, mut was_reached) = (None, true);
		loop {
			tokio::select! {
				answer = answers.next() => {
					let Some((answer, person)) = answer else { break };
					if answer.as_ref().is_err_and(|error| error.as_client_api_error().is_none()) {
						was_reached = false;
					} else {
						asked.insert(person.clone(), start);
					}
					match answer {
						Ok(Answer { is_online, seen }) => {
							tells |= is_online || seen.is_some();
							statuses.hear(Sign::Answered { person: person.to_string(), is_online, seen });
						}
						Err(error) => refusal = Some(error),
					}
				}
				change = watched.changed() => match change {
					Ok(()) => continue 'rounds,
					Err(_) => return,
				},
			}
		}
		if tells && was_silent {
			continue;
		}
		if let Some(error) = refusal {
			events.log(&format!("the server did not say who is online: {error}"));
		}
		tokio::select! {
			change = watched.changed() => if change.is_err() {
				return;
			},
			() = sleep(if was_reached { pause } else { PAUSE }) => {}
		}
	}
}

/// Nobody hears of those who type in a room any more once the user left it
async fn follow_left_rooms(mut updates: broadcast::Receiver<RoomUpdates>, statuses: &Statuses) {
	loop {
		match updates.recv().await {
			Ok(updates) => for room in updates.left.into_keys() {
				statuses.hear(Sign::Typing { room: room.to_string(), people: Vec::new() });
			},
			// The rooms that were left may be among what was missed
			Err(RecvError::Lagged(_)) => statuses.lose_touch(),
			Err(RecvError::Closed) => return,
		}
	}
}

/// Watches the other person of a direct chat while it is open. They were there when they last read or wrote in it, also
/// when the server keeps to itself who is online
pub async fn follow_direct(timeline: Arc<Timeline>, statuses: Statuses) {
	let room = timeline.room();
	if !room.is_direct().await.unwrap_or(false) {
		return;
	}
	let Some(person) = find_other(room) else { return };
	let watch = statuses.watch();
	watch.follow(vec![person.to_string()]);
	if let Some(at) = timeline.latest_user_read_receipt(&person).await.and_then(|(_, receipt)| receipt.ts) {
		statuses.hear(Sign::Did { people: vec![(person.to_string(), describe_time(at))] });
	}
	std::future::pending().await
}
