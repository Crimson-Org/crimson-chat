//! What people wrote, from the HTML that Matrix messages carry or from plain text, as the Pango markup that a label
//! shows, as plain text for one line in a list, or as the markdown that the user can edit. A quote, a block of code and
//! each cell of a table are blocks of their own, and all that stands between those is lines of one text, so people can select across it.

use glib::markup_escape_text;
use ruma_html::{
	Children, Html, NodeData, NodeRef, SanitizerConfig,
	matrix::{AnchorUri, ImageData, MatrixElement},
};

use crate::{
	addresses::find_addresses,
	emphasis::{self, is_edge, place_signs},
	formatting::{escape, find_ticks, write_code, write_target},
	mentions::Mentions,
	tables::{write_cell, write_lines},
	texts::{gettext, gettext_f},
};

/// Hides the words with an alpha that no others have, by which the app finds where to draw the cover
const COVER: [&str; 2] = ["<span fgalpha=\"1\">", LINK_END];

pub const LINK_END: &str = "</span></a>";

/// Stands on both sides of what a line of text hides, and shows nothing where no cover is drawn
const COVER_MARK: char = '\u{2063}';

/// Stands in the markup for each picture
pub const PICTURE_MARK: char = '\u{FFFC}';

#[derive(Clone, Copy, PartialEq)]
enum Style {
	Plain,
	/// Plain text that is only looked at, such as in the list of chats, with marks around what to cover
	Preview,
	Markdown,
	/// Markup in which a link covers the words of each spoiler
	Hiding,
	/// Markup that shows what the spoilers hide
	Revealing,
}

struct Writer {
	style: Style,
	/// The blocks before the one that text holds
	blocks: Vec<Block>,
	/// What text holds. A quote in it has a bar on each line
	kind: Kind,
	text: String,
	/// The addresses of the pictures in text
	pictures: Vec<String>,
	/// What the block of code that text holds is written in
	language: String,
	/// Tags that are open now, which cannot go on from one block to the next
	open_tags: usize,
	has_spoiler: bool,
	/// Where the last cover in the text ends
	cover_end: Option<usize>,
	/// The line breaks that go before the next text, so a message never ends in empty lines
	breaks: usize,
	quotes: usize,
	/// Where the words of the list item start on their line, or 0 outside a list
	column: usize,
	/// What the blocks so far cost to show, in cells of a table
	cost: usize,
	/// The address of the first web page that the text itself links to, outside quotes and spoilers
	link: Option<String>,
	/// Text in a link stays one link, and text in code keeps its spaces and links nothing
	is_in_link: bool,
	is_in_code: bool,
	/// Text that a spoiler covers has no pictures, which would show
	is_covered: bool,
	ends_in_space: bool,
	/// Only the mark of a list item stands on this line, so the item goes on beside it
	follows_mark: bool,
	/// More than tags stand in text
	has_words: bool,
}

impl Writer {
	/// Leaves an empty line between two blocks
	const BLOCK_BREAKS: usize = 2;
	/// A list in another list starts at a multiple of this many spaces
	const LIST_INDENT: usize = 4;

	fn new(style: Style) -> Self {
		Self { style, blocks: Vec::new(), kind: Kind::Text, text: String::new(), pictures: Vec::new(),
			language: String::new(), open_tags: 0, has_spoiler: false, cover_end: None, breaks: 0, quotes: 0, column: 0, cost: 0,
			link: None, is_in_link: false, is_in_code: false, is_covered: false, ends_in_space: true, follows_mark: false,
			has_words: false }
	}

	fn is_markup(&self) -> bool {
		matches!(self.style, Style::Hiding | Style::Revealing)
	}

	/// Ends the block, so what follows stands in one of its own. An empty cell still has its place in the table
	fn start_block(&mut self, kind: Kind) {
		let text = std::mem::take(&mut self.text);
		let pictures = std::mem::take(&mut self.pictures);
		let ended = std::mem::replace(&mut self.kind, kind);
		let language = std::mem::take(&mut self.language);
		if !text.trim().is_empty() || matches!(ended, Kind::Cell { .. }) {
			self.blocks.push(Block { kind: ended, markup: text.trim_end().to_owned(), pictures, language });
		}
		self.breaks = 0;
		self.cover_end = None;
		self.ends_in_space = true;
		self.follows_mark = false;
		self.has_words = false;
	}

