//! Marks the words of an edited message that the version before it did not have

use std::time::{Duration, Instant};

use serde_json::{Value, json};
use similar::{Algorithm, DiffTag, capture_diff_slices_deadline};
use unicode_segmentation::UnicodeSegmentation;

use crate::markup::PICTURE_MARK;

enum Piece<'a> {
	Tag(&'a str),
	Space(&'a str),
	/// A word, a sign or a picture
	Word(&'a str),
}

fn split(markup: &str) -> Vec<Piece<'_>> {
	let mut pieces = Vec::new();
	let mut rest = markup;

	while let Some(first) = rest.chars().next() {
		let end = match first {
			'<' => rest.find('>').map(|end| end + 1),
			'&' => rest.find(';').map(|end| end + 1),
			_ => rest.find(['<', '&']),
		};
		let (piece, after) = rest.split_at(end.unwrap_or(rest.len()));
		match first {
			'<' => pieces.push(Piece::Tag(piece)),
			'&' => pieces.push(Piece::Word(piece)),
			_ => pieces.extend(piece.split_word_bounds().map(|part| {
				if part.trim().is_empty() { Piece::Space(part) } else { Piece::Word(part) }
			})),
		}
		rest = after;
	}
	pieces
}

/// The words of all blocks, with the address of each picture in its place
fn read_words(blocks: &[Value]) -> Vec<&str> {
	let mut words = Vec::new();

	for block in blocks {
		let mut pictures = block["pictures"].as_array().into_iter().flatten().filter_map(Value::as_str);
		for piece in split(block["markup"].as_str().unwrap_or_default()) {
			if let Piece::Word(word) = piece {
				words.push(if word.starts_with(PICTURE_MARK) { pictures.next().unwrap_or(word) } else { word });
			}
		}
	}
	words
}

fn find_new(words: &[&str], older: &[&str]) -> Vec<bool> {
	// Two long texts with nothing in common take seconds to compare exactly, and a rough answer does for them
	const LONGEST: Duration = Duration::from_millis(50);
	let mut is_new = vec![false; words.len()];

	for change in capture_diff_slices_deadline(Algorithm::Myers, older, words, Some(Instant::now() + LONGEST)) {
		if change.tag() != DiffTag::Equal {
			is_new[change.new_range()].fill(true);
		}
	}
	is_new
}

/// A mark ends before each tag, so it never crosses one
fn mark_words(markup: &str, is_new: &mut impl Iterator<Item = bool>) -> String {
	let (mut marked, mut space, mut is_open) = (String::new(), String::new(), false);

	for piece in split(markup) {
		let (text, is_new) = match piece {
			Piece::Space(text) => {
				space.push_str(text);
				continue;
			}
			Piece::Tag(text) => (text, false),
			Piece::Word(text) => (text, is_new.next().unwrap_or(false)),
		};
		if is_open && !is_new {
			marked.push_str("</span>");
		}
		marked.push_str(&std::mem::take(&mut space));
		if is_new && !is_open {
			marked.push_str("<span background=\"#33d17a4d\">");
		}
		marked.push_str(text);
		is_open = is_new;
	}
	if is_open {
		marked.push_str("</span>");
	}
	marked.push_str(&space);
	marked
}

/// Marks what is new in the version since the older one, both as it shows and with its spoilers revealed
pub fn mark_changes(version: &mut Value, older: &Value) {
	let read = |version: &Value, field: &str| version[field].as_array().cloned().unwrap_or_default();
	let shown = read(older, "blocks");
	let revealed = Some(read(older, "revealed-blocks")).filter(|blocks| !blocks.is_empty());

	for (field, older) in [("revealed-blocks", revealed.as_ref().unwrap_or(&shown)), ("blocks", &shown)] {
		let mut blocks = read(version, field);
		let mut is_new = find_new(&read_words(&blocks), &read_words(older)).into_iter();
		for block in &mut blocks {
			block["markup"] = json!(mark_words(block["markup"].as_str().unwrap_or_default(), &mut is_new));
		}
		version[field] = json!(blocks);
	}
}
