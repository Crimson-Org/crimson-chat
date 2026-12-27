//! What the buttons for formatting write in the markdown of a message, and what Enter goes on with in a list

use std::{cell::LazyCell, ops::Range};

use pulldown_cmark::{CodeBlockKind, Event, Tag, TagEnd};

use crate::{
	emphasis::{self, Change, Style, is_edge},
	markdown::read,
	quotes::{QuoteReader, is_blank, read_quotes},
};

/// A sign that means nothing, also in a table, where a bar with a backslash can be a sign of a spoiler
pub fn write_plain(sign: char) -> String {
	format!("&#{};", u32::from(sign))
}

/// What a line starts with, of which it has one at most
#[derive(Clone, Copy, PartialEq)]
enum Mark {
	Plain,
	Heading(usize),
	/// With its sign, since another one starts another list
	Bullet(char),
	Number(u64, char),
}

impl Mark {
	fn is_kind_of(self, other: Self) -> bool {
		self == other
			|| matches!((self, other), (Self::Bullet(_), Self::Bullet(_)) | (Self::Number(..), Self::Number(..)))
	}

	fn write(self) -> String {
		match self {
			Self::Plain => String::new(),
			Self::Heading(level) => format!("{} ", "#".repeat(level)),
			Self::Bullet(sign) => format!("{sign} "),
			Self::Number(number, sign) => format!("{number}{sign} "),
		}
	}

	/// The mark at the start of a text, and how long it is with the spaces after it
	fn read(text: &str) -> (Self, usize) {
		/// A longer number is no list to markdown
		const MOST_DIGITS: usize = 9;
		const MOST_LEVELS: usize = 6;
		// Without a space after it, it is a part of the words
		let Some(end) = text.bytes().take(MOST_DIGITS + 2).position(|letter| matches!(letter, b' ' | b'\t')) else {
			return (Self::Plain, 0);
		};
		let (sign, after) = text.split_at(end);
		let number = sign.strip_suffix(['.', ')']).filter(|digits| (1..=MOST_DIGITS).contains(&digits.len()));
		let mark = match sign {
			"-" => Self::Bullet('-'),
			"*" => Self::Bullet('*'),
			"+" => Self::Bullet('+'),
			_ if !sign.is_empty() && sign.len() <= MOST_LEVELS && sign.bytes().all(|letter| letter == b'#') => {
				Self::Heading(sign.len())
			}
			_ => match number.filter(|digits| digits.bytes().all(|digit| digit.is_ascii_digit())).map(str::parse) {
				Some(Ok(number)) => Self::Number(number, if sign.ends_with(')') { ')' } else { '.' }),
				_ => return (Self::Plain, 0),
			},
		};

		(mark, text.len() - after.trim_start_matches([' ', '\t']).len())
	}
}

struct Line<'a> {
	/// The spaces and the signs of quotes before the mark
	start: &'a str,
	quotes: usize,
	mark: Mark,
	words: &'a str,
}

impl<'a> Line<'a> {
	fn read(line: &'a str) -> Self {
		let (quotes, rest) = read_quotes(line);
		let rest = rest.trim_start_matches([' ', '\t']);
		let (mark, length) = Mark::read(rest);

		Self { start: &line[..line.len() - rest.len()], quotes, mark, words: &rest[length..] }
	}

	fn is_blank(&self) -> bool {
		is_blank(self.words) && self.mark == Mark::Plain
	}
}

/// What a button does to a text
#[derive(Clone, Copy)]
enum Format {
	Styled(Style),
	Code,
	Marked(Mark),
	Quote,
}

impl Format {
	fn read(name: &str) -> Option<Self> {
		Some(match name {
			"bold" => Self::Styled(Style::Bold),
			"italic" => Self::Styled(Style::Italic),
			"strikethrough" => Self::Styled(Style::Strikethrough),
			"spoiler" => Self::Styled(Style::Spoiler),
			"code" => Self::Code,
			"title" => Self::Marked(Mark::Heading(1)),
			"heading" => Self::Marked(Mark::Heading(2)),
			"subheading" => Self::Marked(Mark::Heading(3)),
			"text" => Self::Marked(Mark::Plain),
			"bullets" => Self::Marked(Mark::Bullet('-')),
			"numbers" => Self::Marked(Mark::Number(1, '.')),
			"quote" => Self::Quote,
			_ => return None,
		})
	}
}

