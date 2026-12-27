//! Bold, italic, strikethrough and spoilers in the markdown that the user writes. Each letter knows which of them it has,
//! by the parser that a sent message goes through, and the signs are placed anew from that

use std::{cmp::Reverse, ops::Range};

use pulldown_cmark::{Event, Tag, TagEnd};

use crate::{
	formatting::write_plain,
	markdown::read,
	spoilers::{Spoiler, find_spoilers},
};

/// What starts a message that tells what the user does, which has to stay first
pub const ACTION: &str = "/me ";

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Style {
	Italic,
	Bold,
	Strikethrough,
	Spoiler,
}

impl Style {
	/// Those on the same words stand in each other in this order, the first one inside
	pub const ALL: [Self; 4] = [Self::Italic, Self::Bold, Self::Strikethrough, Self::Spoiler];
	pub const SIGN_LENGTH: usize = 2;

	pub fn sign(self) -> &'static str {
		match self {
			Self::Italic => "__",
			Self::Bold => "**",
			Self::Strikethrough => "~~",
			Self::Spoiler => "||",
		}
	}

	/// What stands at both ends of its words until the signs are placed. Unicode keeps these for use inside a program
	pub fn edges(self) -> [&'static str; 2] {
		match self {
			Self::Italic => ["\u{FDE0}", "\u{FDE1}"],
			Self::Bold => ["\u{FDE2}", "\u{FDE3}"],
			Self::Strikethrough => ["\u{FDE4}", "\u{FDE5}"],
			Self::Spoiler => ["\u{FDE6}", "\u{FDE7}"],
		}
	}
}

pub fn is_edge(letter: char) -> bool {
	Style::ALL.iter().any(|style| style.edges().iter().any(|edge| edge.starts_with(letter)))
}

/// Whether it has each of Style::ALL
type Styles = [bool; Style::ALL.len()];

fn is_sign_letter(letter: char) -> bool {
	Style::ALL.into_iter().any(|style| style.sign().contains(letter))
}

/// The style that this many of the letter in a row start or end
fn find_style(letter: char, count: usize) -> Option<Style> {
	Style::ALL.into_iter().find(|style| count == Style::SIGN_LENGTH && style.sign().contains(letter))
}

/// What to write in the text. Every place counts letters
pub struct Change {
	pub place: usize,
	/// How many letters the words take the place of
	pub removed: usize,
	pub words: String,
	/// What is selected afterwards, or where the cursor is
	pub selection: Range<usize>,
}

impl Change {
	/// Leaves out what both texts begin and end with
	pub fn between(old: &str, new: &str, selection: Range<usize>) -> Self {
		let (old, new): (Vec<char>, Vec<char>) = (old.chars().collect(), new.chars().collect());
		let place = old.iter().zip(&new).take_while(|(old, new)| old == new).count();
		let after = old[place..].iter().rev().zip(new[place..].iter().rev()).take_while(|(old, new)| old == new).count();

		Self { place, removed: old.len() - after - place, words: new[place..new.len() - after].iter().collect(), selection }
	}
}

struct Letter {
	letter: char,
	/// Its place in the text
	place: usize,
	styles: Styles,
	/// Part of a list mark, a line end or a block of code, which a sign would break
	is_fixed: bool,
	/// The code, link or written-out letter such as &#35; it is part of, which signs only go around
	whole: Option<usize>,
	is_in_cell: bool,
	/// A bar in a cell, which needs a backslash in front of it
	is_escaped: bool,
	/// Written out as &#42; or the like, so it is no part of a sign
	is_written_out: bool,
}

impl Letter {
	fn is_word(&self) -> bool {
		!self.is_fixed && !self.letter.is_whitespace()
	}

	/// What the user sees of it
	fn describe(&self) -> (char, bool, Option<Styles>) {
		(self.letter, self.is_fixed, Some(self.styles).filter(|_| self.is_word()))
	}
}

/// The signs on both sides of the cursor that the key wrote for what the user types between them
#[derive(Default)]
struct OpenSigns {
	/// Where each of Style::ALL starts
	starts: [Option<usize>; Style::ALL.len()],
	signs: Vec<usize>,
}