	fn into_blocks(mut self) -> Vec<Block> {
		self.start_block(Kind::Text);
		self.blocks
	}

	/// Asks for at least this many line breaks before the text that follows, if any text came before
	fn break_lines(&mut self, count: usize) {
		if self.has_words && !self.follows_mark {
			self.breaks = self.breaks.max(count);
		}
		self.ends_in_space = true;
	}

	fn start_line(&mut self) {
		let quote = match self.style {
			Style::Plain | Style::Preview => "",
			Style::Markdown => "> ",
			Style::Hiding | Style::Revealing => "▎ ",
		}.repeat(self.quotes);
		if !self.has_words {
			self.text.push_str(&quote);
		}
		self.has_words = true;
		if self.breaks > 0 && !self.is_in_code {
			self.text.truncate(self.text.trim_end_matches(' ').len());
		}
		for _ in 0..std::mem::take(&mut self.breaks) {
			self.text.push('\n');
			self.text.push_str(&quote);
		}
	}

	fn push_escaped(&mut self, text: &str) {
		if self.is_markup() {
			// A mark that someone wrote stands for no picture
			self.text.push_str(&markup_escape_text(&text.replace(PICTURE_MARK, "")));
		} else if self.style == Style::Markdown && !self.is_in_code {
			self.text.push_str(&escape(&self.text, &text.replace(is_edge, "")));
		} else if self.style == Style::Preview {
			self.text.push_str(&preview_plain(text));
		} else {
			self.text.push_str(text);
		}
	}

	fn push_tag(&mut self, tag: &str) {
		if !matches!(self.style, Style::Plain | Style::Preview) {
			self.text.push_str(tag);
		}
	}

	fn note_link(&mut self, address: &str) {
		let is_page = is_web(address) && !is_matrix(address);
		if self.link.is_none() && is_page && self.kind != Kind::Quote && self.quotes == 0 {
			self.link = Some(address.to_owned());
		}
	}

	fn write_link(&mut self, address: &str, text: &str) {
		self.note_link(address);
		self.push_tag(&open_link(address));
		self.push_escaped(text);
		self.push_tag(LINK_END);
	}

	/// Text without web addresses, where the addresses of people and chats become links
	fn write_words(&mut self, text: &str) {
		let mut rest = text;
		while let Some((start, address)) = find_matrix_address(rest) {
			self.push_escaped(&rest[..start]);
			self.write_link(&format!("https://matrix.to/#/{address}"), address);
			rest = &rest[start + address.len()..];
		}
		self.push_escaped(rest);
	}

	/// Text on one line, whose web, mail and Matrix addresses become links
	fn write_line(&mut self, text: &str) {
		if text.is_empty() {
			return;
		}
		self.start_line();
		self.follows_mark = false;
		self.ends_in_space = text.ends_with(char::is_whitespace);
		if self.is_in_link || self.is_in_code || !self.is_markup() {
			return self.push_escaped(text);
		}
		let mut written = 0;
		for address in find_addresses(text).into_iter().filter(|address| address.is_mail || is_web(&address.target)) {
			self.write_words(&text[written..address.place.start]);
			written = address.place.end;
			self.write_link(&address.target, &text[address.place]);
		}
		self.write_words(&text[written..]);
	}

	/// Text whose own line breaks count, as in plain messages and code
	fn write_lines(&mut self, text: &str) {
		for (index, line) in text.split('\n').enumerate() {
			self.breaks += usize::from(index > 0);
			self.write_line(line.trim_end_matches('\r'));
		}
	}

	/// Text of an HTML page, where any run of spaces and line breaks is one space
	fn write_flowing(&mut self, text: &str) {
		let mut flowing = String::with_capacity(text.len());
		for letter in text.chars() {
			let is_space = letter.is_ascii_whitespace();
			if !(is_space && self.ends_in_space) {
				flowing.push(if is_space { ' ' } else { letter });
			}
			self.ends_in_space = is_space;
		}
		self.write_line(&flowing);
	}

