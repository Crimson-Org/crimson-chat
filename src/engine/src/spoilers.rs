//! Words that stay covered until someone uncovers them, written as `||words||`. Several Matrix apps read the same, and
//! markdown knows nothing of it

use std::ops::Range;

use pulldown_cmark::{Event, Tag, TagEnd};

use crate::{
	emphasis::Style,
	markdown::{is_letter, read},
};

/// The signs around the hidden words
pub struct Spoiler {
	pub open: Range<usize>,
	pub close: Range<usize>,
}

/// The bars in a part of the text. One in a cell has a backslash, which the parser leaves out
fn find_bars(text: &str, part: Range<usize>, is_in_cell: bool) -> impl Iterator<Item = Range<usize>> {
	text[part.clone()].match_indices('|').map(move |(index, bar)| {
		let start = part.start + index;
		start - usize::from(is_in_cell)..start + bar.len()
	})
}

/// A sign has a letter right inside it, so the ones in `a || b || c` hide nothing
fn pair(text: &str, bars: &[Range<usize>]) -> Vec<Spoiler> {
	let mut spoilers = Vec::new();
	let mut open: Option<Range<usize>> = None;

	for sign in bars.chunk_by(|bar, next| bar.end == next.start).filter(|sign| sign.len() == Style::SIGN_LENGTH) {
		let sign = sign[0].start..sign[Style::SIGN_LENGTH - 1].end;
		match open.take() {
			Some(open) if is_letter(text[..sign.start].chars().next_back()) => spoilers.push(Spoiler { open, close: sign }),
			None if is_letter(text[sign.end..].chars().next()) => open = Some(sign),
			same => open = same,
		}
	}
	spoilers
}

/// Both signs stand in the same paragraph, cell or emphasis
pub fn find_spoilers(text: &str) -> Vec<Spoiler> {
	let mut spoilers = Vec::new();
	let mut bars: Vec<Vec<Range<usize>>> = Vec::new();
	let mut is_in_cell = false;

	for (event, range) in read(text) {
		match event {
			Event::Start(tag) => {
				is_in_cell |= tag == Tag::TableCell;
				bars.push(Vec::new());
			}
			Event::Text(_) => bars.last_mut().into_iter().for_each(|bars| bars.extend(find_bars(text, range.clone(), is_in_cell))),
			Event::End(TagEnd::CodeBlock) => drop(bars.pop()),
			Event::End(tag) => {
				is_in_cell &= tag != TagEnd::TableCell;
				spoilers.extend(pair(text, &bars.pop().unwrap_or_default()));
			}
			_ => {}
		}
	}
	// What is hidden already needs no spoiler of its own
	let mut end = 0;
	spoilers.sort_by_key(|spoiler| spoiler.open.start);
	spoilers.retain(|spoiler| {
		let is_outside = spoiler.open.start >= end;
		end = end.max(spoiler.close.end);
		is_outside
	});
	spoilers
}

fn replace(text: &str, write: impl Fn(&str) -> String) -> String {
	let mut replaced = String::with_capacity(text.len());
	let mut end = 0;

	for Spoiler { open, close } in find_spoilers(text) {
		replaced.push_str(&text[end..open.start]);
		replaced.push_str(&write(&text[open.end..close.start]));
		end = close.end;
	}
	replaced + &text[end..]
}

/// The text with what the HTML of a message has for a spoiler, which markdown passes on as it is
pub fn write_spans(text: &str) -> String {
	replace(text, |words| format!("<span data-mx-spoiler>{words}</span>"))
}

/// The text for apps that show no HTML, without the hidden words:
/// <https://spec.matrix.org/latest/client-server-api/#spoiler-messages>
pub fn cover(text: &str) -> String {
	replace(text, |_| "[Spoiler]".to_owned())
}
