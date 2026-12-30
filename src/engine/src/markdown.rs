//! The markdown of a chat. People type signs for their own sake, such as in >:( or ¯\_(ツ)_/¯, so only two in a row are the
//! sign of a style, a quote has a space after its >, and any other sign among the words shows as it is. As in Discord, a
//! style can be on a part of a word.

use std::ops::Range;

use pulldown_cmark::{CodeBlockKind, CowStr, Event, Options, Parser, Tag, TagEnd, html::push_html};

use crate::{
	addresses::find_addresses,
	emphasis::Style,
	formatting::split_mark,
	quotes::QuoteReader,
	spoilers::write_spans,
};

/// Each sign that shows as it is, and what the parser gets in its place. Unicode keeps these for use inside a program
fn list_stand_ins() -> std::slice::Iter<'static, (char, char)> {
	const STAND_INS: [(char, char); 8] = [('*', '\u{FDD0}'), ('_', '\u{FDD1}'), ('~', '\u{FDD2}'), ('\\', '\u{FDD3}'),
		('>', '\u{FDD4}'), (':', '\u{FDD5}'), ('!', '\u{FDD6}'), (Source::GAP, '\u{FDD7}')];
	STAND_INS.iter()
}

/// The escapes that markdown makes in HTML text, which leave quotes as they are
pub fn escape(text: &str) -> String {
	text.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;")
}

/// Whether something else than a space stands there
pub fn is_letter(letter: Option<char>) -> bool {
	letter.is_some_and(|letter| !letter.is_whitespace())
}

fn hide(letter: char) -> char {
	list_stand_ins().find(|(sign, _)| *sign == letter).map_or(letter, |(_, stand_in)| *stand_in)
}

fn is_stand_in(letter: char) -> bool {
	list_stand_ins().any(|(_, stand_in)| *stand_in == letter)
}

/// The words with the signs that were typed
fn show(words: CowStr) -> CowStr<'static> {
	let show_letter = |letter| list_stand_ins().find(|(_, stand_in)| *stand_in == letter).map_or(letter, |(sign, _)| *sign);

	words.chars().filter(|&letter| letter != Source::GAP).map(show_letter).collect::<String>().into()
}

fn show_tag(tag: Tag) -> Tag<'static> {
	match tag {
		Tag::Link { link_type, dest_url, title, id } => {
			Tag::Link { link_type, dest_url: show(dest_url), title: show(title), id: show(id) }
		}
		Tag::CodeBlock(CodeBlockKind::Fenced(language)) => Tag::CodeBlock(CodeBlockKind::Fenced(show(language))),
		tag => tag.into_static(),
	}
}

/// A text as the parser gets it
#[derive(Default)]
struct Source {
	text: String,
	/// Where each byte stands in the text that was typed, and its end
	places: Vec<usize>,
}

impl Source {
	/// Goes between a sign of a style and what stands right beside it. The parser reads a sign next to punctuation as one that
	/// can start and end a style, also inside a word
	const GAP: char = '\u{2E3B}';

	/// The spaces at the start are not sent
	fn read(typed: &str) -> Self {
		let mut source = Self::default();
		let mut quotes = QuoteReader::default();
		let mut place = typed.len() - typed.trim_start().len();

		for line in typed[place..].split_inclusive('\n') {
			let read = quotes.read(line);
			// Markdown lets a quote run on until a blank line
			if read.ends_quote {
				(0..read.depth).for_each(|_| source.push_all(QuoteReader::SIGN, place));
				source.push('\n', place);
			}
			let start = place + line.len() - read.words.len();
			line[..line.len() - read.words.len()].match_indices('>')
				.for_each(|(index, _)| source.push_all(QuoteReader::SIGN, place + index));
			let (mark, words) = split_mark(read.words);
			source.push_all(mark, start);
			source.push_words(words, start + mark.len());
			place += line.len();
		}
		source.places.push(typed.len());
		source
	}

	fn push(&mut self, letter: char, place: usize) {
		self.text.push(letter);
		self.places.extend(std::iter::repeat_n(place, letter.len_utf8()));
	}

	fn push_all(&mut self, words: &str, place: usize) {
		words.char_indices().for_each(|(index, letter)| self.push(letter, place + index));
	}

