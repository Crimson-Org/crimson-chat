//! Polls in messages: their question, answers and votes for the app to show, and what the user does with them

use std::sync::Arc;

use matrix_sdk::{Room, ruma::{
	EventId, UserId,
	events::{
		AnyMessageLikeEventContent,
		relation::Thread,
		room::message::RelationWithoutReplacement,
		poll::{
			start::PollKind,
			unstable_end::UnstablePollEndEventContent,
			unstable_response::UnstablePollResponseEventContent,
			unstable_start::{
				NewUnstablePollStartEventContent, UnstablePollAnswer, UnstablePollAnswers, UnstablePollStartContentBlock,
			},
		},
	},
}};
use matrix_sdk_ui::{Timeline, timeline::{PollResult, PollState}};
use serde::Deserialize;
use serde_json::{Value, json};

use crate::{events::EventSink, sending::find_block, texts::{gettext, gettext_f, ngettext_f}};

/// A poll to send, as the user wrote it
#[derive(Debug, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub struct NewPoll {
	pub room: String,
	/// The first message of the thread it goes to, or empty
	thread: String,
	question: String,
	answers: Vec<String>,
	allows_several: bool,
	/// The votes stay hidden until the poll ends
	hides_votes: bool,
}

fn has_voted(poll: &PollResult, user: &UserId, answer: &str) -> bool {
	poll.votes.get(answer).is_some_and(|voters| voters.iter().any(|voter| voter == user))
}

/// The poll as one line, such as in the chat list
pub fn name(question: &str) -> String {
	gettext_f("Poll: {question}", &[("question", question)])
}

/// How many voted and whether the poll goes on, in one line
fn describe_state(voters: usize, hides_votes: bool, has_ended: bool) -> String {
	match (voters, has_ended, hides_votes) {
		(0, true, _) => gettext("Ended without votes"),
		(0, false, true) => gettext("No votes yet, results show at the end"),
		(0, false, false) => gettext("No votes yet"),
		(_, true, _) => ngettext_f("Ended, {count} person voted", "Ended, {count} people voted", voters, &[]),
		(_, false, true) => ngettext_f("{count} person voted, results show at the end",
			"{count} people voted, results show at the end", voters, &[]),
		(_, false, false) => ngettext_f("{count} person voted", "{count} people voted", voters, &[]),
	}
}

/// The poll as fields of its message, and the line that stands under its answers
pub fn describe_poll(poll: &PollState, own_user: &UserId) -> (Value, String) {
	let poll = poll.results();
	let has_ended = poll.end_time.is_some();
	let hides_votes = poll.kind != PollKind::Disclosed && !has_ended;
	let count = |answer: &str| poll.votes.get(answer).map_or(0, Vec::len);
	let mut voters: Vec<_> = poll.votes.values().flatten().collect();
	voters.sort();
	voters.dedup();
	let most = poll.answers.iter().map(|answer| count(&answer.id)).max().unwrap_or(0);
	let answers: Vec<Value> = poll
		.answers
		.iter()
		.map(|answer| {
			let votes = count(&answer.id);
			json!({
				"id": answer.id,
				"text": answer.text,
				"votes": if hides_votes { 0 } else { votes },
				"is-chosen": has_voted(&poll, own_user, &answer.id),
				"is-winner": has_ended && votes == most && most > 0,
			})
		})
		.collect();
	let state = describe_state(voters.len(), hides_votes, has_ended);

	(json!({
		"question": poll.question,
		"answers": answers,
		"voters": voters.len(),
		"takes-several": poll.max_selections > 1,
		"hides-votes": hides_votes,
		"has-ended": has_ended,
	}), state)
}

/// The poll as a new one, without its votes
pub fn copy_poll(poll: &PollState) -> AnyMessageLikeEventContent {
	let results = poll.results();
	let mut copy = NewUnstablePollStartEventContent::from(poll.clone());
	copy.poll_start.kind = results.kind;
	copy.poll_start.max_selections = u32::try_from(results.max_selections).unwrap_or(1).into();

	AnyMessageLikeEventContent::UnstablePollStart(copy.into())
}

async fn send(timeline: &Timeline, content: AnyMessageLikeEventContent, failure: String, events: &EventSink) {
	if let Err(error) = timeline.send(content).await {
		events.notice_failure(failure, error);
	}
}

pub async fn create(room: Room, poll: NewPoll, events: EventSink) {
	let answers: Vec<_> = poll
		.answers
		.iter()
		.enumerate()
		.map(|(index, answer)| UnstablePollAnswer::new(index.to_string(), answer))
		.collect();
	let most = u32::try_from(answers.len()).unwrap_or(1);
	let answers = match UnstablePollAnswers::try_from(answers) {
		Ok(answers) => answers,
		Err(error) => {
			return events.notice_failure(gettext("A poll needs 1 to 20 answers."), error);
		}
	};
	// Apps that know no polls show this text
	let text = format!("{}\n{}", poll.question, poll.answers.join("\n"));
	let mut start = UnstablePollStartContentBlock::new(poll.question, answers);
	start.kind = if poll.hides_votes { PollKind::Undisclosed } else { PollKind::Disclosed };
	if poll.allows_several {
		start.max_selections = most.into();
	}
	let mut content = NewUnstablePollStartEventContent::plain_text(text, start);
	content.relates_to = EventId::parse(&poll.thread).ok()
		.map(|thread| RelationWithoutReplacement::Thread(Thread::plain(thread.clone(), thread)));
	let content = AnyMessageLikeEventContent::UnstablePollStart(content.into());
	if let Some(block) = find_block(&room, &events).await {
		return events.notice(block);
	}
	if let Err(error) = room.send_queue().send(content).await {
		events.notice_failure(gettext("The poll could not be sent."), error);
	}
}

/// Votes for the answer, or takes that vote back. A poll that takes one answer moves the vote
pub async fn vote(timeline: Arc<Timeline>, event_id: String, answer: String, events: EventSink) {
	let Ok(id) = EventId::parse(&event_id) else { return };
	let item = timeline.item_by_event_id(&id).await;
	let Some(poll) = item.as_ref().and_then(|item| item.content().as_poll()).map(PollState::results) else {
		return events.log("the poll to vote in is no longer loaded");
	};
	let own = timeline.room().own_user_id();
	let mut chosen: Vec<String> =
		poll.answers.iter().map(|other| &other.id).filter(|other| has_voted(&poll, own, other)).cloned().collect();
	if chosen.contains(&answer) {
		chosen.retain(|other| *other != answer);
	} else {
		if poll.max_selections <= 1 {
			chosen.clear();
		}
		chosen.push(answer);
	}
	let content = AnyMessageLikeEventContent::UnstablePollResponse(UnstablePollResponseEventContent::new(chosen, id));
	send(&timeline, content, gettext("The vote could not be sent."), &events).await;
}

pub async fn end(timeline: Arc<Timeline>, event_id: String, events: EventSink) {
	let Ok(id) = EventId::parse(&event_id) else { return };
	let content = UnstablePollEndEventContent::new("The poll has ended", id);
	let content = AnyMessageLikeEventContent::UnstablePollEnd(content);
	send(&timeline, content, gettext("The poll could not be ended."), &events).await;
}
