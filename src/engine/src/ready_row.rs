//! A list whose rows are compared as the app reads them

use serde_json::Value;

use crate::{
	compare::{ListRow, compare},
	splice::Splice,
};

#[derive(Clone, PartialEq)]
pub struct ReadyRow(pub Value);

impl ListRow for ReadyRow {
	fn id(&self) -> &str {
		self.0["id"].as_str().unwrap_or_default()
	}

	fn looks_like(&self, other: &Self) -> bool {
		self == other
	}
}

/// The splices that turn the old rows into the new ones, with at most so many new rows in each
pub fn describe_changes(old: &[ReadyRow], new: &[ReadyRow], most: usize) -> Vec<Value> {
	compare(old, new).iter().flat_map(|splice| split(splice, most)).collect()
}

/// Each part takes away as many rows as it adds, so the list never gets shorter on the way
fn split(splice: &Splice<ReadyRow>, most: usize) -> Vec<Value> {
	let mut left = splice.removed;
	let mut start: usize = 0;
	let mut parts = Vec::new();

	loop {
		let end = splice.added.len().min(start.saturating_add(most));
		let is_last = end == splice.added.len();
		let removed = if is_last { left } else { left.min(end - start) };
		let part = Splice { position: splice.position + start, removed, added: splice.added[start..end].to_vec() };
		parts.push(part.describe(part.added.iter().map(|row| row.0.clone()).collect()));
		if is_last {
			return parts;
		}
		left -= removed;
		start = end;
	}
}
