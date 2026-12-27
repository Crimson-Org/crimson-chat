//! Keeps the rules for pictures: what every device of the account follows, and what the user chose for single messages
//! on this one

use std::sync::{Arc, LazyLock};

use futures_util::{StreamExt, pin_mut};
use matrix_sdk::{
	Client, Room,
	ruma::{
		events::{GlobalAccountDataEventType, RoomAccountDataEventType, room::join_rules::JoinRule},
		serde::Raw,
	},
};
use serde_json::{Map, Value, json, value::to_raw_value};
use tokio::sync::{Mutex, watch};

use crate::{
	events::EventSink,
	patience::Patience,
	picture_rules::{Choices, PictureConfig, PictureRules},
	texts::gettext,
};

const STORE_KEY: &[u8] = b"crimson.chosen-pictures";
/// The name of the event in Matrix, and the one that apps used before it was there. An account that has the first
/// follows only that one
const TYPES: [&str; 2] = ["m.media_preview_config", "io.element.msc4278.media_preview_config"];

fn rules() -> &'static watch::Sender<Arc<PictureRules>> {
	static RULES: LazyLock<watch::Sender<Arc<PictureRules>>> = LazyLock::new(Default::default);
	&RULES
}

/// The rules, and each change of them
pub fn follow_rules() -> watch::Receiver<Arc<PictureRules>> {
	rules().subscribe()
}

pub fn get_rules() -> Arc<PictureRules> {
	rules().borrow().clone()
}

/// What the server or the store holds of an event, where an empty one is as good as none
fn read_content<T>(content: Option<Raw<T>>) -> Option<Map<String, Value>> {
	content.and_then(|content| content.deserialize_as_unchecked::<Map<String, Value>>().ok())
		.filter(|content| !content.is_empty())
}

/// What this device last heard from the server, or None when it never heard of it
async fn read_store(client: &Client) -> matrix_sdk::Result<Option<PictureConfig>> {
	for name in TYPES {
		let kept = client.account().account_data_raw(GlobalAccountDataEventType::from(name)).await?;
		if let Some(content) = read_content(kept) {
			return Ok(Some(PictureConfig::read(&content)));
		}
	}
	// A device that has chats heard of everything else in the account with them
	Ok((!client.rooms().is_empty()).then(PictureConfig::default))
}

fn change_rules(change: impl FnOnce(&mut PictureRules)) {
	rules().send_modify(|rules| change(Arc::make_mut(rules)));
}

/// Reads the rules before anything shows, so no picture loads that has to wait
pub async fn load(client: &Client, events: &EventSink) -> matrix_sdk::Result<()> {
	let choices = client.state_store().get_custom_value(STORE_KEY).await?;
	let choices = choices.map_or(Ok(Choices::default()), |choices| serde_json::from_slice(&choices));
	let choices = choices.unwrap_or_else(|error| {
		events.log(&format!("which pictures the user showed or hid could not be read: {error}"));
		Choices::default()
	});
	let kept = read_store(client).await?;

	change_rules(|rules| *rules = PictureRules { kept, wanted: PictureConfig::default(), choices });
	Ok(())
}

/// Sends the rules of the account in a "picture-rules" event, once they are known
fn tell(events: &EventSink) {
	let rules = get_rules();

	if rules.kept.is_some() {
		events.send(json!({"event": "picture-rules", "previews": rules.previews(),
			"shows-invite-pictures": rules.shows_invite_avatars()}));
	}
}

/// One at a time asks the server or changes what it has, so the last answer is always the newest
static SERVER: Mutex<()> = Mutex::const_new(());

/// The event that the account follows, by its name
async fn fetch(client: &Client) -> matrix_sdk::Result<(&'static str, Map<String, Value>)> {
	let [name, former_name] = TYPES;
	let fetch = async |name: &str| client.account().fetch_account_data(name.into()).await.map(read_content);

	if let Some(content) = fetch(name).await? {
		return Ok((name, content));
	}
	Ok((former_name, fetch(former_name).await?.unwrap_or_default()))
}