	fn write_tagged(&mut self, open: &str, close: &str, children: Children) {
		if self.has_words || !self.is_markup() {
			self.start_line();
		}
		self.push_tag(open);
		self.open_tags += 1;
		self.write_nodes(children);
		self.open_tags -= 1;
		self.push_tag(close);
	}

	/// A style with a tag of the same name in the markup and HTML, or with signs in markdown, which are placed at the end
	fn write_styled(&mut self, tag: &str, style: Option<emphasis::Style>, children: Children) {
		match style.filter(|_| self.style == Style::Markdown) {
			Some(_) if self.is_in_code => self.write_nodes(children),
			Some(style) => {
				let [start, end] = style.edges();
				self.write_tagged(start, end, children);
			}
			None => self.write_tagged(&format!("<{tag}>"), &format!("</{tag}>"), children),
		}
	}

	/// No link can stand in another
	fn write_linked(&mut self, open: &str, close: &str, children: Children) {
		self.is_in_link = true;
		self.write_tagged(open, close, children);
		self.is_in_link = false;
	}

	fn write_block(&mut self, breaks: usize, children: Children) {
		self.break_lines(breaks);
		self.write_nodes(children);
		self.break_lines(breaks);
	}

	fn write_spoiler(&mut self, reason: &str, children: Children) {
		self.has_spoiler = true;
		if self.is_covered {
			return self.write_nodes(children);
		}
		if self.style == Style::Plain {
			let name = if reason.is_empty() { gettext("Spoiler") } else { gettext_f("Spoiler: {reason}", &[("reason", reason)]) };
			return self.write_line(&format!("[{name}]"));
		}
		if !reason.is_empty() {
			self.write_line(&format!("({reason}) "));
		}
		match self.style {
			Style::Preview => {
				self.start_line();
				self.ends_in_space = false;
				self.text.push_str(&format!("{COVER_MARK}[{}]{COVER_MARK}", gettext("Spoiler")));
			}
			Style::Markdown => {
				let [start, end] = emphasis::Style::Spoiler.edges();
				self.is_covered = true;
				self.write_tagged(start, end, children);
				self.is_covered = false;
			}
			Style::Hiding => {
				let [cover, end] = COVER;
				let hint = markup_escape_text(&gettext("Click to show the spoiler"));
				let mut open = format!("<a href=\"spoiler:\" title=\"{hint}\">{cover}");
				if self.has_words {
					self.start_line();
				}
				// Apps hide marked lines one by one, so the cover of a line goes on in the next
				if let Some(place) = self.cover_end.filter(|&place| self.text.get(place..) == Some("\n")) {
					self.text.truncate(place - end.len());
					self.text.push('\n');
					open.clear();
				}
				self.is_covered = true;
				self.write_linked(&open, end, children);
				self.is_covered = false;
				self.cover_end = Some(self.text.len());
			}
			_ => self.write_nodes(children),
		}
	}

	fn write_items(&mut self, first_number: Option<i64>, children: Children) {
		let items = children.filter(|item| item.as_element().is_some());
		let bullet = if self.is_markup() { "\u{2022}  " } else { "- " };
		// A list inside another goes on right below its item, or beside its mark when the item has no words of its own
		let breaks = if self.column == 0 { Self::BLOCK_BREAKS } else { 1 };
		let outer = self.column;
		let column = if self.follows_mark { outer } else { outer.next_multiple_of(Self::LIST_INDENT) };
		let mut is_beside_mark = self.follows_mark;

		self.break_lines(breaks);
		for (index, item) in items.enumerate() {
			self.break_lines(1);
			let mark = first_number.map_or(bullet.to_owned(), |first| format!("{}. ", first + index as i64));
			self.start_line();
			if !std::mem::take(&mut is_beside_mark) {
				self.text.push_str(&" ".repeat(column));
			}
			self.text.push_str(&mark);
			self.column = column + mark.chars().count();
			self.ends_in_space = true;
			self.follows_mark = true;
			self.write_nodes(item.children());
			// A paragraph in an item asks for an empty line, which would pull the list apart
			self.breaks = self.breaks.min(1);
			self.follows_mark = false;
		}
		self.column = outer;
		self.break_lines(breaks);
	}

