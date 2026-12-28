//! Sharing a person, a chat or a space, as the matrix.to link that every Matrix app opens

use matrix_sdk::{
	Client, Room, RoomState,
	ruma::{
		EventId, OwnedEventId, OwnedServerName, RoomAliasId, RoomId, UserId, events::room::message::RoomMessageEventContent,
	},
};
use serde_json::json;

use crate::{events::EventSink, saved, sending::find_block, texts::gettext};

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

/// Answers with a "message-link" event
pub async fn copy_link(client: Client, id: String, via: Vec<OwnedServerName>, event_id: String, events: EventSink) {
	match find_link(&client, &id, via, EventId::parse(&event_id).ok()).await {
		Some(link) => events.send(json!({"event": "message-link", "link": link})),
		None => events.notice(gettext("The link could not be created.")),
	}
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
	let message = match room.send_queue().send(content.into()).await {
		Ok(_) => gettext("Shared"),
		Err(error) => events.plain(gettext("The link could not be shared."), error),
	};
	events.notice(message);
}
