//! Calls to the user in a direct chat, which ring on each of their devices until they answer or decline on one of them,
//! the caller gives up, or nobody comes for a while

use std::{future::ready, pin::pin, time::Duration};

use matrix_sdk::{
	Client, Room,
	notification_settings::RoomNotificationMode,
	ruma::{
		EventId, MilliSecondsSinceUnixEpoch, OwnedEventId,
		events::{
			AnySyncMessageLikeEvent, SyncMessageLikeEvent,
			rtc::notification::OriginalSyncRtcNotificationEvent,
		},
	},
};
use serde_json::json;
use tokio::{sync::mpsc::unbounded_channel, time::sleep};
use vermiculatum::notification::{EVENT_TYPE, Invite, Kind, Received};

use crate::{events::EventSink, rooms::{describe_room, is_with_person}};

pub const LONGEST_RING: Duration = Duration::from_secs(30);

enum End {
	/// The user joined or declined, here or on another device
	Settled,
	Missed,
}

fn read_invite(event: &OriginalSyncRtcNotificationEvent) -> Option<Invite> {
	let content = serde_json::to_value(&event.content).ok()?;
	match Received::parse(EVENT_TYPE, &content).ok()? {
		Received::Invite(invite) => Some(invite),
		_ => None,
	}
}

/// How long the call may ring, or None when it is not for the user or over already, such as one from before the start
fn find_time_left(invite: &Invite, event: &OriginalSyncRtcNotificationEvent, own: &str) -> Option<Duration> {
	let now = u64::from(MilliSecondsSinceUnixEpoch::now().get());
	let sent = u64::from(event.origin_server_ts.get());
	let is_for_user = invite.kind() != Some(Kind::Notification) && invite.is_for(own, event.sender.as_str(), sent, now);

	is_for_user.then(|| Duration::from_millis(invite.expires_ts(sent, now).saturating_sub(now)).min(LONGEST_RING))
}

fn is_user_there(room: &Room) -> bool {
	room.active_room_call_participants().iter().any(|user| user == room.own_user_id())
}

async fn wait_for_end(room: &Room, ring: &EventId, time_left: Duration) -> End {
	let (_subscription, mut declines) = room.subscribe_to_call_decline_events(ring);
	let mut changes = room.subscribe_info();
	let mut time_out = pin!(sleep(time_left));
	// The call may ring before the chat shows the caller in it
	let mut was_going = false;
	loop {
		let is_going = room.has_active_room_call();
		if is_user_there(room) {
			return End::Settled;
		}
		if was_going && !is_going {
			return End::Missed;
		}
		was_going |= is_going;
		tokio::select! {
			() = &mut time_out => return End::Missed,
			Ok(user) = declines.recv() => if user == room.own_user_id() {
				return End::Settled;
			},
			Some(_) = changes.next() => {}
		}
	}
}

async fn ring(event: OriginalSyncRtcNotificationEvent, room: Room, events: EventSink) {
	let Some(time_left) = read_invite(&event).and_then(|invite| find_time_left(&invite, &event, room.own_user_id().as_str()))
	else { return };
	let is_silenced = room.notification_mode().await == Some(RoomNotificationMode::Mute);
	if is_silenced || is_user_there(&room) || !is_with_person(&room).await {
		return;
	}
	let (chat, id) = (describe_room(&room).await, event.event_id.as_str());
	events.send(json!({"event": "call-ring", "chat": chat, "ring": id}));
	let end = wait_for_end(&room, &event.event_id, time_left).await;
	events.send(json!({"event": "call-ring-over", "chat": chat, "ring": id, "is-missed": matches!(end, End::Missed)}));
}

/// Tells when a call starts and stops to ring
pub fn follow_rings(client: &Client, events: EventSink) {
	// The event has several names, while a handler for its own type only hears the newest
	client.add_event_handler(move |event: AnySyncMessageLikeEvent, room: Room| {
		if let AnySyncMessageLikeEvent::RtcNotification(SyncMessageLikeEvent::Original(event)) = event {
			// The sync waits for its handlers, so the ring goes on beside it
			tokio::spawn(ring(event, room, events.clone()));
		}
		ready(())
	});
}

/// Ends once someone else turns down a call in the chat
pub async fn wait_for_decline(room: &Room) {
	let (client, own) = (room.client(), room.own_user_id().to_owned());
	let (declines, mut heard) = unbounded_channel();
	let handler = client.add_room_event_handler(room.room_id(), move |event: AnySyncMessageLikeEvent| {
		if matches!(event, AnySyncMessageLikeEvent::RtcDecline(_)) && event.sender() != own {
			let _ = declines.send(());
		}
		ready(())
	});
	let _subscription = client.event_handler_drop_guard(handler);
	heard.recv().await;
}

/// Stops the ring on the user's other devices as well, and tells the caller
pub async fn decline(room: Room, ring: OwnedEventId, events: EventSink) {
	let declined = match room.make_decline_call_event(&ring).await {
		Ok(content) => room.send(content).await.map(drop).map_err(|error| error.to_string()),
		Err(error) => Err(error.to_string()),
	};
	if let Err(error) = declined {
		events.log(&format!("the caller does not know that the user declined: {error}"));
	}
}