	fn write_code(&mut self, children: Children) {
		if self.is_in_code {
			return self.write_nodes(children);
		}
		self.is_in_code = true;
		if self.style == Style::Markdown {
			self.start_line();
			let start = self.text.len();
			self.write_nodes(children);
			let (code, _) = write_code(&self.text.split_off(start));
			self.text.push_str(&code);
		} else if self.is_in_link || !self.is_markup() || self.covers_part(&children) || holds_link(children.clone()) {
			self.write_styled("tt", None, children);
		} else {
			self.write_copied_code(children);
		}
		self.is_in_code = false;
	}

	/// A click on the code copies it, which a link does for the pointer and the keyboard alike
	fn write_copied_code(&mut self, children: Children) {
		// The parser of the markup reads a line break or tab in an address as a space
		let code = markup_escape_text(&read_code(children.clone())).replace('\n', "&#10;").replace('\t', "&#9;");
		let hint = markup_escape_text(&gettext("Copy"));
		self.write_linked(&format!("<a href=\"copy:{code}\" title=\"{hint}\"><tt>"), "</tt></a>", children);
	}

	/// Signs around a block of code hide nothing, so each line of a covered one is code of its own
	fn write_covered_code(&mut self, children: Children) {
		self.break_lines(Self::BLOCK_BREAKS);
		for line in read_code(children).lines().filter(|line| !line.trim().is_empty()) {
			self.start_line();
			self.text.push_str(&write_code(line).0);
			self.breaks = 1;
		}
		self.break_lines(Self::BLOCK_BREAKS);
	}

	fn write_code_block(&mut self, children: Children) {
		if self.style == Style::Markdown && self.is_covered {
			return self.write_covered_code(children);
		}
		/// The buttons and the rules for the colors take as long as this many cells
		const COST: usize = 20;
		if !self.covers_part(&children) && self.spend(COST) {
			self.start_block(Kind::Code);
			self.language = find_language(children.clone()).unwrap_or_default();
			self.is_in_code = true;
			self.write_nodes(children);
			self.is_in_code = false;
			return self.start_block(Kind::Text);
		}
		self.break_lines(Self::BLOCK_BREAKS);
		self.start_line();
		self.is_in_code = true;
		if self.style == Style::Markdown {
			const FEWEST_TICKS: usize = 3;
			let start = self.text.len();
			let language = find_language(children.clone()).unwrap_or_default();
			self.breaks = 1;
			self.write_nodes(children);
			let ticks = find_ticks(&self.text[start..], FEWEST_TICKS);
			self.text.insert_str(start, &format!("{ticks}{language}"));
			self.breaks = 1;
			self.start_line();
			self.text.push_str(&ticks);
		} else {
			self.write_styled("tt", None, children);
		}
		self.is_in_code = false;
		self.breaks = 0;
		self.break_lines(Self::BLOCK_BREAKS);
	}

	/// Covered words take the click, and neither copying nor colors may tell what they are
	fn covers_part(&self, children: &Children) -> bool {
		self.style == Style::Hiding && holds_spoiler(children.clone())
	}

	/// Whether what comes next can have a block of its own
	fn can_split(&self) -> bool {
		self.is_markup() && self.kind == Kind::Text && self.open_tags == 0
	}

	/// Whether what comes next can have blocks of its own that cost this much
	fn spend(&mut self, cost: usize) -> bool {
		/// Far more than people write, and few enough to show without a wait
		const MOST: usize = 500;
		let can_show = self.can_split() && self.cost + cost <= MOST;

		self.cost += if can_show { cost } else { 0 };
		can_show
	}

	fn write_quote(&mut self, children: Children) {
		if self.can_split() {
			self.start_block(Kind::Quote);
			self.write_nodes(children);
			return self.start_block(Kind::Text);
		}
		self.break_lines(1);
		self.breaks = self.breaks.min(1);
		self.quotes += 1;
		self.write_nodes(children);
		self.quotes -= 1;
		self.breaks = 0;
		self.break_lines(1);
	}

