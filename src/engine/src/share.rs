//! Sharing a person, a chat or a space, as the matrix.to link that every Matrix app opens

use matrix_sdk::{
	Client, Room,
	ruma::{OwnedServerName, RoomAliasId, RoomId, UserId, events::room::message::RoomMessageEventContent},
};
use serde_json::json;

use crate::{events::EventSink, saved, sending::find_block, texts::gettext};

/// The servers know a chat that the user is not in
async fn find_link(client: &Client, id: &str, via: Vec<OwnedServerName>) -> Option<String> {
	if let Ok(person) = UserId::parse(id) {
		return Some(person.matrix_to_uri().to_string());
	}
	if let Ok(address) = RoomAliasId::parse(id) {
		return Some(address.matrix_to_uri().to_string());
	}
	let id = RoomId::parse(id).ok()?;
	if !via.is_empty() {
		return Some(id.matrix_to_uri_via(via).to_string());
	}
	client.get_room(&id)?.matrix_to_permalink().await.ok().map(|link| link.to_string())
}

/// Answers with a "message-link" event
pub async fn copy_link(client: Client, id: String, via: Vec<OwnedServerName>, events: EventSink) {
	match find_link(&client, &id, via).await {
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
	let Some(link) = find_link(&client, &id, Vec::new()).await else {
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
