//! What the user writes, as the message that goes out: markdown becomes HTML, each @name of someone in the chat
//! becomes a mention that notifies them, each :code: of a custom emoji becomes its picture, and /me tells what the user
//! does.

use matrix_sdk::{
	Room, RoomMemberships,
	ruma::{
		OwnedUserId,
		events::{
			Mentions,
			room::message::{
				EmoteMessageEventContent, MessageType, RoomMessageEventContentWithoutRelation, TextMessageEventContent,
			},
		},
	},
};

use crate::{
	emphasis::ACTION,
	events::EventSink,
	length,
	markdown::write_html,
	packs::{CustomEmoji, find_emoji},
	spoilers::cover,
};

/// The escapes that markdown makes in HTML text, which leave quotes as they are
fn escape(text: &str) -> String {
	text.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;")
}

/// What an @name can stand for: someone in the chat, or everyone in it for None
pub struct Mentionable {
	name: String,
	person: Option<OwnedUserId>,
}

impl Mentionable {
	/// The name is compared with the text of HTML, so it has the same escapes
	pub fn new(name: &str, person: Option<OwnedUserId>) -> Self {
		Self { name: escape(name), person }
	}

	/// Whether the text starts with the whole name rather than a longer word
	fn starts(&self, text: &str) -> bool {
		text.strip_prefix(self.name.as_str()).is_some_and(|rest| !rest.starts_with(|next: char| next.is_alphanumeric()))
	}

	fn write(&self, html: &mut String) {
		let name = &self.name;
		match &self.person {
			Some(person) => html.push_str(&format!("<a href=\"{}\">@{name}</a>", person.matrix_to_uri())),
			None => html.push_str(&format!("@{name}")),
		}
	}
}

/// The longest names come first, so Ann Lee is never read as Ann
pub fn sort_mentionable(people: &mut [Mentionable]) {
	people.sort_by_key(|person| std::cmp::Reverse(person.name.len()));
}

/// A custom emoji, whose text is compared with the text of HTML, so it has the same escapes
struct WrittenEmoji {
	text: String,
	html: String,
}

impl WrittenEmoji {
	fn new(emoji: &CustomEmoji) -> Self {
		let quote = |text: &str| escape(text).replace('"', "&quot;");
		let html = format!("<img data-mx-emoticon src=\"{}\" alt=\"{}\" title=\"{}\" height=\"32\">",
			quote(emoji.url.as_str()), quote(&emoji.name), quote(&emoji.code));

		Self { text: escape(&emoji.text), html }
	}
}

/// Links each mention in the HTML and draws each custom emoji, leaving code and links as they are
fn fill_in(html: &str, people: &[Mentionable], emoji: &[WrittenEmoji]) -> (String, Mentions) {
	const UNTOUCHED: [&str; 3] = ["code", "pre", "a"];
	let mut linked = String::with_capacity(html.len());
	let mut mentions = Mentions::new();
	let mut untouched = 0;
	let mut rest = html;

	while let Some(letter) = rest.chars().next() {
		let mut length = letter.len_utf8();
		if letter == '<' {
			length = rest.find('>').map_or(rest.len(), |end| end + 1);
			let tag = rest[1..length].trim_end_matches('>');
			let name = tag.trim_start_matches('/').split(' ').next().unwrap_or_default();
			if UNTOUCHED.contains(&name) {
				untouched = if tag.starts_with('/') { untouched - 1 } else { untouched + 1 };
			}
		}
		let starts_word = !linked.ends_with(char::is_alphanumeric);
		if letter == '@' && untouched == 0 && starts_word
			&& let Some(found) = people.iter().find(|person| person.starts(&rest[1..])) {
			found.write(&mut linked);
			match &found.person {
				Some(person) => drop(mentions.user_ids.insert(person.clone())),
				None => mentions.room = true,
			}
			rest = &rest[1 + found.name.len()..];
			continue;
		}
		if letter == ':' && untouched == 0 && let Some(found) = emoji.iter().find(|emoji| rest.starts_with(&emoji.text)) {
			linked.push_str(&found.html);
			rest = &rest[found.text.len()..];
			continue;
		}
		linked.push_str(&rest[..length]);
		rest = &rest[length..];
	}
	(linked, mentions)
}

async fn list_mentionable(room: &Room, events: &EventSink) -> Vec<Mentionable> {
	const EVERYONE: &str = "room";

	let members = room.members_no_sync(RoomMemberships::JOIN | RoomMemberships::INVITE).await.unwrap_or_else(|error| {
		events.log(&format!("the members to mention could not be read: {error}"));
		Vec::new()
	});
	let mut people = Vec::with_capacity(members.len() * 2 + 1);
	for member in &members {
		let id = member.user_id();
		people.push(Mentionable::new(member.name(), Some(id.to_owned())));
		people.push(Mentionable::new(id.as_str().trim_start_matches('@'), Some(id.to_owned())));
	}
	people.push(Mentionable::new(EVERYONE, None));
	sort_mentionable(&mut people);
	people
}

/// Text as it goes out, and whom it notifies
#[derive(Clone)]
pub struct Words {
	pub content: TextMessageEventContent,
	pub mentions: Mentions,
}

/// The body and the HTML of what the user wrote, which has None without any markdown. The body is what they wrote, for apps
/// that show no HTML and for a later edit, but never tells what a spoiler hides
pub fn write_forms(text: &str) -> (String, Option<String>) {
	(cover(text), write_html(text))
}

/// The HTML of what the user wrote, also without any markdown
pub fn write_whole_html(text: &str) -> String {
	write_html(text).unwrap_or_else(|| escape(text).replace('\n', "<br>"))
}

/// Names become links and custom emoji pictures only when the message has room for them, so one that fits always goes out
pub async fn compose_words(room: &Room, text: &str, is_edit: bool, events: &EventSink) -> Words {
	let (body, mut html) = write_forms(text);
	let mut mentions = Mentions::new();

	let people = if text.contains('@') { list_mentionable(room, events).await } else { Vec::new() };
	let emoji = if text.contains(':') { find_emoji(room).await } else { Vec::new() };
	if !people.is_empty() || !emoji.is_empty() {
		let written = write_whole_html(text);
		let emoji: Vec<WrittenEmoji> = emoji.iter().map(WrittenEmoji::new).collect();
		let (filled, found) = fill_in(&written, &people, &emoji);
		if filled != written && length::fits(&body, &filled, is_edit, room.encryption_state().is_encrypted()) {
			html = Some(filled);
		}
		mentions = found;
	}
	let content = match html {
		Some(html) => TextMessageEventContent::html(body, html),
		None => TextMessageEventContent::plain(body),
	};
	Words { content, mentions }
}

pub async fn compose(room: &Room, text: &str, is_edit: bool, events: &EventSink) -> RoomMessageEventContentWithoutRelation {
	let action = text.strip_prefix(ACTION).map(str::trim);
	let Words { content, mentions } = compose_words(room, action.unwrap_or(text), is_edit, events).await;
	let msgtype = match action {
		Some(_) => {
			let mut emote = EmoteMessageEventContent::plain(content.body);
			emote.formatted = content.formatted;
			MessageType::Emote(emote)
		}
		None => MessageType::Text(content),
	};

	RoomMessageEventContentWithoutRelation::new(msgtype).add_mentions(mentions)
}