/// The place in bytes of the letter with this number
pub fn find_place(text: &str, letter: usize) -> usize {
	text.char_indices().nth(letter).map_or(text.len(), |(place, _)| place)
}

fn count_letters(text: &str, place: usize) -> usize {
	text[..place].chars().count()
}

/// The change from one text to another, whose selection is in bytes
pub fn describe_change(old: &str, new: &str, selection: Range<usize>) -> Change {
	Change::between(old, new, count_letters(new, selection.start)..count_letters(new, selection.end))
}

fn replace(text: &str, place: Range<usize>, words: &str) -> String {
	[&text[..place.start], words, &text[place.end..]].concat()
}

/// Whether a part holds the selection. A cursor at its end is outside, so what the user types next is not in it
fn holds(part: &Range<usize>, selection: &Range<usize>) -> bool {
	if selection.is_empty() {
		part.start < selection.start && selection.start < part.end
	} else {
		part.start <= selection.start && selection.end <= part.end
	}
}

/// All of the lines that the selection touches
pub fn find_lines(text: &str, selection: &Range<usize>) -> Range<usize> {
	// The start of a line after the selected ones is not selected
	let last = if selection.is_empty() { selection.end } else { selection.end - usize::from(text[..selection.end].ends_with('\n')) };
	let start = text[..selection.start].rfind('\n').map_or(0, |end| end + 1);

	start..text[last..].find('\n').map_or(text.len(), |length| last + length)
}

/// The block of code that holds the selection
pub fn find_code_block(text: &str, selection: &Range<usize>) -> Option<Range<usize>> {
	read(text).into_iter().find_map(|(event, range)| {
		let is_fenced = matches!(event, Event::Start(Tag::CodeBlock(CodeBlockKind::Fenced(_))));
		// The cursor on the last line is at the end of the block
		(is_fenced && range.start <= selection.start && selection.end <= range.end).then_some(range)
	})
}

/// The ticks that go around the code, which are more than any in it
pub fn find_ticks(code: &str, fewest: usize) -> String {
	let most = code.split(|letter| letter != '`').map(str::len).max().unwrap_or(0);
	"`".repeat(fewest.max(most + 1))
}

/// The code on one line with its ticks, and how long they are before it
pub fn write_code(code: &str) -> (String, usize) {
	let ticks = find_ticks(code, 1);
	let space = if code.contains('`') { " " } else { "" };

	(format!("{ticks}{space}{code}{space}{ticks}"), ticks.len() + space.len())
}

/// Puts the lines in a block of code, or takes them out of it
fn toggle_code_block(text: &str, selection: Range<usize>) -> Change {
	/// Fewer are code on one line
	const FEWEST_TICKS: usize = 3;
	if let Some(block) = find_code_block(text, &selection) {
		let lines: Vec<&str> = text[block.clone()].trim_end_matches('\n').split('\n').collect();
		let is_closed = lines.len() > 1 && lines.last().is_some_and(|line| line.trim().bytes().all(|letter| letter == b'`'));
		let code = lines[1..lines.len() - usize::from(is_closed)].join("\n");
		let end = block.end - usize::from(text[block.clone()].ends_with('\n'));
		let new = replace(text, block.start..end, &code);
		return describe_change(text, &new, block.start..block.start + code.len());
	}
	let lines = find_lines(text, &selection);
	let code = &text[lines.clone()];
	let ticks = find_ticks(code, FEWEST_TICKS);
	let start = lines.start + ticks.len() + 1;
	let new = replace(text, lines.clone(), &format!("{ticks}\n{code}\n{ticks}"));
	let selection = if selection.is_empty() { start + selection.start - lines.start..start + selection.start - lines.start }
		else { start..start + code.len() };

	describe_change(text, &new, selection)
}

/// The word around the cursor
fn find_word(text: &str, cursor: usize) -> Range<usize> {
	let start = text[..cursor].rfind(char::is_whitespace).map_or(0, |space| space + text[space..].chars().next().map_or(0, char::len_utf8));
	let end = text[cursor..].find(char::is_whitespace).map_or(text.len(), |length| cursor + length);

	if start < cursor && cursor < end { start..end } else { cursor..cursor }
}

