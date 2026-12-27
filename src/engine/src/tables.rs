//! Tables in the markdown that the user writes, as the cells that an editor shows

use std::ops::Range;

use pulldown_cmark::{Alignment, Event, Tag, TagEnd};

use crate::{
	emphasis::Change,
	formatting::{describe_change, find_code_block, find_lines, find_place},
	markdown::read,
	quotes::{QuoteReader, is_blank, read_quotes},
};

struct Found {
	place: Range<usize>,
	alignments: Vec<Alignment>,
	/// Row by row, the headings first
	cells: Vec<String>,
}

/// The table that holds the selection, which a cursor at its end is still in
fn find(text: &str, selection: &Range<usize>) -> Option<Found> {
	let mut found: Option<Found> = None;

	for (event, range) in read(text) {
		match (event, &mut found) {
			(Event::Start(Tag::Table(alignments)), _) => {
				let place = range.start..range.start + text[range.clone()].trim_end().len();
				if place.start <= selection.start && selection.end <= place.end {
					found = Some(Found { place, alignments, cells: Vec::new() });
				}
			}
			(Event::Start(Tag::TableCell), Some(table)) => table.cells.push(text[range].trim().replace("\\|", "|")),
			(Event::End(TagEnd::Table), Some(_)) => break,
			_ => {}
		}
	}
	found
}

/// How many columns the table at the selection has, and its cells row by row. No table has no columns
pub fn find_table(text: &str, selection: Range<usize>) -> (usize, Vec<String>) {
	let selection = find_place(text, selection.start)..find_place(text, selection.end);

	find(text, &selection).map_or((0, Vec::new()), |table| (table.alignments.len(), table.cells))
}

/// The words of a cell, which are all on one line
pub fn write_cell(words: &str) -> String {
	words.split_whitespace().collect::<Vec<_>>().join(" ").replace('|', "\\|")
}

fn write_line(cells: impl Iterator<Item = String>) -> String {
	cells.fold("|".to_owned(), |line, cell| format!("{line} {cell} |"))
}

/// The lines of a table, without the rows and columns that hold no text, or none when nothing does
pub fn write_lines(rows: &[Vec<String>], alignments: &[Alignment]) -> Vec<String> {
	let is_used = |column: &usize| rows.iter().any(|row| row.get(*column).is_some_and(|cell| !cell.is_empty()));
	let widest = rows.iter().map(Vec::len).max().unwrap_or(0);
	let columns: Vec<usize> = (0..widest).filter(is_used).collect();
	let write_row = |row: &Vec<String>| write_line(columns.iter().map(|column| row.get(*column).cloned().unwrap_or_default()));
	let rule = write_line(columns.iter().map(|column| match alignments.get(*column) {
		Some(Alignment::Left) => ":---",
		Some(Alignment::Center) => ":---:",
		Some(Alignment::Right) => "---:",
		Some(Alignment::None) | None => "---",
	}.to_owned()));
	let Some((headings, others)) = rows.split_first().filter(|_| !columns.is_empty()) else {
		return Vec::new();
	};

	[write_row(headings), rule]
		.into_iter()
		.chain(others.iter().filter(|row| row.iter().any(|cell| !cell.is_empty())).map(write_row))
		.collect()
}

/// The change to a table between two texts, whose lines all begin with start. Words right below a table would be a row of
/// it, so an empty line follows it, and the cursor goes below that
fn describe_place_below(old: &str, before: &str, table: &str, start: &str, after: &str) -> Change {
	const BREAKS: usize = 2;
	let mut place = 0;
	let words = after.split_inclusive('\n').find_map(|line| {
		let (_, words) = read_quotes(line);
		place += line.len();
		(!is_blank(words)).then(|| place - words.trim_start().len())
	});
	let Some(words) = words else {
		let new = [before, table, &"\n".repeat(BREAKS)].concat();
		return describe_change(old, &new, new.len()..new.len());
	};
	let breaks = after[..words].matches('\n').count();
	let quotes = start.rfind(QuoteReader::SIGN).map_or("", |last| &start[..last + QuoteReader::SIGN.len()]);
	let gap = format!("\n{quotes}").repeat(BREAKS.saturating_sub(breaks));
	let cursor = before.len() + table.len() + gap.len() + words;

	describe_change(old, &[before, table, &gap, after].concat(), cursor..cursor)
}

/// The text up to the end of the block of code, with its end written when it would go on below
fn close_code_block(text: &str, block: Range<usize>) -> String {
	let code = &text[block.clone()];
	let fence = &code[..code.len() - code.trim_start_matches('`').len()];
	let closed = text[..block.end].trim_end_matches('\n');
	let below = format!("{closed}\n\n|");

	if find_code_block(&below, &(below.len()..below.len())).is_some() { format!("{closed}\n{fence}") } else { closed.to_owned() }
}

/// The change that writes the cells in place of the table at the selection, or as a new one after its lines
pub fn write_table(text: &str, selection: Range<usize>, columns: usize, cells: &[String]) -> Change {
	let selection = find_place(text, selection.start)..find_place(text, selection.end);
	let rows: Vec<Vec<String>> = cells
		.chunks(columns.max(1))
		.map(|row| row.iter().map(|cell| write_cell(cell)).collect())
		.collect();

	if let Some(Found { place, alignments, .. }) = find(text, &selection) {
		let line = text[..place.start].rfind('\n').map_or(0, |end| end + 1);
		// Each line stays in the same quote or list as the first one
		let start: String = text[line..place.start].chars().map(|letter| if matches!(letter, '>' | '\t') { letter } else { ' ' }).collect();
		let table = write_lines(&rows, &alignments).join(&format!("\n{start}"));
		let (before, after) = (&text[..place.start], &text[place.end..]);
		if table.is_empty() {
			return describe_change(text, &[before, after].concat(), place.start..place.start);
		}
		return describe_place_below(text, before, &table, &start, after);
	}
	let table = write_lines(&rows, &[]).join("\n");
	if table.is_empty() {
		return describe_change(text, text, selection);
	}
	let block = find_code_block(text, &selection);
	let end = block.clone().unwrap_or_else(|| find_lines(text, &selection)).end;
	let before = block.map_or_else(|| text[..end].trim_end_matches('\n').to_owned(), |block| close_code_block(text, block));
	let gap = if before.is_empty() { "" } else { "\n\n" };
	describe_place_below(text, &format!("{before}{gap}"), &table, "", &text[end..])
}