impl OpenSigns {
	/// Reads them without the parser, which sees no emphasis in `**|**` or `**word |**`. Returns nothing when the signs
	/// after the cursor belong to no signs before it. The user may start with a space right after the key, but signs that
	/// they typed themselves mean nothing before a space
	fn find(written: &str, cursor: usize, is_typed: bool) -> Option<Self> {
		let text: &[char] = &written.chars().collect::<Vec<_>>();
		let count_same = |place: usize, end: usize| text[place..end].iter().take_while(|&&letter| letter == text[place]).count();
		let mut end = cursor;
		let mut after: Vec<Style> = Vec::new();
		while let Some(&letter) = text.get(end) {
			let Some(style) = find_style(letter, count_same(end, text.len())).filter(|style| !after.contains(style)) else { break };
			after.push(style);
			end += Style::SIGN_LENGTH;
		}
		let mut starts = [None; Style::ALL.len()];
		let mut place = 0;

		while place < cursor {
			let count = count_same(place, cursor);
			if let Some(style) = find_style(text[place], count) {
				let start = &mut starts[style as usize];
				let can_start = !is_typed || !text[place + count].is_whitespace();
				*start = if start.is_none() && can_start { Some(place) } else { None };
			}
			place += count;
		}
		let mut open = Self { starts: [None; Style::ALL.len()], signs: (cursor..end).collect() };
		for style in after {
			let start = starts[style as usize]?;
			open.signs.extend(start..start + Style::SIGN_LENGTH);
			open.starts[style as usize] = Some(start);
		}
		// When only one of two signs has a meaning already, that one belongs to another
		let page = Page::read(written);
		let is_plain = |place: usize| page.letters.get(page.count_before(place)).is_some_and(|letter| letter.place == place);
		let (after, before) = open.signs.split_at(open.signs.len() / 2);
		let is_open = after.iter().zip(before).all(|(&after, &before)| is_plain(after) == is_plain(before));
		is_open.then_some(open)
	}
}

/// The letters of a text without the signs of their styles
struct Page {
	letters: Vec<Letter>,
	/// The letter that stands in for the cursor, and so for what the user types next
	cursor: Option<usize>,
}

impl Page {
	fn read(text: &str) -> Self {
		Self::parse(text.chars().enumerate().collect(), &[], None)
	}

	fn read_at_cursor(text: &str, cursor: usize, open: &OpenSigns) -> Self {
		/// Means nothing to markdown
		const STAND_IN: char = ',';
		let mut written: Vec<(usize, char)> = text.chars().enumerate().collect();

		// Without these, the signs on both sides of them would become one
		open.signs.iter().for_each(|&place| written[place].1 = STAND_IN);
		written.insert(cursor, (cursor, STAND_IN));
		let open_signs: Vec<usize> = open.signs.iter().map(|&place| place + usize::from(place >= cursor)).collect();
		let mut page = Self::parse(written, &open_signs, Some(cursor));
		if let Some(cursor) = page.cursor {
			for (style, start) in Style::ALL.into_iter().zip(open.starts) {
				let start = start.map_or(cursor + 1, |start| page.count_before(start));
				page.set_style(start..cursor + 1, style, true);
			}
		}
		page
	}

	/// Takes each letter with its place in the text, and which of them are signs besides those that the parser finds
	fn parse(written: Vec<(usize, char)>, open_signs: &[usize], cursor: Option<usize>) -> Self {
		let source: String = written.iter().map(|(_, letter)| letter).collect();
		let mut places: Vec<usize> = Vec::with_capacity(source.len() + 1);
		for (index, (_, letter)) in written.iter().enumerate() {
			places.extend(std::iter::repeat_n(index, letter.len_utf8()));
		}
		places.push(written.len());

		let mut letters: Vec<Letter> = written.into_iter()
			.map(|(place, letter)| Letter {
				letter,
				place,
				styles: Styles::default(),
				is_fixed: true,
				whole: None,
				is_in_cell: false,
				is_escaped: false,
				is_written_out: false,
			})
			.collect();
		let mut is_sign = mark_letters(&mut letters, &source, &places);
		open_signs.iter().for_each(|&index| is_sign[index] = true);
		let cursor = cursor.map(|cursor| cursor - is_sign[..cursor].iter().filter(|&&is_sign| is_sign).count());
		let mut is_sign = is_sign.into_iter();
		letters.retain(|_| !is_sign.next().unwrap_or(false));
		Self { letters, cursor }
	}

	fn count_before(&self, place: usize) -> usize {
		self.letters.partition_point(|letter| letter.place < place)
	}

	/// The word around the place, up to the spaces beside it, so a name, a link and an emoji name stay whole
	fn find_word(&self, place: usize) -> Option<(usize, Range<usize>)> {
		let index = self.letters.iter().position(|letter| letter.place == place)?;
		let before = index.checked_sub(1).map(|index| &self.letters[index])?;
		let is_inside = |letter: &Letter| letter.is_word() && !is_sign_letter(letter.letter);
		if before.place + 1 != place || !is_inside(before) || !is_inside(&self.letters[index]) {
			return None;
		}
		let start = self.letters[..index].iter().rposition(|letter| !letter.is_word()).map_or(0, |space| space + 1);
		let end = self.letters[index..].iter().position(|letter| !letter.is_word())
			.map_or(self.letters.len(), |space| index + space);
		Some((index, start..end))
	}

