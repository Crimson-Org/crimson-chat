//! The name, picture and description of a chat or of the user, as the user changes them

use matrix_sdk::{Client, Room};

use crate::{access, events::EventSink, send_profile, texts::gettext};

/// The file is one the app made for this, already as small as a profile picture needs to be
async fn read_picture(path: &str) -> std::io::Result<Vec<u8>> {
	let bytes = tokio::fs::read(path).await?;
	tokio::fs::remove_file(path).await?;
	Ok(bytes)
}

fn report(result: Result<(), String>, events: &EventSink) {
	if let Err(error) = result {
		events.notice_failure(gettext("The change was not saved.\nCheck your connection and try again."), error);
	}
}

pub async fn set_room_name(room: Room, name: String, events: EventSink) {
	access::report(&room, room.set_name(name).await.map(drop).map_err(|error| error.to_string()), &events).await;
}

pub async fn set_room_topic(room: Room, topic: String, events: EventSink) {
	access::report(&room, room.set_room_topic(&topic).await.map(drop).map_err(|error| error.to_string()), &events).await;
}

/// An empty path takes the picture away
pub async fn set_room_picture(room: Room, path: String, events: EventSink) {
	let result = async {
		if path.is_empty() {
			return room.remove_avatar().await.map(drop).map_err(|error| error.to_string());
		}
		let bytes = read_picture(&path).await.map_err(|error| error.to_string())?;
		room.upload_avatar(&mime::IMAGE_PNG, bytes, None).await.map(drop).map_err(|error| error.to_string())
	};
	access::report(&room, result.await, &events).await;
}

pub async fn set_own_name(client: Client, name: String, events: EventSink) {
	report(client.account().set_display_name(Some(&name)).await.map_err(|error| error.to_string()), &events);
	send_profile(client, events).await;
}

/// An empty path takes the picture away
pub async fn set_own_picture(client: Client, path: String, events: EventSink) {
	let result = async {
		if path.is_empty() {
			return client.account().set_avatar_url(None).await.map_err(|error| error.to_string());
		}
		let bytes = read_picture(&path).await.map_err(|error| error.to_string())?;
		client.account().upload_avatar(&mime::IMAGE_PNG, bytes).await.map(drop).map_err(|error| error.to_string())
	};
	report(result.await, &events);
	send_profile(client, events).await;
}