async fn refresh(client: &Client) -> matrix_sdk::Result<()> {
	let _turn = SERVER.lock().await;
	let (_, content) = fetch(client).await?;

	change_rules(|rules| rules.kept = Some(PictureConfig::read(&content)));
	Ok(())
}

/// Keeps the rules as the server has them, also when another device changes them
pub async fn follow_account(client: Client, events: EventSink) {
	let mut patience = Patience::new();

	tell(&events);
	let changes = loop {
		match client.account().observe_media_preview_config().await {
			Ok((_, changes)) => break changes,
			Err(error) => events.log(&format!("changes of which pictures show are not heard: {error}")),
		}
		patience.wait().await;
	};
	pin_mut!(changes);
	loop {
		if let Err(error) = refresh(&client).await {
			events.log(&format!("which pictures show did not load: {error}"));
			tokio::select! {
				() = patience.wait() => {}
				Some(_) = changes.next() => {}
			}
			continue;
		}
		tell(&events);
		patience = Patience::new();
		if changes.next().await.is_none() {
			return;
		}
	}
}

/// Changes the event that the account follows, and leaves what else other apps keep in it
async fn save(client: &Client, wanted: PictureConfig) -> matrix_sdk::Result<PictureConfig> {
	let (name, mut content) = fetch(client).await?;

	wanted.write(&mut content);
	client.account().set_account_data_raw(name.into(), Raw::from_json(to_raw_value(&content)?)).await?;
	Ok(PictureConfig::read(&content))
}

/// The choice counts at once, and until the server has it or refuses it
pub async fn change_account(client: Client, choice: PictureConfig, events: EventSink) {
	change_rules(|rules| rules.wanted = choice.over(rules.wanted));
	let _turn = SERVER.lock().await;
	let wanted = get_rules().wanted;
	if wanted == PictureConfig::default() {
		// It went to the server together with the one before it
		return;
	}
	let saved = save(&client, wanted).await;
	change_rules(|rules| {
		rules.wanted = rules.wanted.without(wanted);
		if let Ok(kept) = &saved {
			rules.kept = Some(*kept);
		}
	});
	if let Err(error) = saved {
		events.notice_failure(gettext("The setting could not be saved.\nCheck your connection and try again."), error);
		tell(&events);
	}
}

/// Shows or hides the pictures of one message, which stays so
pub async fn choose_message(client: Client, event_id: String, is_shown: bool, events: EventSink) {
	static SAVING: Mutex<()> = Mutex::const_new(());

	change_rules(|rules| rules.choices.choose(event_id, is_shown));
	// Whichever saves last writes what counts then
	let _lock = SAVING.lock().await;
	let kept = serde_json::to_vec(&get_rules().choices).unwrap_or_default();
	if let Err(error) = client.state_store().set_custom_value_no_read(STORE_KEY, kept).await {
		events.log(&format!("whether a picture shows could not be kept: {error}"));
	}
}

/// What the user chose for this chat alone, in an app that offers it, as it is when the chat opens
pub async fn read_chat(room: &Room, events: &EventSink) -> PictureConfig {
	for name in TYPES {
		match room.account_data(RoomAccountDataEventType::from(name)).await {
			Ok(event) => {
				let content = event.and_then(|event| event.get_field::<Map<String, Value>>("content").ok().flatten());
				if let Some(content) = content.filter(|content| !content.is_empty()) {
					return PictureConfig::read(&content);
				}
			}
			Err(error) => events.log(&format!("which pictures show in a chat could not be read: {error}")),
		}
	}
	PictureConfig::default()
}

/// Whether not everyone may join. A chat whose rule is unknown counts as one that anyone may
pub fn is_private(room: &Room) -> bool {
	matches!(room.join_rule(),
		Some(JoinRule::Invite | JoinRule::Knock | JoinRule::Restricted(_) | JoinRule::KnockRestricted(_)))
}