	/// Any other table is a line of text for each row
	fn write_table(&mut self, children: Children) {
		/// A table costs some even without cells
		const EMPTY_COST: usize = 10;
		let rows = list_rows(children.clone());
		let cost = EMPTY_COST + rows.iter().map(Vec::len).sum::<usize>();
		if self.style == Style::Markdown && !self.is_covered {
			return self.write_markdown_table(rows);
		}
		if !self.spend(cost) {
			return self.write_block(1, children);
		}
		for caption in children.filter(|node| matches!(read_element(node), Some(MatrixElement::Caption))) {
			self.write_block(1, caption.children());
		}
		for (row, cells) in rows.into_iter().enumerate() {
			for (column, (is_heading, children)) in cells.into_iter().enumerate() {
				self.start_block(Kind::Cell { row, column, is_heading });
				self.write_nodes(children);
			}
		}
		self.start_block(Kind::Text);
	}

	fn write_markdown_table(&mut self, rows: Vec<Vec<(bool, Children)>>) {
		let write = |children| {
			let mut writer = Self::new(Style::Markdown);
			writer.write_nodes(children);
			write_cell(&writer.text)
		};
		let rows: Vec<Vec<String>> = rows.into_iter().map(|cells| cells.into_iter().map(|(_, cell)| write(cell)).collect()).collect();

		self.break_lines(Self::BLOCK_BREAKS);
		for line in write_lines(&rows, &[]) {
			self.start_line();
			self.text.push_str(&line);
			self.breaks = 1;
		}
		self.break_lines(Self::BLOCK_BREAKS);
	}

	/// A web address and an @name become links again by themselves
	fn write_markdown_link(&mut self, address: &str, children: Children) {
		const PERSON: [&str; 2] = ["matrix:u/", "https://matrix.to/#/@"];
		self.start_line();
		let start = self.text.len();
		self.write_nodes(children);
		let words = self.text.split_off(start);
		let shown = words.replace(is_edge, "");
		let is_name = shown.starts_with('@') && PERSON.iter().any(|person| address.starts_with(person));

		if is_name || shown == address {
			self.text.push_str(&words);
		} else {
			self.text.push_str(&format!("[{words}]({})", write_target(address)));
		}
	}

	fn write_anchor(&mut self, address: Option<AnchorUri>, children: Children) {
		let address = match address {
			Some(AnchorUri::Matrix(uri)) => uri.to_string(),
			Some(AnchorUri::MatrixTo(uri)) => uri.to_string(),
			Some(AnchorUri::Other(uri)) => uri.to_string(),
			_ => return self.write_nodes(children),
		};
		if self.style == Style::Markdown {
			return self.write_markdown_link(&address, children);
		}
		if self.is_in_link || !self.is_markup() || self.covers_part(&children) {
			return self.write_nodes(children);
		}
		self.note_link(&address);
		self.write_linked(&open_link(&address), LINK_END, children);
	}

	/// Only a custom emoji shows among the words, and is its short name in plain text. Any other picture is named
	fn write_picture(&mut self, image: ImageData, is_emoji: bool) {
		if let Some(address) = image.src.as_ref().filter(|_| is_emoji && self.is_markup() && !self.is_covered && !self.is_in_code) {
			self.start_line();
			self.follows_mark = false;
			self.ends_in_space = false;
			self.text.push(PICTURE_MARK);
			self.pictures.push(address.to_string());
		} else if let Some(code) = read_emoji_code(&image).filter(|_| is_emoji) {
			self.write_flowing(&format!(":{code}:"));
		} else if let Some(name) = image.alt.or(image.title) {
			self.write_flowing(&name);
		}
	}

