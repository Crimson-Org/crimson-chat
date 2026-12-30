//! Messages sent on to another chat. Matrix has no way yet to tell who wrote one, so the message itself says it in a quote,
//! which every app shows

use std::sync::Arc;

use matrix_sdk::{
	Room,
	ruma::{
		EventId, OwnedUserId, UserId,
		events::{
			AnyMessageLikeEventContent, Mentions,
			room::message::{FormattedBody, MessageType, RoomMessageEventContent, TextMessageEventContent},
		},
	},
};
use matrix_sdk_ui::timeline::{EventTimelineItem, Timeline};

use crate::{
	compose::link_person,
	events::EventSink,
	gifs::is_gif,
	length,
	markdown::escape,
	people::name_person,
	pinned::load_message,
	polls::copy_poll,
	quotes::write_quote,
	saved,
	sending::find_block,
	texts::{gettext, gettext_f, ngettext_f},
	timeline::find_words,
};

/// What a message says, without what it answered, and who wrote it
struct Copy {
	content: AnyMessageLikeEventContent,
	writer: OwnedUserId,
}

/// None for a message that nobody can send on
fn copy_message(item: &EventTimelineItem) -> Option<Copy> {
	let content = item.content();
	let copy = if let Some(message) = content.as_message() {
		RoomMessageEventContent::new(message.msgtype().clone()).into()
	} else if let Some(sticker) = content.as_sticker() {
		let mut copy = sticker.content().clone();
		copy.relates_to = None;
		copy.into()
	} else {
		copy_poll(content.as_poll()?)
	};

	Some(Copy { content: copy, writer: item.sender().to_owned() })
}

/// The same for one that the chat has not loaded, such as an old picture that its info shows
async fn copy_older(room: &Room, id: &EventId) -> matrix_sdk::Result<Option<Copy>> {
	let Some(message) = load_message(room, id).await? else { return Ok(None) };

	Ok(match message.original_content() {
		Some(AnyMessageLikeEventContent::RoomMessage(content)) => {
			Some(Copy { content: RoomMessageEventContent::new(content.msgtype).into(), writer: message.sender().to_owned() })
		}
		_ => None,
	})
}

/// Quotes the words, or the caption of a file, under the name of who wrote them. What has no place for words stays as it is
fn quote_writer(message: &mut MessageType, writer: &UserId, name: &str, is_encrypted: bool) {
	let (text, html) = find_words(message);
	if matches!(message, MessageType::Text(_)) && is_gif(text) {
		return;
	}
	let name_in = |name: &str| gettext_f("Forwarded from {name}", &[("name", name)]);
	let title = name_in(&format!("@{name}"));
	let (body, html) = write_quote(&title, &name_in(&link_person(writer, &escape(name))), text, html);
	let formatted = length::fits(&body, &html, false, is_encrypted).then(|| FormattedBody::html(html));

	// An action would tell what the user does
	if let MessageType::Emote(_) = message {
		*message = MessageType::Text(TextMessageEventContent::plain(""));
	}
	let (words, shown, file) = match message {
		MessageType::Text(text) => (&mut text.body, &mut text.formatted, None),
		MessageType::Notice(notice) => (&mut notice.body, &mut notice.formatted, None),
		MessageType::Image(image) => (&mut image.body, &mut image.formatted, Some(&mut image.filename)),
		MessageType::Video(video) => (&mut video.body, &mut video.formatted, Some(&mut video.filename)),
		MessageType::Audio(audio) => (&mut audio.body, &mut audio.formatted, Some(&mut audio.filename)),
		MessageType::File(file) => (&mut file.body, &mut file.formatted, Some(&mut file.filename)),
		_ => return,
	};
	// Without a caption, the words of a file are its name
	if let Some(name) = file {
		name.get_or_insert_with(|| words.clone());
	}
	*words = body;
	*shown = formatted;
}

/// Each message goes out in order as one of the user's own, to the room or to Saved Messages
pub async fn forward(timeline: Arc<Timeline>, event_ids: Vec<String>, room: Option<Room>, events: EventSink) {
	let source = timeline.room();
	let room = match room {
		Some(room) => Ok(room),
		None => saved::find_or_create(&source.client()).await,
	};
	let room = match room {
		Ok(room) => room,
		Err(error) => return events.notice_failure(gettext("The message could not be forwarded."), error),
	};
	if let Some(block) = find_block(&room, &events).await {
		return events.notice(block);
	}
	let mut sent = 0;
	for id in event_ids.iter().filter_map(|id| EventId::parse(id).ok()) {
		let copy = match timeline.item_by_event_id(&id).await {
			Some(item) => Ok(copy_message(&item)),
			None => copy_older(source, &id).await,
		};
		let Copy { mut content, writer } = match copy {
			Ok(Some(copy)) => copy,
			Ok(None) => {
				events.log("a message to forward cannot be read");
				continue;
			}
			Err(error) => return events.notice(events.explain(gettext("The message could not be forwarded."), error)),
		};
		if let AnyMessageLikeEventContent::RoomMessage(message) = &mut content {
			// Names in the words notify nobody again
			message.mentions = Some(Mentions::new());
			// The user's own words need no name, and those that already quote someone go on as they are
			if writer != source.own_user_id() {
				let (_, name) = name_person(source, Some(writer.clone())).await;
				quote_writer(&mut message.msgtype, &writer, &name, room.encryption_state().is_encrypted());
			}
		}
		if let Err(error) = room.send_queue().send(content).await {
			return events.notice_failure(gettext("The message could not be forwarded."), error);
		}
		sent += 1;
	}
	if sent == 0 && event_ids.len() == 1 {
		return events.notice(gettext("This message cannot be forwarded."));
	}
	events.notice_sent(room.room_id(), match (sent, event_ids.len()) {
		(1, 1) => gettext("Message forwarded"),
		(sent, asked) if sent == asked => ngettext_f("{count} message forwarded", "{count} messages forwarded", sent, &[]),
		(sent, asked) => ngettext_f("{sent} of {count} message forwarded", "{sent} of {count} messages forwarded", asked,
			&[("sent", &sent.to_string())]),
	});
}
