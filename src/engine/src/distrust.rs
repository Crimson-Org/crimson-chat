//! Messages that stay hidden, since nothing proves who wrote them

use std::{collections::BTreeSet, sync::Arc};

use futures_util::{StreamExt, stream};
use matrix_sdk_crypto::types::events::UtdCause;
use matrix_sdk_ui::timeline::{EncryptedMessage, Timeline, TimelineItem};

use crate::{events::EventSink, texts::marked};

/// What stands for a hidden message, about whoever wrote it and about the user, or None for one that is only locked
pub fn describe_distrust(message: &EncryptedMessage) -> Option<(&'static str, &'static str)> {
	let EncryptedMessage::MegolmV1AesSha2 { cause, .. } = message else { return None };

	match cause {
		UtdCause::UnsignedDevice | UtdCause::UnknownDevice => Some((
			marked("{name} wrote a message on an unconfirmed device"),
			marked("You wrote a message on an unconfirmed device"),
		)),
		UtdCause::VerificationViolation => Some((
			marked("{name} wrote a message, but is no longer confirmed"),
			marked("You wrote a message, but are no longer confirmed"),
		)),
		_ => None,
	}
}

fn find_hidden_session(item: &Arc<TimelineItem>) -> Option<String> {
	let message = item.as_event()?.content().as_unable_to_decrypt()?;
	let EncryptedMessage::MegolmV1AesSha2 { session_id, .. } = message else { return None };

	describe_distrust(message).map(|_| session_id.clone())
}

/// Shows the hidden messages of the chat once their device or their sender is confirmed
pub async fn follow_trust(timeline: Arc<Timeline>, events: EventSink) {
	let encryption = timeline.room().client().encryption();
	let (devices, people) = match (encryption.devices_stream().await, encryption.user_identities_stream().await) {
		(Ok(devices), Ok(people)) => (devices, people),
		(Err(error), _) | (_, Err(error)) => {
			return events.log(&format!("hidden messages stay hidden until the chat opens again: {error}"));
		}
	};
	let mut changes = stream::select(devices.map(drop), people.map(drop));

	loop {
		let sessions: BTreeSet<String> = timeline.items().await.iter().filter_map(find_hidden_session).collect();
		if !sessions.is_empty() {
			timeline.retry_decryption(sessions).await;
		}
		if changes.next().await.is_none() {
			return;
		}
	}
}
