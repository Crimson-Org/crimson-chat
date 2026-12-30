//! The addresses of web pages and mail that people write among their words

use std::ops::Range;

use linkify::{LinkFinder, LinkKind};

pub struct Address {
	/// Where it stands in the text
	pub place: Range<usize>,
	/// What it opens, with the start that people leave out
	pub target: String,
	pub is_mail: bool,
}

const WEB: &str = "https://";

/// The whole address of the page that a word starts with, where people leave out https:// as in example.org. Only an
/// ending that exists makes it one, and a capital there starts the next sentence, as in "yes.So"
fn complete_page(word: &str) -> Option<String> {
	let whole = format!("{WEB}{word}");
	let link = LinkFinder::new().links(&whole).next().filter(|link| link.start() == 0)?;
	let server = link.as_str()[WEB.len()..].split(['/', '?', '#']).next()?;
	let (host, port) = server.split_once(':').unwrap_or((server, "0"));
	let (_, ending) = host.rsplit_once('.')?;
	let has_real_ending = psl::suffix(ending.as_bytes()).is_some_and(|suffix| suffix.is_known());

	(has_real_ending && port.parse::<u16>().is_ok() && !host.contains('@')).then(|| link.as_str().to_owned())
}

/// The addresses in the order they stand
pub fn find_addresses(text: &str) -> Vec<Address> {
	let mut addresses = Vec::new();
	let mut end = 0;
	for word in text.split_inclusive(char::is_whitespace) {
		end += word.len();
		// The name of a chat or a person starts with its sign, and a slash is inside an address
		let words = word.trim_start_matches(|letter: char| !letter.is_alphanumeric() && !"/#@".contains(letter));
		let mut start = end - word.len();
		if let Some(target) = complete_page(words) {
			let first = end - words.len();
			start = first + target.len() - WEB.len();
			addresses.push(Address { place: first..start, target, is_mail: false });
		}
		addresses.extend(LinkFinder::new().links(&text[start..end]).map(|link| {
			let is_mail = *link.kind() == LinkKind::Email;
			let target = if is_mail { format!("mailto:{}", link.as_str()) } else { link.as_str().to_owned() };
			Address { place: start + link.start()..start + link.end(), target, is_mail }
		}));
	}
	addresses
}
