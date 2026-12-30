//! Quotes as people expect them in a chat, where only the lines with a > and a space are quoted

use ruma_html::Html;

use crate::{formatting::split_mark, markdown::escape};

/// How many quotes the line is in, up to the most that count, and what it says inside them
fn read_some_quotes(line: &str, most: usize) -> (usize, &str) {
	let mut words = line;

	for depth in 0..most {
		let Some(inner) = words.trim_start_matches(' ').strip_prefix(QuoteReader::SIGN) else {
			return (depth, words);
		};
		words = inner;
	}
	(most, words)
}

/// How many quotes the line is in, and what it says inside them
pub fn read_quotes(line: &str) -> (usize, &str) {
	read_some_quotes(line, usize::MAX)
}

/// Whether a line with these words is an empty one, also of the quote above
pub fn is_blank(words: &str) -> bool {
	matches!(words.trim(), "" | ">")
}

/// A quote of these words under a title, as plain text and as HTML
pub fn write_quote(title: &str, html_title: &str, text: &str, html: Option<&str>) -> (String, String) {
	let lines: Vec<String> = title.lines().chain(text.lines()).map(|line| format!("{}{line}", QuoteReader::SIGN)).collect();
	// Read as a page, so no tag that someone left out or put in ends the quote early
	let words = html.map_or_else(|| escape(text).replace('\n', "<br>"), |html| Html::parse(html).to_string());
	let gap = if words.is_empty() { "" } else { "<br>" };

	(lines.join("\n"), format!("<blockquote><strong>{html_title}</strong>{gap}{words}</blockquote>"))
}

pub struct QuotedLine<'a> {
	pub depth: usize,
	pub words: &'a str,
	/// The line before is in more quotes than this one
	pub ends_quote: bool,
}

struct Code {
	depth: usize,
	ticks: usize,
}

impl Code {
	/// Fewer are code on one line
	const FEWEST_TICKS: usize = 3;

	/// The ticks at the start of the words, and what stands after them
	fn read_ticks(words: &str) -> (usize, &str) {
		let words = words.trim_start();
		let after = words.trim_start_matches('`');

		(words.len() - after.len(), after)
	}

	fn open(depth: usize, words: &str) -> Option<Self> {
		let (ticks, language) = Self::read_ticks(split_mark(words).1);

		(ticks >= Self::FEWEST_TICKS && !language.contains('`')).then_some(Self { depth, ticks })
	}

	fn is_closed_by(&self, words: &str) -> bool {
		let (ticks, after) = Self::read_ticks(words);

		ticks >= self.ticks && after.trim().is_empty()
	}
}

/// Reads the lines of a text one after the other, where a > in a block of code quotes nothing
#[derive(Default)]
pub struct QuoteReader {
	code: Option<Code>,
	last_depth: usize,
}

impl QuoteReader {
	/// What a quoted line starts with
	pub const SIGN: &str = "> ";

	pub fn read<'a>(&mut self, line: &'a str) -> QuotedLine<'a> {
		if let Some(code) = self.code.take() {
			let (depth, words) = self.go_on(read_some_quotes(line, code.depth));
			if depth == code.depth {
				self.code = Some(code).filter(|code| !code.is_closed_by(words));
				return QuotedLine { depth, words, ends_quote: false };
			}
		}
		let (depth, words) = self.go_on(read_quotes(line));
		let ends_quote = depth < self.last_depth && !words.trim().is_empty();
		self.code = Code::open(depth, words);
		self.last_depth = depth;
		QuotedLine { depth, words, ends_quote }
	}

	/// A > alone on its line is an empty line of the quote above
	fn go_on<'a>(&self, (depth, words): (usize, &'a str)) -> (usize, &'a str) {
		match words.split_once('>') {
			Some((_, after)) if depth < self.last_depth && is_blank(words) => (depth + 1, after),
			_ => (depth, words),
		}
	}
}
