//! Compares two states of a list, so the app only gets what differs

use std::collections::HashSet;

use crate::splice::Splice;

/// A row of a list that is compared as a whole
pub trait ListRow: Clone {
	fn id(&self) -> &str;
	/// Whether the same row looks the same in both lists
	fn looks_like(&self, other: &Self) -> bool;
}

/// The splices that turn the old rows into the new ones, and touch no row that stays as it is
pub fn compare<Row: ListRow>(old: &[Row], new: &[Row]) -> Vec<Splice<Row>> {
	let mut old_ids: HashSet<&str> = old.iter().map(|row| row.id()).collect();
	let mut splices: Vec<Splice<Row>> = Vec::new();
	let (mut before, mut after) = (0, 0);
	let mut change = |position: usize, removed: usize, added: Option<&Row>| match splices.last_mut() {
		// What comes in over a row that goes is not in place of it, such as older messages over the first one
		Some(last) if last.position + last.added.len() == position && (removed == 0 || last.removed > 0) => {
			last.removed += removed;
			last.added.extend(added.cloned());
		}
		_ => splices.push(Splice { position, removed, added: added.into_iter().cloned().collect() }),
	};

	while before < old.len() || after < new.len() {
		match (old.get(before), new.get(after)) {
			(Some(was), Some(is)) if was.id() == is.id() => {
				if !was.looks_like(is) {
					change(after, 1, Some(is));
				}
				before += 1;
				after += 1;
			}
			(_, Some(is)) if !old_ids.contains(is.id()) => {
				change(after, 0, Some(is));
				after += 1;
			}
			// A row that moved leaves its old place, and then comes in as a new one
			(Some(was), _) => {
				change(after, 1, None);
				old_ids.remove(was.id());
				before += 1;
			}
			(None, _) => after += 1,
		}
	}
	splices
}