	fn write_element(&mut self, element: MatrixElement, children: Children) {
		match element {
			MatrixElement::H(heading) => {
				let level = heading.level.value();
				let size = match level {
					1 => "150%",
					2 => "125%",
					_ => "110%",
				};
				self.break_lines(Self::BLOCK_BREAKS);
				if self.style == Style::Markdown {
					self.write_tagged(&format!("{} ", "#".repeat(level as usize)), "", children);
				} else {
					self.write_tagged(&format!("<span size=\"{size}\" weight=\"bold\">"), "</span>", children);
				}
				self.break_lines(1);
			}
			MatrixElement::B | MatrixElement::Strong | MatrixElement::Th => self.write_styled("b", Some(emphasis::Style::Bold), children),
			MatrixElement::I | MatrixElement::Em => self.write_styled("i", Some(emphasis::Style::Italic), children),
			MatrixElement::U => self.write_styled("u", None, children),
			MatrixElement::S | MatrixElement::Del => self.write_styled("s", Some(emphasis::Style::Strikethrough), children),
			MatrixElement::Sup => self.write_styled("sup", None, children),
			MatrixElement::Sub => self.write_styled("sub", None, children),
			MatrixElement::Code(_) => self.write_code(children),
			MatrixElement::Pre => self.write_code_block(children),
			MatrixElement::A(anchor) => self.write_anchor(anchor.href, children),
			MatrixElement::Span(span) => match span.spoiler {
				Some(reason) => self.write_spoiler(&reason, children),
				None => self.write_nodes(children),
			},
			MatrixElement::Br => {
				self.breaks += usize::from(self.has_words);
				self.ends_in_space = true;
			}
			MatrixElement::Hr => {
				// Right below words it would make them a heading
				self.break_lines(Self::BLOCK_BREAKS);
				self.start_line();
				self.follows_mark = false;
				self.text.push_str(if self.style == Style::Markdown { "---" } else { "───" });
				self.break_lines(1);
			}
			MatrixElement::Blockquote => self.write_quote(children),
			MatrixElement::Ul => self.write_items(None, children),
			MatrixElement::Ol(list) => self.write_items(Some(list.start.unwrap_or(1)), children),
			MatrixElement::P => self.write_block(Self::BLOCK_BREAKS, children),
			MatrixElement::Table => self.write_table(children),
			MatrixElement::Div(_) | MatrixElement::Details | MatrixElement::Summary | MatrixElement::Tr
			| MatrixElement::Caption => self.write_block(1, children),
			_ => self.write_nodes(children),
		}
	}

	fn write_nodes(&mut self, nodes: Children) {
		let mut follows_cell = false;
		for node in nodes {
			match node.data() {
				NodeData::Text(text) if self.is_in_code => self.write_lines(&text.borrow()),
				NodeData::Text(text) => self.write_flowing(&text.borrow()),
				NodeData::Element(element) => {
					let element = element.to_matrix();
					let is_emoji = element.attrs.iter().any(|attribute| &*attribute.name.local == "data-mx-emoticon");
					let element = element.element;
					let is_cell = matches!(element, MatrixElement::Td | MatrixElement::Th);
					if is_cell && follows_cell {
						self.write_line("  |  ");
					}
					follows_cell |= is_cell;
					match element {
						MatrixElement::Img(image) => self.write_picture(image, is_emoji),
						element => self.write_element(element, node.children()),
					}
				}
				_ => {}
			}
		}
	}
}

fn read_element(node: &NodeRef) -> Option<MatrixElement> {
	node.as_element().map(|element| element.to_matrix().element)
}

/// The short name of a custom emoji, which some apps write as its title and others as its alternative text. The other of
/// the two may describe the picture, and only the short name has colons around it
fn read_emoji_code(image: &ImageData) -> Option<&str> {
	let mut texts = [&image.title, &image.alt].into_iter().flatten().map(|text| &**text);
	let is_code = |text: &&str| text.len() > 2 && text.starts_with(':') && text.ends_with(':');

	texts.clone().find(is_code).or_else(|| texts.next()).map(|text| text.trim_matches(':'))
}

fn find_code_in(nodes: Children, address: &str) -> Option<String> {
	nodes.into_iter().find_map(|node| match read_element(&node) {
		Some(MatrixElement::Img(image)) if image.src.as_deref().is_some_and(|source| source == address) => read_emoji_code(&image).map(str::to_owned),
		_ => find_code_in(node.children(), address),
	})
}

/// The code as it shows once nothing in it is covered
fn read_code(nodes: Children) -> String {
	let mut writer = Writer::new(Style::Plain);

	writer.is_in_code = true;
	writer.is_covered = true;
	writer.write_nodes(nodes);
	writer.text
}

/// What a block of code is written in
fn find_language(nodes: Children) -> Option<String> {
	nodes.into_iter().find_map(|node| match read_element(&node) {
		Some(MatrixElement::Code(code)) => code.language.map(|language| language.replace('`', "")),
		_ => None,
	})
}

