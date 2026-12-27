//! Every list the engine follows reaches the app as splices, which map straight onto `g_list_store_splice`, so the
//! app's lists match without knowing any kind of change.

use matrix_sdk_ui::eyeball_im::{Vector, VectorDiff};
use serde_json::{Value, json};

pub struct Splice<T> {
	pub position: usize,
	pub removed: usize,
	pub added: Vec<T>,
}

impl<T> Splice<T> {
	/// The splice as the app reads it, with each added item described by the caller
	pub fn describe(&self, added: Vec<Value>) -> Value {
		json!({"position": self.position as i64, "removed": self.removed as i64, "added": added})
	}
}

/// Turns a batch of changes into as few splices as they allow. A row that changes often arrives as a removal and
/// then an insertion at the same place, and the app must see that as one change, since a list that loses a row
/// for a moment scrolls to make up for it
pub fn splices_for<T: Clone>(diffs: impl IntoIterator<Item = VectorDiff<T>>, length: &mut usize) -> Vec<Splice<T>> {
	let mut splices: Vec<Splice<T>> = Vec::new();
	for diff in diffs {
		let next = splice_for(diff, length);
		match splices.last_mut() {
			// The next splice starts right after what the last one inserted, so both are one splice of the list
			// before them
			Some(last) if next.position == last.position + last.added.len() => {
				last.removed += next.removed;
				last.added.extend(next.added);
			}
			_ => splices.push(next),
		}
	}
	splices
}

/// The items that a change of a list brings
pub fn list_added<T: Clone>(diff: &VectorDiff<T>) -> Vec<&T> {
	match diff {
		VectorDiff::Append { values } | VectorDiff::Reset { values } => values.iter().collect(),
		VectorDiff::PushFront { value } | VectorDiff::PushBack { value } | VectorDiff::Insert { value, .. }
			| VectorDiff::Set { value, .. } => vec![value],
		_ => Vec::new(),
	}
}

/// Turns one change of a list into a splice, keeping the length so the ends of the list are known
fn splice_for<T: Clone>(diff: VectorDiff<T>, length: &mut usize) -> Splice<T> {
	let all = |values: Vector<T>| values.into_iter().collect::<Vec<T>>();
	let splice = match diff {
		VectorDiff::Append { values } => Splice { position: *length, removed: 0, added: all(values) },
		VectorDiff::Clear => Splice { position: 0, removed: *length, added: Vec::new() },
		VectorDiff::PushFront { value } => Splice { position: 0, removed: 0, added: vec![value] },
		VectorDiff::PushBack { value } => Splice { position: *length, removed: 0, added: vec![value] },
		VectorDiff::PopFront => Splice { position: 0, removed: 1, added: Vec::new() },
		VectorDiff::PopBack => Splice { position: length.saturating_sub(1), removed: 1, added: Vec::new() },
		VectorDiff::Insert { index, value } => Splice { position: index, removed: 0, added: vec![value] },
		VectorDiff::Set { index, value } => Splice { position: index, removed: 1, added: vec![value] },
		VectorDiff::Remove { index } => Splice { position: index, removed: 1, added: Vec::new() },
		VectorDiff::Truncate { length: kept } => {
			Splice { position: kept, removed: length.saturating_sub(kept), added: Vec::new() }
		}
		VectorDiff::Reset { values } => Splice { position: 0, removed: *length, added: all(values) },
	};
	*length = *length - splice.removed + splice.added.len();
	splice
}
