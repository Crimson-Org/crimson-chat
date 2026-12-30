//! Sharing a person, a chat or a space, as the matrix.to link that every Matrix app opens

use matrix_sdk::{
	Client, Room, RoomState,
	ruma::{
		EventId, OwnedEventId, OwnedServerName, RoomAliasId, RoomId, UserId, events::room::message::RoomMessageEventContent,
	},
};
use serde_json::json;

use crate::{access::explain_link, directory::known_room, events::EventSink, saved, sending::find_block, texts::gettext};

/// The servers know a chat that the user is not in, and none means the user's own. The message is one in the chat
async fn find_link(client: &Client, id: &str, via: Vec<OwnedServerName>, message: Option<OwnedEventId>)
	-> Option<String> {
	if let Ok(person) = UserId::parse(id) {
		return Some(person.matrix_to_uri().to_string());
	}
	if let Ok(address) = RoomAliasId::parse(id) {
		return Some(address.matrix_to_uri().to_string());
	}
	let id = RoomId::parse(id).ok()?;
	let room = client.get_room(&id).filter(|room| via.is_empty() && room.state() == RoomState::Joined);
	let via = if via.is_empty() { vec![client.user_id()?.server_name().to_owned()] } else { via };
	let link = match (room, message) {
		(Some(room), Some(message)) => room.matrix_to_event_permalink(message).await.ok()?,
		(Some(room), None) => room.matrix_to_permalink().await.ok()?,
		(None, Some(message)) => id.matrix_to_event_uri_via(message, via),
		(None, None) => id.matrix_to_uri_via(via),
	};
	Some(link.to_string())
}

/// Answers with a "message-link" event, whose message tells that the link is copied
fn send_link(link: Option<String>, message: Option<String>, events: &EventSink) {
	let message = message.unwrap_or_else(|| gettext("Link copied"));
	match link {
		Some(link) => events.send(json!({"event": "message-link", "link": link, "message": message})),
		None => events.notice(gettext("The link could not be created.")),
	}
}

pub async fn copy_link(client: Client, id: String, via: Vec<OwnedServerName>, event_id: String, events: EventSink) {
	let room = known_room(&client, &id).filter(|_| event_id.is_empty()).and_then(|room| client.get_room(&room));
	let message = room.and_then(|room| explain_link(&room));
	send_link(find_link(&client, &id, via, EventId::parse(&event_id).ok()).await, message, &events);
}

/// The device only hears later that the chat now lets everyone in, so nothing here asks it who can join
pub async fn copy_open_link(room: &Room, events: &EventSink) {
	send_link(find_link(&room.client(), room.room_id().as_str(), Vec::new(), None).await, None, events);
}

/// What a chat is called to everyone, where the app names one without a name in the user's own language
fn find_shared_name(client: &Client, id: &str) -> Option<String> {
	Some(client.get_room(&RoomId::parse(id).ok()?)?.cached_display_name()?.to_string())
}

/// Sends the link under the name of what it leads to, to the room or else to Saved Messages
pub async fn share(client: Client, id: String, name: String, room: Option<Room>, events: EventSink) {
	let name = find_shared_name(&client, &id).unwrap_or(name);
	let room = match room {
		Some(room) => Ok(room),
		None => saved::find_or_create(&client).await,
	};
	let room = match room {
		Ok(room) => room,
		Err(error) => {
			return events.notice_failure(gettext("The link could not be shared."), error);
		}
	};
	let Some(link) = find_link(&client, &id, Vec::new(), None).await else {
		return events.notice(gettext("The link could not be shared."));
	};
	if let Some(block) = find_block(&room, &events).await {
		return events.notice(block);
	}
	let html = format!("<a href=\"{link}\">{}</a>", glib::markup_escape_text(&name));
	let content = RoomMessageEventContent::text_html(format!("{name}: {link}"), html);
	match room.send_queue().send(content.into()).await {
		Ok(_) => events.notice_sent(room.room_id(), gettext("Shared")),
		Err(error) => events.notice_failure(gettext("The link could not be shared."), error),
	}
}
