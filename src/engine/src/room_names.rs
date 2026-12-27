//! What each chat is called, in the language of the app where nobody gave it a name

use matrix_sdk::{Room, RoomDisplayName};

use crate::{saved, texts::{gettext, gettext_f, ngettext_f}};

/// The people of a chat without a name, whom the library lists and counts in English
fn describe_people(names: &str) -> String {
	if let Some(count) = names.strip_suffix(" people").and_then(|count| count.parse().ok()) {
		return ngettext_f("{count} person", "{count} people", count, &[]);
	}
	let listed = names.strip_suffix(" others").and_then(|listed| listed.rsplit_once(", and "));
	match listed.and_then(|(names, count)| Some((names, count.parse().ok()?))) {
		Some((names, count)) => {
			ngettext_f("{names}, and {count} other", "{names}, and {count} others", count, &[("names", names)])
		}
		None => names.to_owned(),
	}
}

pub fn describe_name(name: RoomDisplayName) -> String {
	match name {
		// Every device of the user finds that chat under its English name
		RoomDisplayName::Named(name) if name == saved::NAME => gettext(saved::NAME),
		RoomDisplayName::Named(name) | RoomDisplayName::Aliased(name) => name,
		RoomDisplayName::Calculated(names) => describe_people(&names),
		RoomDisplayName::EmptyWas(names) => gettext_f("Empty Room (was {names})", &[("names", &names)]),
		RoomDisplayName::Empty => gettext("Empty Room"),
	}
}

/// The name as far as this device knows it, or empty
pub fn name_room(room: &Room) -> String {
	room.cached_display_name().map(describe_name).unwrap_or_default()
}
