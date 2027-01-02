//! What the people in a chat are trusted with, which Matrix keeps as a level for each person and for each right

use matrix_sdk::{
	Room,
	room::RoomMemberRole,
	ruma::{
		Int,
		api::client::state::get_state_event_for_key::v3::Request as StateRequest,
		events::{
			MessageLikeEventType, StateEventType,
			room::power_levels::{RoomPowerLevels, RoomPowerLevelsEventContent, UserPowerLevel},
		},
		int,
	},
};
use serde::{Deserialize, Serialize};

use crate::{texts::gettext, voice::presence::membership_type};

/// What a person is in a chat, as the app names the levels
#[derive(Clone, Copy, Debug, Deserialize, PartialEq)]
#[serde(rename_all = "kebab-case")]
pub enum Role {
	Member,
	Moderator,
	Admin,
}

impl Role {
	pub fn of(level: UserPowerLevel) -> Self {
		match RoomMemberRole::suggested_role_for_power_level(level) {
			RoomMemberRole::Creator | RoomMemberRole::Administrator => Self::Admin,
			RoomMemberRole::Moderator => Self::Moderator,
			RoomMemberRole::User => Self::Member,
		}
	}

	/// The least role that has what needs this level
	fn reaching(level: Int, members: Int) -> Self {
		let reaches = |role: &Self| role.level(members) >= level;
		[Self::Member, Self::Moderator].into_iter().find(reaches).unwrap_or(Self::Admin)
	}

	/// The level of the role, which each chat chooses for its members
	pub fn level(self, members: Int) -> Int {
		match self {
			Self::Member => members,
			Self::Moderator => int!(50),
			Self::Admin => int!(100),
		}
	}

	/// What stands with the name of a person, which for most people is nothing
	pub fn label(self) -> String {
		match self {
			Self::Member => String::new(),
			Self::Moderator => gettext("Moderator"),
			Self::Admin => gettext("Admin"),
		}
	}
}

/// Something that a chat lets only some of its people do
#[derive(Clone, Copy, Debug, Deserialize, Eq, Hash, PartialEq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Right {
	Write,
	ShareLive,
	/// In the voice chat
	Talk,
	MentionEveryone,
	Pin,
	Invite,
	/// Its name, picture and description
	Describe,
	Delete,
	Remove,
	Ban,
	/// Which chats a space holds
	Arrange,
}

impl Right {
	/// Those that mean something in the chat
	pub fn list(is_space: bool) -> &'static [Self] {
		if is_space {
			&[Self::Arrange, Self::Invite, Self::Describe, Self::Remove, Self::Ban]
		} else {
			&[Self::Write, Self::ShareLive, Self::Talk, Self::MentionEveryone, Self::Pin, Self::Invite, Self::Describe,
				Self::Delete, Self::Remove, Self::Ban]
		}
	}

	pub fn holder(self, levels: &RoomPowerLevels) -> Role {
		let level = match self {
			Self::Write => levels.for_message(MessageLikeEventType::RoomMessage),
			Self::ShareLive => levels.for_state(StateEventType::BeaconInfo),
			Self::Talk => levels.for_state(membership_type()),
			Self::MentionEveryone => levels.notifications.room,
			Self::Pin => levels.for_state(StateEventType::RoomPinnedEvents),
			Self::Invite => levels.invite,
			Self::Describe => levels.for_state(StateEventType::RoomName),
			Self::Delete => levels.redact,
			Self::Remove => levels.kick,
			Self::Ban => levels.ban,
			Self::Arrange => levels.for_state(StateEventType::SpaceChild),
		};
		Role::reaching(level, levels.users_default)
	}

	pub fn give(self, levels: &mut RoomPowerLevelsEventContent, role: Role) {
		let level = role.level(levels.users_default);
		match self {
			Self::Write => {
				levels.events_default = level;
				// Those with a level of their own would not follow
				levels.events.remove(&MessageLikeEventType::RoomMessage.into());
				levels.events.remove(&MessageLikeEventType::RoomEncrypted.into());
			}
			Self::ShareLive => {
				levels.events.insert(StateEventType::BeaconInfo.into(), level);
				levels.events.insert(MessageLikeEventType::Beacon.into(), level);
			}
			Self::Talk => drop(levels.events.insert(membership_type().into(), level)),
			Self::MentionEveryone => levels.notifications.room = level,
			Self::Pin => drop(levels.events.insert(StateEventType::RoomPinnedEvents.into(), level)),
			Self::Invite => levels.invite = level,
			Self::Describe => {
				for part in [StateEventType::RoomName, StateEventType::RoomAvatar, StateEventType::RoomTopic] {
					levels.events.insert(part.into(), level);
				}
			}
			Self::Delete => levels.redact = level,
			Self::Remove => levels.kick = level,
			Self::Ban => levels.ban = level,
			Self::Arrange => drop(levels.events.insert(StateEventType::SpaceChild.into(), level)),
		}
	}
}

/// Changes the levels as the server has them. Those known here may lack the change before this one, and sending them
/// would take it back
pub async fn change(room: &Room, change: impl FnOnce(&mut RoomPowerLevelsEventContent) + Send) -> matrix_sdk::Result<()> {
	let request = StateRequest::new(room.room_id().to_owned(), StateEventType::RoomPowerLevels, String::new());
	let content = room.client().send(request).await?.into_content();
	let mut levels = content.deserialize_as_unchecked::<RoomPowerLevelsEventContent>()?;
	change(&mut levels);
	room.send_state_event(levels).await.map(drop)
}