	/// Widens the range to all of the code or links that it touches, and leaves out the spaces at its ends
	fn fit(&self, mut range: Range<usize>) -> Option<Range<usize>> {
		while self.is_inside_whole(range.start) {
			range.start -= 1;
		}
		while self.is_inside_whole(range.end) {
			range.end += 1;
		}
		self.trim(range)
	}

	fn is_inside_whole(&self, index: usize) -> bool {
		index > 0 && index < self.letters.len() && self.letters[index].whole.is_some()
			&& self.letters[index].whole == self.letters[index - 1].whole
	}

	fn has_style(&self, range: Range<usize>, style: Style) -> bool {
		self.letters[range].iter().filter(|letter| letter.is_word()).all(|letter| letter.styles[style as usize])
	}

	fn set_style(&mut self, range: Range<usize>, style: Style, has_style: bool) {
		for letter in &mut self.letters[range] {
			letter.styles[style as usize] = has_style && !letter.is_fixed;
		}
	}

	fn find_runs(&self, style: Style) -> Vec<Range<usize>> {
		let mut runs: Vec<Range<usize>> = Vec::new();

		for index in (0..self.letters.len()).filter(|&index| self.letters[index].styles[style as usize]) {
			match runs.last_mut() {
				Some(run) if run.end == index => run.end += 1,
				_ => runs.push(index..index + 1),
			}
		}
		runs
	}

	/// Leaves out the spaces at the ends, or returns None when nothing else is in it
	fn trim(&self, run: Range<usize>) -> Option<Range<usize>> {
		let start = run.start + self.letters[run.clone()].iter().position(Letter::is_word)?;
		let end = run.start + self.letters[run].iter().rposition(Letter::is_word)? + 1;

		Some(start..end)
	}

	/// A bar without a backslash would end the cell
	fn write_sign(&self, style: Style, run: &Range<usize>) -> String {
		if self.letters[run.start].is_in_cell { style.sign().replace('|', "\\|") } else { style.sign().to_owned() }
	}

	/// The signs that go before each letter, and after the last
	fn place_signs(&self) -> Vec<String> {
		let mut signs = vec![String::new(); self.letters.len() + 1];
		let mut placed: Vec<Vec<Range<usize>>> = Vec::new();

		for style in Style::ALL {
			let trimmed = self.find_runs(style).into_iter().filter_map(|run| self.trim(run));
			placed.push(trimmed.flat_map(|run| split_crossing(run, &placed)).filter_map(|run| self.trim(run)).collect());
		}
		let mut runs: Vec<(Style, Range<usize>)> = Style::ALL.into_iter().zip(placed)
			.flat_map(|(style, runs)| runs.into_iter().map(move |run| (style, run)))
			.collect();
		// What started last ends first, and what ends last starts first
		runs.sort_by_key(|(style, run)| (Reverse(run.start), *style as usize));
		runs.iter().for_each(|(style, run)| signs[run.end].push_str(&self.write_sign(*style, run)));
		runs.sort_by_key(|(style, run)| Reverse((run.end, *style as usize)));
		runs.iter().for_each(|(style, run)| signs[run.start].push_str(&self.write_sign(*style, run)));
		signs
	}

	/// Which letters to write out, since they would be read as signs. Those that touch signs of the same letter always are,
	/// as all of them in a row would mean nothing, and `writes_pairs` adds those that could be a sign themselves
	fn find_unclear(&self, signs: &[String], writes_pairs: bool) -> Vec<bool> {
		let mut unclear = Vec::with_capacity(self.letters.len());

		for row in self.letters.chunk_by(|letter, next| letter.letter == next.letter) {
			let Letter { letter, is_fixed, whole, .. } = row[0];
			let (start, end) = (unclear.len(), unclear.len() + row.len());
			let is_joined = signs[start].ends_with(letter) || signs[end].trim_start_matches('\\').starts_with(letter)
				|| signs[start + 1..end].iter().any(|signs| signs.contains(letter));
			let is_pair = is_sign_letter(letter) && !is_fixed && whole.is_none() && row.len() >= Style::SIGN_LENGTH;
			unclear.extend(row.iter().map(|letter| is_joined || writes_pairs && (is_pair || letter.is_written_out)));
		}
		unclear
	}

