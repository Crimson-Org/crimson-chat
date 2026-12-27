//! How long a message can be. Every server has the same limit, on the whole event as it goes between servers:
//! <https://spec.matrix.org/latest/client-server-api/#size-limits>

use serde_json::Value;

use crate::compose::write_forms;

const LARGEST_EVENT: usize = 65_536;
/// Room for what the servers add, such as signatures
const RESERVED: usize = 4096;

/// The text as it stands in the JSON of the event, in both of its forms
fn measure(text: &str, html: Option<&str>) -> usize {
	let measure = |text: &str| Value::from(text).to_string().len();
	measure(text) + html.map_or(0, measure)
}

/// An edit also holds the text for apps that show no edits, and what is encrypted goes out as base64
fn find_limit(is_edit: bool, is_encrypted: bool) -> usize {
	(LARGEST_EVENT - RESERVED) / if is_edit { 2 } else { 1 } * if is_encrypted { 3 } else { 4 } / 4
}

pub fn fits(text: &str, html: &str, is_edit: bool, is_encrypted: bool) -> bool {
	measure(text, Some(html)) <= find_limit(is_edit, is_encrypted)
}

/// About how many more letters fit, or how many are too many for a number below zero
pub fn count_left(text: &str, is_edit: bool, is_encrypted: bool) -> i64 {
	let (body, html) = write_forms(text);
	let size = measure(&body, html.as_deref());
	let limit = find_limit(is_edit, is_encrypted);
	let [size, limit, letters] = [size, limit, text.chars().count().max(1)].map(|count| i64::try_from(count).unwrap_or(i64::MAX));

	(limit - size).saturating_mul(letters) / size
}