/// Puts the words between ticks, or takes the ticks away
fn toggle_code(text: &str, selection: Range<usize>) -> Change {
	if text[selection.clone()].trim().contains('\n') || find_code_block(text, &selection).is_some() {
		return toggle_code_block(text, selection);
	}
	let found = read(text).into_iter().find(|(event, range)| matches!(event, Event::Code(_)) && holds(range, &selection));
	if let Some((_, range)) = found {
		let whole = &text[range.clone()];
		let ticks = whole.len() - whole.trim_start_matches('`').len();
		let inner = &whole[ticks..whole.len() - ticks];
		// Ticks in the code have a space between them and those around it
		let code = inner.strip_prefix(' ').and_then(|inner| inner.strip_suffix(' ')).filter(|code| code.contains('`')).unwrap_or(inner);
		let start = range.start;
		let new = replace(text, range.clone(), code);
		let cursor = start + selection.start.saturating_sub(start + ticks).min(code.len());
		return describe_change(text, &new, if selection.is_empty() { cursor..cursor } else { start..start + code.len() });
	}
	let (before, after) = text.split_at(selection.start);
	if selection.is_empty() && before.ends_with('`') && after.starts_with('`') {
		let new = replace(text, selection.start - 1..selection.start + 1, "");
		return describe_change(text, &new, selection.start - 1..selection.start - 1);
	}
	let selected = &text[selection.clone()];
	let words = if selection.is_empty() {
		find_word(text, selection.start)
	} else {
		let start = selection.start + selected.len() - selected.trim_start().len();
		start..start.max(selection.start + selected.trim_end().len())
	};
	let (code, moved) = write_code(&text[words.clone()]);
	let new = replace(text, words.clone(), &code);

	describe_change(text, &new, if selection.is_empty() { selection.start + moved..selection.start + moved }
		else { words.start + moved..words.end + moved })
}

/// Writes each line that the selection touches anew. The cursor keeps its place in the words
fn change_lines(text: &str, selection: Range<usize>, write: impl Fn(&Line, usize) -> String) -> Change {
	let place = find_lines(text, &selection);
	let is_single = !text[place.clone()].contains('\n');
	let mut count = 0;
	let changed: Vec<String> = text[place.clone()].split('\n').map(|line| {
		let read = Line::read(line);
		if read.is_blank() && !is_single {
			return line.to_owned();
		}
		count += 1;
		write(&read, count)
	}).collect();
	let changed = changed.join("\n");
	let new = replace(text, place.clone(), &changed);
	let from_end = (place.end - selection.start).min(changed.len());
	let cursor = place.start + changed.len() - from_end;

	describe_change(text, &new, if selection.is_empty() { cursor..cursor } else { place.start..place.start + changed.len() })
}

fn list_lines<'a>(text: &'a str, selection: &Range<usize>) -> Vec<Line<'a>> {
	text[find_lines(text, selection)].split('\n').map(Line::read).filter(|line| !line.is_blank()).collect()
}

/// Gives the lines the mark, or takes it away when all of them have it
fn toggle_mark(text: &str, selection: Range<usize>, mark: Mark) -> Change {
	let lines = list_lines(text, &selection);
	let is_marked = !lines.is_empty() && lines.iter().all(|line| line.mark.is_kind_of(mark));

	change_lines(text, selection, |line, number| {
		let mark = match mark {
			// Plain text is no heading, and stays in its list
			Mark::Plain if !matches!(line.mark, Mark::Heading(_)) => line.mark,
			_ if is_marked => Mark::Plain,
			Mark::Number(_, sign) => Mark::Number(number as u64, sign),
			mark => mark,
		};
		[line.start, &mark.write(), line.words].concat()
	})
}

fn toggle_quote(text: &str, selection: Range<usize>) -> Change {
	let lines = list_lines(text, &selection);
	let is_quoted = !lines.is_empty() && lines.iter().all(|line| line.quotes > 0);

	change_lines(text, selection, |line, _| {
		let unquoted = line.start.trim_start_matches(' ').strip_prefix(QuoteReader::SIGN);
		let mark = &line.mark.write();
		match unquoted.filter(|_| is_quoted) {
			Some(rest) => [rest, mark, line.words].concat(),
			None => [QuoteReader::SIGN, line.start, mark, line.words].concat(),
		}
	})
}