	fn write_letters(&self, signs: &[String], writes_pairs: bool) -> (Vec<char>, Vec<Range<usize>>) {
		let (mut written, mut places) = (Vec::new(), Vec::new());
		let unclear = self.find_unclear(signs, writes_pairs);

		for (index, letter) in self.letters.iter().enumerate() {
			written.extend(signs[index].chars());
			let start = written.len();
			if unclear[index] {
				written.extend(write_plain(letter.letter).chars());
			} else {
				written.extend(letter.is_escaped.then_some('\\').into_iter().chain([letter.letter]));
			}
			places.push(start..written.len());
		}
		written.extend(signs[self.letters.len()].chars());
		(written, places)
	}

	/// The text with its new signs, and where each letter is in it. Signs that the user typed for their own sake stay as
	/// they are, unless they would mean something beside the new ones
	fn write(&self) -> (String, Vec<Range<usize>>) {
		let signs = self.place_signs();
		let (mut written, mut places) = self.write_letters(&signs, false);
		let read = Self::read(&written.iter().collect::<String>());

		if !read.letters.iter().map(Letter::describe).eq(self.letters.iter().map(Letter::describe)) {
			(written, places) = self.write_letters(&signs, true);
		}
		if let Some(cursor) = self.cursor {
			written.remove(places[cursor].start);
		}
		(written.into_iter().collect(), places)
	}

	fn change_at_cursor(&self, text: &str) -> Option<Change> {
		let (changed, places) = self.write();
		let cursor = places[self.cursor?].start;

		Some(Change::between(text, &changed, cursor..cursor))
	}
}

/// Tells which letters have a style, are fixed or are part of a whole, and returns which are the signs of the styles
fn mark_letters(letters: &mut [Letter], source: &str, places: &[usize]) -> Vec<bool> {
	let mut is_sign = vec![false; letters.len()];
	// Where the words of the line end so far, and the last whole
	let (mut line_end, mut whole_end) = (None, 0);
	let mut is_code = false;

	for (event, range) in read(source) {
		let is_whole = match &event {
			Event::Start(Tag::Link { .. }) | Event::Code(_) | Event::InlineHtml(_) => true,
			Event::Text(words) => !is_code && words.len() < range.len(),
			_ => false,
		};
		let mut range = places[range.start]..places[range.end];
		if range.start < whole_end {
			continue;
		}
		let written_out = match &event {
			Event::Text(words) if is_whole => words.chars().next().filter(|&letter| is_sign_letter(letter)),
			_ => None,
		};
		if let Some(letter) = written_out {
			let last = range.end - 1;
			is_sign[range.start..last].fill(true);
			(letters[last].letter, letters[last].is_written_out) = (letter, true);
			range.start = last;
		}
		let words = match event {
			Event::Start(ref tag @ (Tag::Emphasis | Tag::Strong | Tag::Strikethrough)) => {
				let style = match tag {
					Tag::Emphasis => Style::Italic,
					Tag::Strong => Style::Bold,
					_ => Style::Strikethrough,
				};
				is_sign[range.start..range.start + Style::SIGN_LENGTH].fill(true);
				is_sign[range.end - Style::SIGN_LENGTH..range.end].fill(true);
				for letter in &mut letters[range.start + Style::SIGN_LENGTH..range.end - Style::SIGN_LENGTH] {
					letter.styles[style as usize] = true;
				}
				range.start..range.start + 1
			}
			Event::End(TagEnd::Emphasis | TagEnd::Strong | TagEnd::Strikethrough) => range.end - 1..range.end,
			_ if is_whole && written_out.is_none() => {
				whole_end = range.end;
				for letter in &mut letters[range.clone()] {
					letter.whole = Some(range.start);
				}
				range
			}
			Event::Text(_) if !is_code => range,
			_ => {
				if event == Event::Start(Tag::TableCell) {
					letters[range].iter_mut().for_each(|letter| letter.is_in_cell = true);
				}
				is_code = matches!(event, Event::Start(Tag::CodeBlock(_)))
					|| is_code && !matches!(event, Event::End(TagEnd::CodeBlock));
				line_end = None;
				continue;
			}
		};
		// The parser leaves out the backslash in front of a bar in a cell
		if letters[words.start].is_in_cell && words.start > 0 && letters[words.start - 1].letter == '\\' && letters[words.start].letter == '|' {
			is_sign[words.start - 1] = true;
			letters[words.start].is_escaped = true;
		}
		let start = line_end.unwrap_or(words.start);
		for letter in letters.iter_mut().take(words.end).skip(start) {
			letter.is_fixed = false;
		}
		line_end = Some(words.end.max(start));
	}
	for Spoiler { open, close } in find_spoilers(source) {
		let signs = [open, close].map(|sign| places[sign.start]..places[sign.end]);
		if letters[signs[0].start].whole.is_none() {
			letters[signs[0].end..signs[1].start].iter_mut().for_each(|letter| letter.styles[Style::Spoiler as usize] = true);
			signs.into_iter().for_each(|sign| is_sign[sign].fill(true));
		}
	}
	// The spaces at the start are not sent
	let start = source.len() - source.trim_start().len();
	if source[start..].starts_with(ACTION) {
		letters.iter_mut().take(places[start + ACTION.len()]).for_each(|letter| letter.is_fixed = true);
	}
	is_sign
}

