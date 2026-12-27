//! The emoji to pick from, by their Unicode groups, and those the user sent last, which the account keeps for every
//! device and app

use emojis::Group;
use futures_util::{StreamExt, pin_mut};
use glib::{ffi::GVariant, prelude::ToVariant, translate::IntoGlibPtr};
use matrix_sdk::{
	Client,
	ruma::events::{GlobalAccountDataEvent, recent_emoji::RecentEmojiEventContent},
};
use serde_json::json;
use tokio::sync::Mutex;
use unicode_segmentation::UnicodeSegmentation;

use crate::{events::EventSink, texts::pgettext};

/// An emoji, its name, the codes that apps know it by, more words that find it, and its skin tones, where a space parts
/// the codes and the words
type Described = (&'static str, String, String, String, Vec<&'static str>);

/// The name of the emoji and the words that find it, which a language has on a line each. The English name still finds it
fn name_emoji(emoji: &emojis::Emoji) -> (String, String) {
	/// Asks for a picture in place of a sign, and the languages list the emoji without it
	const PICTURE_SIGN: char = '\u{fe0f}';
	let english = emoji.name();
	let translated = pgettext("emoji", &emoji.as_str().replace(PICTURE_SIGN, ""));

	translated.split_once('\n').map_or_else(
		|| (english.to_owned(), String::new()),
		|(name, words)| (name.to_owned(), format!("{english} {words}")),
	)
}

fn describe(emoji: &'static emojis::Emoji) -> Described {
	/// Those after these mix two tones, for emoji of two people
	const PLAIN_TONES: usize = 6;
	let (name, words) = name_emoji(emoji);
	let codes: Vec<&str> = emoji.shortcodes().collect();
	let tones = emoji.skin_tones().into_iter().flatten().take(PLAIN_TONES).map(emojis::Emoji::as_str).collect();

	(emoji.as_str(), name, codes.join(" "), words, tones)
}

#[unsafe(no_mangle)]
pub extern "C" fn emoji_list() -> *mut GVariant {
	let groups: Vec<Vec<Described>> = Group::iter().map(|group| group.emojis().map(describe).collect()).collect();

	groups.to_variant().into_glib_ptr()
}

fn send_recent(events: &EventSink, content: &RecentEmojiEventContent) {
	let recent: Vec<&str> = content.recent_emoji.iter().map(|recent| recent.emoji.as_str()).collect();

	events.send(json!({"event": "recent-emoji", "emoji": recent}));
}

/// Sends the emoji that the user sent last, the newest first, in a "recent-emoji" event, and again on each change
pub async fn follow_recent(client: Client, events: EventSink) {
	let changes = client.observe_events::<GlobalAccountDataEvent<RecentEmojiEventContent>, ()>();
	let changes = changes.subscribe();
	let known = client.account().account_data::<RecentEmojiEventContent>().await.ok().flatten();

	if let Some(content) = known.and_then(|content| content.deserialize().ok()) {
		send_recent(&events, &content);
	}
	pin_mut!(changes);
	while let Some((event, ())) = changes.next().await {
		send_recent(&events, &event.content);
	}
}

/// Counts the emoji of a message or a reaction that was sent. It runs in a task of its own, since the server has the last
/// word on what was sent before, and one message is counted at a time
pub fn count_sent(client: Client, text: &str, events: EventSink) {
	static COUNTING: Mutex<()> = Mutex::const_new(());
	let sent: Vec<&str> = text.graphemes(true).filter_map(emojis::get).map(emojis::Emoji::as_str).collect();
	if sent.is_empty() {
		return;
	}
	tokio::spawn(async move {
		let _counting = COUNTING.lock().await;
		if let Err(error) = count(&client, &sent).await {
			events.log(&format!("the sent emoji could not be counted: {error}"));
		}
	});
}

async fn count(client: &Client, sent: &[&str]) -> matrix_sdk::Result<()> {
	let account = client.account();
	let mut content = match account.fetch_account_data_static::<RecentEmojiEventContent>().await? {
		Some(content) => content.deserialize()?,
		None => RecentEmojiEventContent::new(Vec::new()),
	};

	for emoji in sent {
		content.increment_emoji_total(emoji);
	}
	account.set_account_data(content).await?;
	Ok(())
}