/// What the button of this name writes, or None when it changes nothing
pub fn apply(text: &str, selection: Range<usize>, name: &str) -> Option<Change> {
	let format = Format::read(name)?;
	if let Format::Styled(style) = format {
		return emphasis::toggle(text, selection, style);
	}
	let selection = find_place(text, selection.start)..find_place(text, selection.end);

	match format {
		Format::Code => return Some(toggle_code(text, selection)),
		_ if find_code_block(text, &selection).is_some() => {}
		Format::Marked(mark) => return Some(toggle_mark(text, selection, mark)),
		Format::Quote => return Some(toggle_quote(text, selection)),
		Format::Styled(_) => {}
	}
	None
}

/// What Enter writes in a list or a quote: the start of the next line, or the end of it all on a line that has only its
/// start. None leaves Enter as it is
pub fn continue_line(text: &str, cursor: usize) -> Option<Change> {
	let cursor = find_place(text, cursor);
	let place = find_lines(text, &(cursor..cursor));
	let line = Line::read(&text[place.clone()]);
	let words = place.end - line.words.len();
	let mark = match line.mark {
		Mark::Number(number, sign) => Mark::Number(number + 1, sign),
		Mark::Heading(_) => Mark::Plain,
		mark => mark,
	};

	if cursor < words || (mark == Mark::Plain && line.quotes == 0) || find_code_block(text, &(cursor..cursor)).is_some() {
		return None;
	}
	if line.words.trim().is_empty() {
		// Words right below a list would be a part of it
		let new = replace(text, place.clone(), "\n");
		return Some(describe_change(text, &new, place.start + 1..place.start + 1));
	}
	let start = format!("\n{}{}", line.start, mark.write());
	let new = replace(text, cursor..cursor, &start);
	Some(describe_change(text, &new, cursor + start.len()..cursor + start.len()))
}

/// The words and the address that a link has, and their place in the text, which counts letters
#[derive(Debug, PartialEq)]
pub struct Link {
	pub place: Range<usize>,
	pub words: String,
	pub address: String,
}

fn is_address(text: &str) -> bool {
	["http://", "https://", "mailto:"].iter().any(|start| text.starts_with(start)) && !text.contains(char::is_whitespace)
}

/// Links in the order they stand
fn read_links(text: &str) -> Vec<(Range<usize>, Link)> {
	let mut links = Vec::new();
	let mut open: Option<(Range<usize>, String, Option<Range<usize>>)> = None;

	for (event, range) in read(text) {
		match (event, &mut open) {
			(Event::Start(Tag::Link { dest_url, .. }), _) => open = Some((range, dest_url.into_string(), None)),
			(Event::End(TagEnd::Link), _) => {
				if let Some((place, address, words)) = open.take() {
					let words = words.map(|words| text[words].to_owned()).unwrap_or_default();
					links.push((place, Link { place: 0..0, words, address }));
				}
			}
			(_, Some((_, _, words))) => {
				let start = words.as_ref().map_or(range.start, |words| words.start.min(range.start));
				let end = words.as_ref().map_or(range.end, |words| words.end.max(range.end));
				*words = Some(start..end);
			}
			_ => {}
		}
	}
	links
}

/// The link that holds the selection, or else what a new one starts with
pub fn find_link(text: &str, selection: Range<usize>) -> Link {
	let selection = find_place(text, selection.start)..find_place(text, selection.end);
	let place = |range: Range<usize>| count_letters(text, range.start)..count_letters(text, range.end);

	if let Some((range, link)) = read_links(text).into_iter().find(|(range, _)| holds(range, &selection)) {
		return Link { place: place(range), ..link };
	}
	let selected = text[selection.clone()].to_owned();
	if is_address(selected.trim()) {
		return Link { place: place(selection), words: String::new(), address: selected.trim().to_owned() };
	}
	Link { place: place(selection), words: selected.trim().to_owned(), address: String::new() }
}