/// Emphasis can stand in other emphasis but not reach out of it, so a run that does is split there
fn split_crossing(run: Range<usize>, others: &[Vec<Range<usize>>]) -> Vec<Range<usize>> {
	let inside = run.start + 1..run.end;
	let mut cuts = vec![run.start, run.end];
	let touching = others.iter()
		.flat_map(|others| others[others.partition_point(|other| other.end <= run.start)..].iter().take_while(|other| other.start < run.end));

	for other in touching {
		if other.start < run.start && inside.contains(&other.end) {
			cuts.push(other.end);
		} else if other.end > run.end && inside.contains(&other.start) {
			cuts.push(other.start);
		}
	}
	cuts.sort_unstable();
	cuts.dedup();
	cuts.windows(2).map(|ends| ends[0]..ends[1]).collect()
}

/// The text with signs in place of the edges of its styles
pub fn place_signs(edged: &str) -> String {
	let text = edged.replace(is_edge, "");
	let mut page = Page::read(&text);
	let mut open: Vec<(Style, usize)> = Vec::new();
	let mut place = 0;

	for letter in edged.chars() {
		let edge = Style::ALL.into_iter().find_map(|style| style.edges().iter().position(|edge| edge.starts_with(letter)).map(|side| (style, side)));
		match edge {
			None => place += 1,
			Some((style, 0)) => open.push((style, place)),
			Some(_) => if let Some((style, start)) = open.pop()
				&& let Some(range) = page.fit(page.count_before(start)..page.count_before(place)) {
				page.set_style(range, style, true);
			}
		}
	}
	page.write().0
}

/// Gives the selected words the style, or the word around the cursor, or takes it away when all of them have it.
/// Between words it does so for what the user types next. Returns None when there is nothing to change
pub fn toggle(text: &str, selection: Range<usize>, style: Style) -> Option<Change> {
	let mut page = Page::read(text);
	let word = if selection.is_empty() { page.find_word(selection.start) } else { None };

	if selection.is_empty() && word.is_none() {
		let open = OpenSigns::find(text, selection.start, false).unwrap_or_default();
		let mut page = Page::read_at_cursor(text, selection.start, &open);
		let cursor = page.cursor?;
		page.set_style(cursor..cursor + 1, style, !page.letters[cursor].styles[style as usize]);
		return page.change_at_cursor(text);
	}
	let range = match &word {
		Some((_, word)) => word.clone(),
		None => page.count_before(selection.start)..page.count_before(selection.end),
	};
	let range = page.fit(range)?;
	let is_adding = !page.has_style(range.clone(), style);
	page.set_style(range.clone(), style, is_adding);
	let (changed, places) = page.write();
	if changed == text {
		return None;
	}
	let selection = match word {
		Some((cursor, _)) => places[cursor].start..places[cursor].start,
		None => places[range.start].start..places[range.end - 1].end,
	};
	Some(Change::between(text, &changed, selection))
}

/// Ends the styles that the user types when the message goes out, which markdown cannot read with a space before the
/// last signs, or with nothing between them. The cursor is before those signs, or after them
pub fn finish(text: &str, cursor: usize) -> Option<Change> {
	let letters: Vec<char> = text.chars().collect();
	let is_sign = |place: usize| letters.get(place).is_some_and(|&letter| is_sign_letter(letter));
	let signs = letters[..cursor].iter().rev().take_while(|&&letter| is_sign_letter(letter)).count();
	let before = if is_sign(cursor) { cursor } else { cursor - signs };
	let open = OpenSigns::find(text, before, before < cursor).filter(|open| !open.signs.is_empty())?;
	let mut page = Page::read_at_cursor(text, before, &open);
	let cursor = page.cursor?;

	for style in Style::ALL.into_iter().filter(|&style| open.starts[style as usize].is_some()) {
		page.set_style(cursor..cursor + 1, style, false);
	}
	page.change_at_cursor(text)
}