fn holds(nodes: Children, is_wanted: fn(MatrixElement) -> bool) -> bool {
	nodes.into_iter().any(|node| read_element(&node).is_some_and(is_wanted) || holds(node.children(), is_wanted))
}

fn holds_spoiler(nodes: Children) -> bool {
	holds(nodes, |element| matches!(element, MatrixElement::Span(span) if span.spoiler.is_some()))
}

fn holds_link(nodes: Children) -> bool {
	holds(nodes, |element| matches!(element, MatrixElement::A(anchor) if anchor.href.is_some()))
}

/// The cells of each row in a table, each with whether it is a heading. A row without any is left out
fn list_rows(nodes: Children) -> Vec<Vec<(bool, Children)>> {
	let mut rows = Vec::new();

	for node in nodes {
		match read_element(&node) {
			Some(MatrixElement::Tr) => rows.push(node.children().filter_map(|cell| match read_element(&cell)? {
				MatrixElement::Th => Some((true, cell.children())),
				MatrixElement::Td => Some((false, cell.children())),
				_ => None,
			}).collect()),
			Some(MatrixElement::Thead | MatrixElement::Tbody) => rows.extend(list_rows(node.children())),
			_ => {}
		}
	}
	rows.retain(|cells: &Vec<_>| !cells.is_empty());
	rows
}

/// Other schemes, such as file and smb, reach into this computer and its network
fn is_web(address: &str) -> bool {
	address.split_once("://").is_some_and(|(scheme, _)| matches!(scheme.to_lowercase().as_str(), "http" | "https"))
}

/// Whether the address leads to a person or a chat
fn is_matrix(address: &str) -> bool {
	address.starts_with("https://matrix.to/") || address.starts_with("matrix:")
}

/// The start of a link. The alpha of a background without a color shows nothing, but by it the app finds where to draw a pill
/// around a person or a chat, and a line under any other link
pub fn open_link(address: &str) -> String {
	let alpha = if is_matrix(address) { 1 } else { 2 };

	format!("<a href=\"{}\"><span bgalpha=\"{alpha}\">", markup_escape_text(address))
}

