//! Messages that are not sent yet: sending one again, and stopping one. The files of a message are messages of their own
//! to Matrix, so the ones that were sent together are kept here

use std::{collections::VecDeque, sync::Arc};

use matrix_sdk::{
	Client, Room,
	ruma::{
		OwnedEventId, OwnedTransactionId, TransactionId,
		events::{
			AnyMessageLikeEventContent,
			room::message::{MessageType, Relation, RoomMessageEventContentWithoutRelation},
		},
	},
	send_queue::{LocalEcho, LocalEchoContent, SendHandle},
};
use matrix_sdk_ui::timeline::{SendTarget, Timeline, TimelineEventItemId};
use serde::{Deserialize, Serialize};
use tokio::sync::{Mutex, MutexGuard};

use crate::{compose::Words, events::EventSink, media::read_words, sending::resume, texts::gettext, timeline::relate};

/// The files that went out with words between them, by their transactions. The store keeps the newest ones, since files on
/// their way go on after a restart
#[derive(Default, Deserialize, Serialize)]
struct Batches(VecDeque<Vec<OwnedTransactionId>>);

impl Batches {
	const STORE_KEY: &[u8] = b"crimson.sent-together";

	/// Held while the batches change
	fn lock() -> impl Future<Output = MutexGuard<'static, ()>> {
		static CHANGE: Mutex<()> = Mutex::const_new(());
		CHANGE.lock()
	}

	async fn load(client: &Client, events: &EventSink) -> Self {
		match client.state_store().get_custom_value(Self::STORE_KEY).await {
			Ok(kept) => kept.and_then(|kept| serde_json::from_slice(&kept).ok()).unwrap_or_default(),
			Err(error) => {
				events.log(&format!("the files sent together could not be read: {error}"));
				Self::default()
			}
		}
	}

	async fn save(&self, client: &Client, events: &EventSink) {
		let kept = serde_json::to_vec(self).unwrap_or_default();

		if let Err(error) = client.state_store().set_custom_value_no_read(Self::STORE_KEY, kept).await {
			events.log(&format!("the files sent together could not be kept: {error}"));
		}
	}
}

pub async fn keep_together(room: &Room, files: Vec<OwnedTransactionId>, events: &EventSink) {
	const KEPT: usize = 50;
	let _lock = Batches::lock().await;
	let mut batches = Batches::load(&room.client(), events).await;

	batches.0.push_back(files);
	while batches.0.len() > KEPT {
		batches.0.pop_front();
	}
	batches.save(&room.client(), events).await;
}

/// Takes the file from those it went out with, and gives the others that the user did not stop
async fn take_out(client: &Client, file: &TransactionId, events: &EventSink) -> Vec<OwnedTransactionId> {
	let mut batches = Batches::load(client, events).await;
	let Some(batch) = batches.0.iter_mut().find(|batch| batch.iter().any(|other| other == file)) else { return Vec::new() };

	batch.retain(|other| other != file);
	let others = batch.clone();
	batches.save(client, events).await;
	others
}

pub async fn leave_batch(client: &Client, file: &TransactionId, events: &EventSink) {
	let _lock = Batches::lock().await;
	take_out(client, file, events).await;
}

/// A message in the send queue, as it goes out
struct Waiting {
	id: OwnedTransactionId,
	message: AnyMessageLikeEventContent,
	handle: SendHandle,
}

async fn list_waiting(room: &Room, events: &EventSink) -> Vec<Waiting> {
	let echoes = match room.send_queue().subscribe().await {
		Ok((echoes, _)) => echoes,
		Err(error) => {
			events.log(&format!("the messages on their way could not be listed: {error}"));
			return Vec::new();
		}
	};
	let read = |echo: LocalEcho| match echo.content {
		LocalEchoContent::Event { serialized_event, send_handle, .. } => match serialized_event.deserialize() {
			Ok(message) => Some(Waiting { id: echo.transaction_id, message, handle: send_handle }),
			Err(error) => {
				events.log(&format!("a message on its way could not be read: {error}"));
				None
			}
		},
		_ => None,
	};

	echoes.into_iter().filter_map(read).collect()
}

pub async fn send_again(timeline: Arc<Timeline>, transaction: String, events: EventSink) {
	let item = TimelineEventItemId::TransactionId(transaction.into());
	let result = timeline.retry_send(&item, SendTarget::Event).await;

	// A failed send turns off the queue of its chat, which would hold back the messages after it
	resume(timeline.room(), &events).await;
	if let Err(error) = result {
		events.notice_failure(gettext("The message could not be sent again."), error);
	}
}

async fn send_words(room: &Room, words: Words, thread: Option<&OwnedEventId>, events: &EventSink) {
	let text = RoomMessageEventContentWithoutRelation::new(MessageType::Text(words.content)).add_mentions(words.mentions);

	if let Err(error) = room.send_queue().send(text.with_relation(relate(thread, None)).into()).await {
		events.notice_failure(gettext("The message could not be sent."), error);
	}
}

/// Puts the words under the last of the files that is still on its way, or behind them when all went out
async fn place_words(room: &Room, words: Words, files: &[OwnedTransactionId], thread: Option<&OwnedEventId>,
	events: &EventSink) {
	let waiting = list_waiting(room, events).await;
	let (body, formatted) = (&words.content.body, &words.content.formatted);

	for file in files.iter().rev().filter_map(|file| waiting.iter().find(|message| message.id == *file)) {
		let moved = file.handle.edit_media_caption(Some(body.clone()), formatted.clone(), Some(words.mentions.clone()));
		match moved.await {
			Ok(true) => return,
			Ok(false) => {}
			Err(error) => events.log(&format!("the words did not move to another file: {error}")),
		}
	}
	send_words(room, words, thread, events).await;
}

/// Finds a place for words whose own file did not go out, or tells that none of the other files is left
pub async fn settle_words(room: &Room, words: Words, files: &[OwnedTransactionId], thread: Option<&OwnedEventId>,
	events: &EventSink) -> bool {
	let _lock = Batches::lock().await;
	let batches = Batches::load(&room.client(), events).await;
	let left: Vec<_> = files.iter().filter(|file| batches.0.iter().any(|batch| batch.contains(file))).cloned().collect();

	if left.is_empty() {
		return false;
	}
	place_words(room, words, &left, thread, events).await;
	true
}

/// Takes the message out of the chat, and lets the ones behind it out
pub async fn cancel(room: Room, transaction: String, events: EventSink) {
	stop(&room, transaction.into(), &events).await;
	resume(&room, &events).await;
}

/// The words of a file go to another one that went out with it, unless the user stopped them all
async fn stop(room: &Room, transaction: OwnedTransactionId, events: &EventSink) {
	let _lock = Batches::lock().await;
	let waiting = list_waiting(room, events).await;
	// It went out, or was stopped already
	let Some(stopped) = waiting.into_iter().find(|message| message.id == transaction) else { return };
	match stopped.handle.abort().await {
		Ok(true) => {}
		Ok(false) => return events.notice(gettext("The message was already sent.")),
		Err(error) => return events.notice_failure(gettext("The message could not be stopped."), error),
	}
	let others = take_out(&room.client(), &transaction, events).await;
	let AnyMessageLikeEventContent::RoomMessage(message) = &stopped.message else { return };
	let thread = match &message.relates_to {
		Some(Relation::Thread(thread)) => Some(&thread.event_id),
		_ => None,
	};
	if let Some(words) = read_words(message).filter(|_| !others.is_empty()) {
		place_words(room, words, &others, thread, events).await;
	}
}
