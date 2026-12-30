//! What singles the user out in a message: links to them, and the words that they are told about

use glib::markup_escape_text;

use crate::markup::{LINK_END, open_link};

/// Words that single the user out. The app draws a pill in the accent color where it finds this alpha
const NAME: [&str; 2] = ["<span bgalpha=\"3\">", "</span>"];

pub struct Mentions {
	/// How a link to the user starts
	links: Vec<String>,
	/// As they stand in markup, in small letters and with the longest first
	words: Vec<String>,
}

impl Mentions {
	/// The addresses lead to the user
	pub fn new(addresses: &[String], words: &[String]) -> Self {
		let mut words: Vec<_> = words.iter()
			.map(|word| markup_escape_text(&word.trim().to_lowercase()).to_string())
			.filter(|word| !word.is_empty())
			.collect();
		words.sort_by_key(|word| std::cmp::Reverse(word.len()));

		Self { links: addresses.iter().map(|address| open_link(address)).collect(), words }
	}

	/// Marks them in the markup of a message, but not in other links, which also hide spoilers and copy code. A link to the user
	/// leads nowhere new, so its words stay without it
	pub fn mark(&self, markup: &str) -> String {
		let mut marked = String::with_capacity(markup.len());
		let mut before = ' ';
		let mut rest = markup;

		while let Some(letter) = rest.chars().next() {
			let part_end = |end: &str| rest.find(end).map_or(rest.len(), |start| start + end.len());
			let word = self.words.iter().find_map(|word| measure_word(rest, word, before));
			let length = match letter {
				'<' if rest.starts_with("<a ") => part_end("</a>"),
				'<' => part_end(">"),
				'&' => word.unwrap_or_else(|| part_end(";")),
				_ => word.unwrap_or(letter.len_utf8()),
			};
			let (part, after) = rest.split_at(length);
			let own_link = self.links.iter().find_map(|link| part.strip_prefix(link.as_str())?.strip_suffix(LINK_END));
			match own_link.or(word.map(|_| part)) {
				Some(name) => marked.extend([NAME[0], name, NAME[1]]),
				None => marked.push_str(part),
			}
			if letter != '<' {
				before = part.chars().next_back().unwrap_or(letter);
			}
			rest = after;
		}
		marked
	}
}

/// How long the word is that the text starts with, in small or capital letters, unless it is a part of a longer one
fn measure_word(text: &str, word: &str, before: char) -> Option<usize> {
	let goes_on = |left: Option<char>, right: Option<char>| {
		left.is_some_and(char::is_alphanumeric) && right.is_some_and(char::is_alphanumeric)
	};
	if goes_on(Some(before), word.chars().next()) {
		return None;
	}
	let mut wanted = word.chars();
	let mut length = 0;
	for letter in text.chars() {
		if wanted.as_str().is_empty() {
			break;
		}
		if letter.to_lowercase().any(|small| wanted.next() != Some(small)) {
			return None;
		}
		length += letter.len_utf8();
	}
	let is_whole = wanted.as_str().is_empty() && !goes_on(word.chars().next_back(), text[length..].chars().next());

	is_whole.then_some(length)
}
