//! The name, picture and description of a chat or of the user, as the user changes them

use matrix_sdk::{Client, Room};
use serde::{Deserialize, Serialize};
use serde_json::json;

use crate::{access, events::EventSink, kept::Kept, media, texts::gettext};

/// How everyone sees the user. The picture is the request for it
#[derive(Clone, Default, Deserialize, Serialize)]
struct Profile {
	name: String,
	avatar: String,
}

static PROFILE: Kept<Profile> = Kept::new(b"crimson.own-profile");

fn send_profile(client: &Client, events: &EventSink) {
	let Profile { name, avatar } = PROFILE.get();
	// The app never has to show the Matrix ID
	let name = if name.is_empty() { client.user_id().map(|id| id.localpart().to_owned()).unwrap_or_default() } else { name };

	events.send(json!({"event": "profile", "name": name, "avatar": avatar}));
}

async fn load_profile(client: &Client) -> matrix_sdk::Result<()> {
	let account = client.account();
	let name = account.get_display_name().await?.unwrap_or_default();
	let avatar = media::describe_avatar(account.get_avatar_url().await?.as_deref());

	PROFILE.change(client, |profile| *profile = Profile { name, avatar }).await
}

/// What the server has now, or what this device knows when it cannot tell
async fn refresh_profile(client: &Client, events: &EventSink) {
	if let Err(error) = load_profile(client).await {
		events.log(&format!("the user's own profile did not load: {error}"));
	}
	send_profile(client, events);
}

/// What this device knows shows at once
pub async fn show_profile(client: Client, events: EventSink) {
	if let Err(error) = PROFILE.load(&client).await {
		events.log(&format!("the user's own profile could not be read: {error}"));
	}
	send_profile(&client, &events);
	refresh_profile(&client, &events).await;
}

/// The file is one the app made for this, already as small as a profile picture needs to be
async fn read_picture(path: &str) -> std::io::Result<Vec<u8>> {
	let bytes = tokio::fs::read(path).await?;
	tokio::fs::remove_file(path).await?;
	Ok(bytes)
}

/// The settings already show what the user chose, so after a failure they hear that it does not count
async fn report(client: &Client, result: Result<(), String>, events: &EventSink) {
	match result {
		Ok(()) => refresh_profile(client, events).await,
		Err(error) => {
			events.notice(events.explain(gettext("The change was not saved."), error));
			events.send(json!({"event": "profile-refused"}));
		}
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
	let result = client.account().set_display_name(Some(&name)).await.map_err(|error| error.to_string());

	report(&client, result, &events).await;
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
	let result = result.await;

	report(&client, result, &events).await;
}
