//! What the user may do in the open chat, and who runs it, kept up to date while it is open

use std::{collections::BTreeSet, future::pending};

use futures_util::{FutureExt, StreamExt, stream::{self, BoxStream}};
use matrix_sdk::{
	Room,
	ruma::{
		OwnedUserId,
		events::{MessageLikeEventType, StateEventType, room::power_levels::RoomPowerLevels},
	},
};
use matrix_sdk_crypto::{IdentityState, IdentityStatusChange};
use serde_json::{Map, Value, json};

use crate::{
	events::EventSink,
	levels::{Right, Role},
	patience::Patience,
	people::name_person,
	sending::{find_doubted, follow_doubts},
	voice::presence::membership_type,
};

/// The link to the chat that this one moved to, or empty. The servers of this chat most likely know the new one
async fn find_new_chat(room: &Room, events: &EventSink) -> String {
	let Some(successor) = room.successor_room() else { return String::new() };
	let via = room.route().await.unwrap_or_else(|error| {
		events.log(&format!("the servers of a moved chat are not known: {error}"));
		Vec::new()
	});

	successor.room_id.matrix_to_uri_via(via).to_string()
}

/// The label of everyone who runs the chat, by their ID. A chat may let its creators do everything without a level
fn list_roles(levels: &RoomPowerLevels) -> Map<String, Value> {
	let creators = levels.rules.privileged_creators.iter().flatten();

	levels.users.keys().chain(creators)
		.map(|user| (user.to_string(), Role::of(levels.for_user(user)).label()))
		.filter(|(_, label)| !label.is_empty())
		.map(|(user, label)| (user, json!(label)))
		.collect()
}

type IdentityChanges = BoxStream<'static, Vec<IdentityStatusChange>>;

/// Hears who changed their keys, once all members are here, since the library follows only those it knows
async fn follow_identities(room: Room, events: EventSink) -> IdentityChanges {
	let mut patience = Patience::new();

	loop {
		let changes = match room.sync_members().await {
			Ok(()) => room.subscribe_to_identity_status_changes().await,
			Err(error) => Err(error),
		};
		match changes {
			// The members are here now, so whoever is in doubt among them is known too
			Ok(changes) => return stream::iter([Vec::new()]).chain(changes).boxed(),
			Err(error) => events.log(&format!("changed keys of members are not known yet: {error}")),
		}
		patience.wait().await;
	}
}

/// The people whom the user confirmed, and who changed their keys since. Someone else may be behind the new ones, so
/// nothing goes out to a chat with them before the user decides
#[derive(Default)]
struct Changed {
	people: BTreeSet<OwnedUserId>,
	changes: Option<IdentityChanges>,
}

impl Changed {
	fn follow(&mut self, room: &Room, events: &EventSink) {
		if self.changes.is_none() && room.encryption_state().is_encrypted() {
			self.changes = Some(follow_identities(room.clone(), events.clone()).flatten_stream().boxed());
		}
	}

	async fn next(&mut self) {
		let changes = match &mut self.changes {
			Some(changes) => changes.next().await,
			None => None,
		};
		let Some(changes) = changes else { return pending().await };

		for change in changes {
			if change.changed_to == IdentityState::VerificationViolation {
				self.people.insert(change.user_id);
			} else {
				self.people.remove(&change.user_id);
			}
		}
	}

	async fn find(&mut self, room: &Room, events: &EventSink) -> Option<OwnedUserId> {
		if let Some(person) = self.people.first() {
			return Some(person.clone());
		}
		find_doubted(room).await.unwrap_or_else(|error| {
			// Nothing goes out while this is not known
			events.log(&format!("nobody knows whether the members are confirmed: {error}"));
			None
		})
	}
}

async fn describe_rights(room: &Room, changed: Option<OwnedUserId>, open: i64, events: &EventSink) -> Value {
	let (changed_id, changed_name) = name_person(room, changed).await;
	let levels = room.power_levels().await.ok();
	let own = room.own_user_id();
	let can = |right: &dyn Fn(&RoomPowerLevels) -> bool| levels.as_ref().is_some_and(right);
	let may_write = |levels: &RoomPowerLevels| levels.user_can_send_message(own, MessageLikeEventType::RoomMessage);

	json!({
		"event": "rights",
		"open": open,
		// Everyone may write in a chat that sets no levels, or whose levels are still on their way
		"can-write": levels.as_ref().is_none_or(may_write),
		"can-pin": can(&|levels| levels.user_can_send_state(own, StateEventType::RoomPinnedEvents)),
		"can-talk": can(&|levels| levels.user_can_send_state(own, membership_type())),
		"can-all-talk": can(&|levels| Right::Talk.holder(levels) == Role::Member),
		"can-change-levels": can(&|levels| levels.user_can_send_state(own, StateEventType::RoomPowerLevels)),
		"can-delete": can(&|levels| levels.user_can_redact_event_of_other(own)),
		"roles": levels.as_ref().map(list_roles).unwrap_or_default(),
		"new-chat": find_new_chat(room, events).await,
		"is-encrypted": room.encryption_state().is_encrypted(),
		"changed-id": changed_id,
		"changed-name": changed_name,
	})
}

pub async fn follow_rights(room: Room, open: i64, events: EventSink) {
	let mut changes = room.subscribe_info();
	let mut doubts = follow_doubts();
	let mut changed = Changed::default();
	let mut sent = None;
	loop {
		changed.follow(&room, &events);
		let rights = describe_rights(&room, changed.find(&room, &events).await, open, &events).await;
		if sent.as_ref() != Some(&rights) {
			events.send(rights.clone());
			sent = Some(rights);
		}
		let is_going_on = tokio::select! {
			change = changes.next() => change.is_some(),
			() = changed.next() => true,
			change = doubts.changed() => change.is_ok(),
		};
		if !is_going_on {
			return;
		}
	}
}
