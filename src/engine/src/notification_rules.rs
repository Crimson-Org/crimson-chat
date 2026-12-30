//! What notifies, as the push rules on the server say, so every device of the user agrees. Each chat follows the rule
//! for its kind unless the user gave it a mode of its own.

use std::collections::HashMap;

use matrix_sdk::{
	Client, RoomState,
	NotificationSettingsError,
	notification_settings::{
		IsEncrypted, IsOneToOne, NotificationSettings, RoomNotificationMode,
	},
	ruma::{
		RoomId,
		push::{PredefinedOverrideRuleId, RuleKind},
	},
};
use serde::{Deserialize, Serialize};
use serde_json::json;
use tokio::sync::watch;

use crate::{events::EventSink, room_names::describe_name, shown_rows::Shown, texts::gettext};

#[derive(Clone, Copy, Deserialize, PartialEq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Mode {
	/// Only for a chat, which then follows the rule for its kind
	Usual,
	All,
	Mentions,
	Off,
}

impl From<RoomNotificationMode> for Mode {
	fn from(mode: RoomNotificationMode) -> Self {
		match mode {
			RoomNotificationMode::AllMessages => Self::All,
			RoomNotificationMode::MentionsAndKeywordsOnly => Self::Mentions,
			RoomNotificationMode::Mute => Self::Off,
		}
	}
}

impl Mode {
	fn for_room(self) -> Option<RoomNotificationMode> {
		match self {
			Self::Usual => None,
			Self::All => Some(RoomNotificationMode::AllMessages),
			Self::Mentions => Some(RoomNotificationMode::MentionsAndKeywordsOnly),
			Self::Off => Some(RoomNotificationMode::Mute),
		}
	}
}

/// What notifies in every chat, whatever its mode says about plain messages
#[derive(Clone, Copy, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Occasion {
	OwnMention,
	EveryoneMention,
	Invite,
}

impl Occasion {
	fn rule(self) -> PredefinedOverrideRuleId {
		match self {
			Self::OwnMention => PredefinedOverrideRuleId::IsUserMention,
			Self::EveryoneMention => PredefinedOverrideRuleId::IsRoomMention,
			Self::Invite => PredefinedOverrideRuleId::InviteForMe,
		}
	}
}

pub enum RuleChange {
	Room { room: String, mode: Mode },
	/// Every chat of two people, or every larger one, that has no mode of its own
	Kind { is_direct: bool, notifies: bool },
	Occasion { occasion: Occasion, notifies: bool },
	Keyword { word: String, is_added: bool },
}

async fn describe_rules(client: &Client, settings: &NotificationSettings) -> serde_json::Value {
	let mut rooms = HashMap::new();
	for room in settings.get_rooms_with_user_defined_rules(None).await {
		let Ok(id) = RoomId::parse(&room) else { continue };
		if let Some(mode) = settings.get_user_defined_room_notification_mode(&id).await {
			rooms.insert(room, Mode::from(mode));
		}
	}
	// A chat the user left may still have its rule, which changes nothing
	let rooms: Vec<_> = rooms
		.into_iter()
		.filter_map(|(id, mode)| {
			let room = client.get_room(&RoomId::parse(&id).ok()?).filter(|room| room.state() == RoomState::Joined)?;
			let name = room.cached_display_name().map(describe_name).unwrap_or_else(|| id.clone());
			Some(json!({"id": id, "name": name, "mode": mode}))
		})
		.collect();
	let notifies_kind = async |is_one_to_one| {
		let mode = settings.get_default_room_notification_mode(IsEncrypted::Yes, is_one_to_one).await;
		mode == RoomNotificationMode::AllMessages
	};
	let is_on = async |occasion: Occasion| {
		settings.is_push_rule_enabled(RuleKind::Override, occasion.rule()).await.unwrap_or(false)
	};
	let keywords: Vec<String> = settings.enabled_keywords().await.into_iter().collect();
	json!({
		"event": "notification-rules",
		"rooms": rooms,
		"direct": notifies_kind(IsOneToOne::Yes).await,
		"groups": notifies_kind(IsOneToOne::No).await,
		"own-mentions": is_on(Occasion::OwnMention).await,
		"everyone-mentions": is_on(Occasion::EveryoneMention).await,
		"invites": is_on(Occasion::Invite).await,
		"keywords": keywords,
	})
}

/// Sends the rules now and after each change, also one made on another device, and tells the open chat which words to mark
pub async fn follow_rules(client: Client, settings: NotificationSettings, shown: watch::Sender<Shown>, events: EventSink) {
	let mut changes = settings.subscribe_to_changes();
	loop {
		let keywords: Vec<String> = settings.enabled_keywords().await.into_iter().collect();
		shown.send_if_modified(|shown| {
			let is_new = shown.keywords != keywords;
			shown.keywords = keywords;
			is_new
		});
		events.send(describe_rules(&client, &settings).await);
		if changes.recv().await.is_err_and(|error| matches!(error, tokio::sync::broadcast::error::RecvError::Closed)) {
			return;
		}
	}
}

async fn set_room_mode(settings: &NotificationSettings, room: &str, mode: Mode)
	-> Result<(), NotificationSettingsError> {
	let id = RoomId::parse(room).map_err(|error| NotificationSettingsError::InvalidParameter(error.to_string()))?;
	match mode.for_room() {
		Some(mode) => settings.set_room_notification_mode(&id, mode).await,
		None => settings.delete_user_defined_room_rules(&id).await,
	}
}

/// Encrypted and plain chats have rules of their own, which people never tell apart
async fn set_kind(settings: &NotificationSettings, is_direct: bool, notifies: bool) -> Result<(), NotificationSettingsError> {
	let mode = if notifies { RoomNotificationMode::AllMessages } else { RoomNotificationMode::MentionsAndKeywordsOnly };
	for is_encrypted in [true, false] {
		settings.set_default_room_notification_mode(is_encrypted.into(), is_direct.into(), mode).await?;
	}
	Ok(())
}

/// The rules go out again after the change, so a switch that could not change goes back
pub async fn change_rule(client: Client, settings: NotificationSettings, change: RuleChange, events: EventSink) {
	let result = match change {
		RuleChange::Room { room, mode } => set_room_mode(&settings, &room, mode).await,
		RuleChange::Kind { is_direct, notifies } => set_kind(&settings, is_direct, notifies).await,
		RuleChange::Occasion { occasion, notifies } => {
			settings.set_push_rule_enabled(RuleKind::Override, occasion.rule(), notifies).await
		}
		RuleChange::Keyword { word, is_added: true } => settings.add_keyword(word).await,
		RuleChange::Keyword { word, is_added: false } => settings.remove_keyword(&word).await,
	};
	if let Err(error) = result {
		events.notice(events.explain(gettext("The notifications could not be changed."), error));
	}
	events.send(describe_rules(&client, &settings).await);
}

/// Whether the rules that this event matched single the user out, by a mention or a keyword
pub fn is_highlight(actions: &[matrix_sdk::ruma::push::Action]) -> bool {
	actions.iter().any(matrix_sdk::ruma::push::Action::is_highlight)
}