/// The address as the user means it, who rarely writes all of it
fn complete_address(address: &str) -> String {
	let address = address.trim();
	let is_whole = address.contains("://") || ["mailto:", "matrix:"].iter().any(|start| address.starts_with(start));

	if is_whole || address.is_empty() {
		address.to_owned()
	} else if address.starts_with(['@', '#', '!']) && address.contains(':') {
		format!("https://matrix.to/#/{address}")
	} else if address.contains('@') && !address.contains('/') {
		format!("mailto:{address}")
	} else {
		format!("https://{address}")
	}
}

/// The address as it stands in a link
pub fn write_target(address: &str) -> String {
	if address.contains([' ', '(', ')']) { format!("<{address}>") } else { address.to_owned() }
}

/// A link in markdown, which the parser has to read as that link alone
pub fn write_link(words: &str, address: &str) -> String {
	let address = complete_address(address);
	let words = words.split_whitespace().collect::<Vec<_>>().join(" ");
	if words.is_empty() || address.is_empty() {
		return if address.is_empty() { words } else { address };
	}
	let target = write_target(&address);
	let link = format!("[{words}]({target})");
	let is_link = matches!(read_links(&link).as_slice(), [(place, _)] if *place == (0..link.len()));

	if is_link { link } else { format!("[{}]({target})", words.replace('[', &write_plain('[')).replace(']', &write_plain(']'))) }
}

/// Whether nothing but quotes, spaces and marks stands on the last line
fn starts_line(before: &str) -> bool {
	let (_, words) = split_mark(before.rsplit('\n').next().unwrap_or_default());
	words.trim_start_matches(|letter: char| is_edge(letter) || letter.is_whitespace()).is_empty()
}

/// The start of a line with its marks, of which a list in a list has more, and the words after them
pub fn split_mark(line: &str) -> (&str, &str) {
	let read = |words: &str| Line::read(words).words.len();
	let mut length = read(line);

	while read(&line[line.len() - length..]) < length {
		length = read(&line[line.len() - length..]);
	}
	line.split_at(line.len() - length)
}

/// Words after such a text, where each sign that would be read as formatting means nothing
pub fn escape(before: &str, words: &str) -> String {
	let mut escaped = String::with_capacity(words.len());
	let starts_line = LazyCell::new(|| starts_line(before));
	let (number, _) = Mark::read(words);
	let last_link = words.rfind("](");
	let last_entity = words.rfind(';');
	let mut rest = words;

	// All of the same letters in a row have the same letters around them
	while let Some(letter) = rest.chars().next() {
		let after = rest.trim_start_matches(letter);
		let place = words.len() - rest.len();
		let run = &rest[..rest.len() - after.len()];
		let last = &words[..place];
		let around = [last.chars().next_back(), after.chars().next()];
		let is_run = run.len() > letter.len_utf8();
		let is_first_letter = || place == 0 && *starts_line;
		let is_between = |is_kind: fn(char) -> bool| around.iter().all(|letter| letter.is_some_and(is_kind));
		let is_sign = |is_start: bool, next: Option<char>| match letter {
			'`' => true,
			'*' if !is_run && next.is_none_or(|next| next == ' ') && is_first_letter() => true,
			'*' | '_' | '~' | '|' if run.len() == Style::SIGN_LENGTH => !is_between(char::is_whitespace),
			'*' | '_' | '~' | '|' => place == 0 && before.trim_end_matches(is_edge).ends_with(letter),
			'[' => last_link.is_some_and(|link| place < link),
			'<' => next.is_some_and(|next| next.is_ascii_alphabetic() || "/!?".contains(next)),
			'&' => last_entity.is_some_and(|end| place < end),
			'#' | '-' | '+' | '=' => is_start && (is_run || next.is_none_or(|next| next == ' ')) && is_first_letter(),
			'>' => is_start && next.is_none_or(|next| next == ' ') && is_first_letter(),
			'.' | ')' => is_start && matches!(number, Mark::Number(..)) && last.bytes().all(|digit| digit.is_ascii_digit()) && *starts_line,
			_ => false,
		};
		let mut letters = run.chars().peekable();
		let mut is_start = true;
		while letters.next().is_some() {
			let is_escaped = is_sign(is_start, letters.peek().copied().or(around[1]));
			is_start = false;
			if is_escaped {
				escaped.push_str(&write_plain(letter));
			} else {
				escaped.push(letter);
			}
		}
		rest = after;
	}
	escaped
}