/// The first address of a person or a chat, such as @name:example.org or #chat:example.org, and where it starts. Only a
/// server with a dot counts, so words such as "#todo:later" stay words
fn find_matrix_address(text: &str) -> Option<(usize, &str)> {
	/// In bytes, as the spec says
	const LONGEST: usize = 255;
	let ends_address = |letter: char| letter.is_whitespace() || "<>()[]{}|,;\"".contains(letter);
	let mut before = ' ';
	for (start, letter) in text.char_indices() {
		let starts_word = !before.is_alphanumeric() && !"/#@:".contains(before);
		before = letter;
		if !starts_word || !matches!(letter, '@' | '#') {
			continue;
		}
		let longest = &text[start..text.floor_char_boundary(start + LONGEST)];
		let word = longest.split(ends_address).next()?.trim_end_matches(|end: char| !end.is_alphanumeric());
		let Some((name, server)) = word.split_once(':') else { continue };
		let is_server = server.contains('.') && server.chars().all(|part| part.is_ascii_alphanumeric() || ".-:".contains(part));
		if name.len() > 1 && is_server {
			return Some((start, word));
		}
	}
	None
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub enum Kind {
	#[default]
	Text,
	Quote,
	Code,
	/// The cells of a table follow each other row by row, and each table has one at row 0 and column 0
	Cell { row: usize, column: usize, is_heading: bool },
}

/// A part of a message that one label shows
#[derive(Debug, Default, PartialEq)]
pub struct Block {
	pub kind: Kind,
	/// An object replacement character stands for each picture
	pub markup: String,
	/// The Matrix addresses of the pictures, in their order
	pub pictures: Vec<String>,
	/// What code is written in, as the sender names it, or empty
	pub language: String,
}

/// A message as the chat shows it, and as it is once its spoilers show, empty when it hides nothing
#[derive(Debug, Default, PartialEq)]
pub struct Markup {
	pub shown: Vec<Block>,
	pub revealed: Vec<Block>,
	/// The web page that a preview shows, if the message links to one
	pub link: Option<String>,
}

impl Markup {
	/// How many custom emoji the message has when it has nothing else, or 0
	pub fn count_lone_emoji(&self) -> usize {
		let is_lone = |block: &Block| block.markup.chars().all(|letter| letter == PICTURE_MARK || letter.is_whitespace());

		match self.shown.as_slice() {
			[block] if block.kind == Kind::Text && is_lone(block) => block.pictures.len(),
			_ => 0,
		}
	}

	/// Code stays as it is
	pub fn mark_mentions(&mut self, mentions: &Mentions) {
		for block in self.shown.iter_mut().chain(&mut self.revealed).filter(|block| block.kind != Kind::Code) {
			block.markup = mentions.mark(&block.markup);
		}
	}

	/// Tells what the sender does, so their name goes before the words, and all of it leans
	pub fn name_actor(&mut self, name: &str) {
		let name = markup_escape_text(name);
		for blocks in [&mut self.shown, &mut self.revealed].into_iter().filter(|blocks| !blocks.is_empty()) {
			if blocks[0].kind == Kind::Text {
				blocks[0].markup.insert_str(0, &format!("{name} "));
			} else {
				blocks.insert(0, Block { markup: name.to_string(), ..Block::default() });
			}
			for block in blocks.iter_mut().filter(|block| block.kind == Kind::Text) {
				block.markup = format!("<i>{}</i>", block.markup);
			}
		}
	}
}

fn parse(html: &str) -> Html {
	let html = Html::parse(html);
	html.sanitize_with(&SanitizerConfig::compat().remove_reply_fallback());
	html
}

fn write_as(html: &Html, style: Style) -> Writer {
	let mut writer = Writer::new(style);
	writer.write_nodes(html.children());
	writer
}

/// Text that anyone may have written at any length, as one line
pub fn to_line(text: &str) -> String {
	const LONGEST: usize = 300;
	let words: Vec<&str> = text.split_whitespace().collect();

	let line = words.join(" ");
	match line.char_indices().nth(LONGEST) {
		Some((end, _)) => format!("{}...", &line[..end]),
		None => line,
	}
}

pub fn from_html(html: &str) -> Markup {
	let html = parse(html);
	let mut shown = write_as(&html, Style::Hiding);
	let link = shown.link.take();
	let revealed = if shown.has_spoiler { write_as(&html, Style::Revealing).into_blocks() } else { Vec::new() };
	Markup { shown: shown.into_blocks(), revealed, link }
}

fn write_typed(text: &str) -> Writer {
	let mut writer = Writer::new(Style::Hiding);
	writer.write_lines(text);
	writer
}

/// Plain text as markup in which its addresses are links
pub fn link_plain(text: &str) -> String {
	write_typed(text).text
}

/// The name of a place as a link to its map
pub fn from_place(text: &str, address: &str) -> Markup {
	let markup = format!("{}📍 {}{LINK_END}", open_link(address), markup_escape_text(text));

	Markup { shown: vec![Block { markup, ..Block::default() }], revealed: Vec::new(), link: None }
}

pub fn from_plain(text: &str) -> Markup {
	let Writer { text: markup, link, .. } = write_typed(text);
	let shown = if markup.is_empty() { Vec::new() } else { vec![Block { markup, ..Block::default() }] };
	Markup { shown, revealed: Vec::new(), link }
}

/// The words of the HTML alone, which name a spoiler without what it hides
pub fn plain_from_html(html: &str) -> String {
	write_as(&parse(html), Style::Plain).text.trim_end().to_owned()
}

/// Words for a line that covers what stands between marks, where a mark that someone wrote covers nothing
pub fn preview_plain(text: &str) -> String {
	text.replace(COVER_MARK, "")
}

/// The words of the HTML for such a line, with marks around the name of a spoiler
pub fn preview_from_html(html: &str) -> String {
	write_as(&parse(html), Style::Preview).text.trim_end().to_owned()
}

/// The short name that the HTML gives the custom emoji whose picture is at the address
pub fn find_emoji_code(html: &str, address: &str) -> Option<String> {
	find_code_in(parse(html).children(), address)
}

/// What the user would write to send the same again
pub fn markdown_from_html(html: &str) -> String {
	place_signs(&write_as(&parse(html), Style::Markdown).text).trim().to_owned()
}