	/// Words after the mark of their line
	fn push_words(&mut self, words: &str, place: usize) {
		let mut row = 0..0;
		// A sign in the address of a web page is a part of it, unless it is at the end
		let mut links = find_addresses(words).into_iter().filter(|address| !address.is_mail)
			.map(|address| address.place.start..words[..address.place.end].trim_end_matches(['*', '_', '~']).len())
			.peekable();

		for (index, letter) in words.char_indices() {
			let after = &words[index + letter.len_utf8()..];
			if index == row.end {
				row = index..words.len() - after.trim_start_matches(letter).len();
			}
			while links.next_if(|link| link.end <= index).is_some() {}
			let is_in_link = links.peek().is_some_and(|link| link.start < row.start);
			let is_sign = matches!(letter, '*' | '_' | '~') && row.len() == Style::SIGN_LENGTH && !is_in_link;
			if is_sign && index == row.start && is_letter(words[..index].chars().next_back()) {
				self.push(Source::GAP, place + index);
			}
			let shows_as_it_is = match letter {
				'*' | '_' | '~' => !is_sign,
				// A bar in a cell needs its backslash
				'\\' => !after.starts_with('|'),
				'>' => index == 0 && !words.starts_with(QuoteReader::SIGN),
				// Without it the parser reads [Bob]: hello as the address of a link, and shows nothing
				':' => words[..index].ends_with(']'),
				// A message shows no pictures from the web, so this is the end of a sentence before a link
				'!' => after.starts_with('['),
				Source::GAP => true,
				_ => false,
			};
			let letter = match letter {
				letter if shows_as_it_is => hide(letter),
				letter if is_stand_in(letter) => char::REPLACEMENT_CHARACTER,
				letter => letter,
			};
			self.push(letter, place + index);
			if is_sign && index + letter.len_utf8() == row.end && is_letter(after.chars().next()) {
				self.push(Source::GAP, place + row.end);
			}
		}
	}
}

/// The parts of a text, with their places in it
pub fn read(text: &str) -> Vec<(Event<'static>, Range<usize>)> {
	let source = Source::read(text);
	let options = Options::ENABLE_TABLES.union(Options::ENABLE_STRIKETHROUGH);
	let mut is_in_cell = false;

	Parser::new_ext(&source.text, options).into_offset_iter().filter_map(|(event, range)| {
		let is_italic = source.text[range.start..].starts_with('_');
		let mut place = source.places[range.start]..source.places[range.end];
		let event = match event {
			Event::Start(Tag::Strong) if is_italic => Event::Start(Tag::Emphasis),
			Event::End(TagEnd::Strong) if is_italic => Event::End(TagEnd::Emphasis),
			// The parser leaves out the backslash of a bar everywhere
			Event::Text(words) if !is_in_cell && source.text[..range.start].ends_with('\\') => {
				place.start -= 1;
				Event::Text(show(format!("\\{words}").into()))
			}
			Event::Text(words) => Event::Text(show(words)),
			Event::Code(words) => Event::Code(show(words)),
			Event::Html(words) => Event::Html(show(words)),
			Event::InlineHtml(words) => Event::InlineHtml(show(words)),
			Event::Start(tag) => {
				is_in_cell |= tag == Tag::TableCell;
				Event::Start(show_tag(tag))
			}
			Event::End(tag) => {
				is_in_cell &= tag != TagEnd::TableCell;
				Event::End(tag)
			}
			event => event.into_static(),
		};
		// Nothing but a gap
		if event == Event::Text("".into()) {
			return None;
		}
		Some((event, place))
	}).collect()
}

/// The HTML of a message, or None when it shows the same without
pub fn write_html(text: &str) -> Option<String> {
	let mut events: Vec<Event> = read(&write_spans(text)).into_iter()
		.map(|(event, _)| if event == Event::SoftBreak { Event::HardBreak } else { event })
		.collect();
	let paragraph_end = events.iter().position(|event| *event == Event::End(TagEnd::Paragraph));

	// The Matrix spec wants no paragraph around a single one
	if events.first() == Some(&Event::Start(Tag::Paragraph)) && paragraph_end == Some(events.len() - 1) {
		events.pop();
		events.remove(0);
		let words: Option<Vec<&str>> = events.iter().map(|event| match event {
			Event::Text(words) => Some(words.as_ref()),
			Event::HardBreak => Some("\n"),
			_ => None,
		}).collect();
		if words.is_some_and(|words| words.concat().split_whitespace().eq(text.split_whitespace())) {
			return None;
		}
	}
	let mut html = String::new();
	push_html(&mut html, events.into_iter());
	Some(html).filter(|html| !html.is_empty())
}
