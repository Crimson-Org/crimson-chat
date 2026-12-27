//! Which pictures of others show at once, and which wait until the user asks for them

use std::collections::HashMap;

use serde::{Deserialize, Serialize};
use serde_json::{Map, Value, json};

/// The chats whose pictures show at once
#[derive(Clone, Copy, Debug, Default, Deserialize, PartialEq, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Previews {
	#[default]
	On,
	/// Only those that not everyone may join
	Private,
	Off,
}

/// What the account data of a chat or of the whole account says, where None leaves it to the one above it. A value that
/// this app does not know hides, since it may stand for something stricter
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct PictureConfig {
	pub previews: Option<Previews>,
	pub invite_avatars: Option<bool>,
}

impl PictureConfig {
	const PREVIEWS: &str = "media_previews";
	const INVITE_AVATARS: &str = "invite_avatars";
	const STRICTEST: Self = Self { previews: Some(Previews::Off), invite_avatars: Some(false) };

	pub fn read(content: &Map<String, Value>) -> Self {
		Self {
			previews: content.get(Self::PREVIEWS).map(|value| Previews::deserialize(value).unwrap_or(Previews::Off)),
			invite_avatars: content.get(Self::INVITE_AVATARS).map(|value| value == "on"),
		}
	}

	pub fn write(&self, content: &mut Map<String, Value>) {
		if let Some(previews) = self.previews {
			content.insert(Self::PREVIEWS.to_owned(), json!(previews));
		}
		if let Some(are_shown) = self.invite_avatars {
			content.insert(Self::INVITE_AVATARS.to_owned(), json!(if are_shown { "on" } else { "off" }));
		}
	}

	/// What this one says, and what the other says of the rest
	pub fn over(self, other: Self) -> Self {
		Self {
			previews: self.previews.or(other.previews),
			invite_avatars: self.invite_avatars.or(other.invite_avatars),
		}
	}

	/// What this one says that the other does not say too
	pub fn without(self, other: Self) -> Self {
		Self {
			previews: self.previews.filter(|_| self.previews != other.previews),
			invite_avatars: self.invite_avatars.filter(|_| self.invite_avatars != other.invite_avatars),
		}
	}
}

/// What the user chose for the pictures of one message
#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Serialize)]
struct Choice {
	is_shown: bool,
	/// Counts up, so the oldest choices can go
	number: u64,
}

/// The user's choices for single messages, by the IDs of these
#[derive(Clone, Debug, Default, Deserialize, PartialEq, Serialize)]
pub struct Choices(HashMap<String, Choice>);

impl Choices {
	const MOST: usize = 2000;

	pub fn choose(&mut self, event_id: String, is_shown: bool) {
		let number = self.0.values().map(|choice| choice.number + 1).max().unwrap_or(0);

		self.0.insert(event_id, Choice { is_shown, number });
		self.0.retain(|_, choice| choice.number + Self::MOST as u64 > number);
	}
}

/// Which pictures of a message wait until the user asks for them
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Waiting {
	None,
	/// What the user sent shows, while others can still react to it with any picture
	Reactions,
	All,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct PictureRules {
	/// What the server has, or None until that is known, and then everything waits
	pub kept: Option<PictureConfig>,
	/// What the user chose here and the server does not have yet
	pub wanted: PictureConfig,
	pub choices: Choices,
}

impl PictureRules {
	fn account(&self) -> PictureConfig {
		self.wanted.over(self.kept.unwrap_or(PictureConfig::STRICTEST))
	}

	pub fn previews(&self) -> Previews {
		self.account().previews.unwrap_or_default()
	}

	pub fn shows_invite_avatars(&self) -> bool {
		self.account().invite_avatars.unwrap_or(true)
	}

	/// Whether the pictures in a chat wait, unless the user chose otherwise for one of them
	pub fn hides_in(&self, chat: PictureConfig, is_private: bool) -> bool {
		match chat.previews.unwrap_or_else(|| self.previews()) {
			Previews::On => false,
			Previews::Private => !is_private,
			Previews::Off => true,
		}
	}

	pub fn find_waiting(&self, event_id: &str, is_own: bool, hides_in_chat: bool) -> Waiting {
		match self.choices.0.get(event_id) {
			Some(choice) if choice.is_shown => Waiting::None,
			Some(_) => Waiting::All,
			None if !hides_in_chat => Waiting::None,
			None if is_own => Waiting::Reactions,
			None => Waiting::All,
		}
	}

	/// Leaves the pictures of a described message out where they have to wait
	pub fn apply(&self, message: &mut Value, hides_in_chat: bool) {
		let event_id = message["event-id"].as_str().unwrap_or_default();

		hide_pictures(message, self.find_waiting(event_id, message["is-own"] == true, hides_in_chat));
	}
}

fn list(value: &mut Value) -> impl Iterator<Item = &mut Value> {
	value.as_array_mut().into_iter().flatten()
}

/// The requests of the pictures in a described message, each with whether it is of a reaction. One that the user
/// reacted with too is not among them, since they chose it
fn find_pictures(message: &mut Value) -> impl Iterator<Item = (bool, &mut Value)> {
	message
		.as_object_mut()
		.into_iter()
		.flatten()
		.flat_map(|(key, value)| -> Vec<(bool, &mut Value)> {
			match key.as_str() {
				"media-preview" => vec![(false, value)],
				"blocks" | "revealed-blocks" => list(value)
					.filter_map(|block| block.get_mut("pictures"))
					.flat_map(list)
					.map(|picture| (false, picture))
					.collect(),
				"reactions" => list(value)
					.filter(|reaction| reaction["is-own"] != true)
					.filter_map(|reaction| reaction.get_mut("picture"))
					.map(|picture| (true, picture))
					.collect(),
				_ => Vec::new(),
			}
		})
		.filter(|(_, picture)| picture.as_str().is_some_and(|request| !request.is_empty()))
}

/// Takes the requests of the pictures that wait out of a described message, so the app cannot load one, and tells about
/// it:
///
/// - "has-pictures": the message has some that the user may show or hide
/// - "is-hidden": some were taken out. A picture or video without the request of its file is one that waits
/// - "hides-pictures": the message itself waits, and so does the picture of the page it links to
pub fn hide_pictures(message: &mut Value, waiting: Waiting) {
	let hides_all = waiting == Waiting::All;
	let shows_media = message["media-preview"].as_str().is_some_and(|request| !request.is_empty());
	let (mut has_pictures, mut is_hidden) = (false, false);

	for (is_reaction, picture) in find_pictures(message) {
		has_pictures = true;
		if hides_all || (waiting == Waiting::Reactions && is_reaction) {
			is_hidden = true;
			*picture = json!("");
		}
	}
	if hides_all && shows_media {
		message["media-file"] = json!("");
	}
	message["has-pictures"] = json!(has_pictures);
	message["is-hidden"] = json!(is_hidden);
	message["hides-pictures"] = json!(hides_all);
}
