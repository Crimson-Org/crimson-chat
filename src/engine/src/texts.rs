//! The engine's texts in the language of the app, which gettext finds by their English words

/// Puts each value where the text names it, such as "{name}", which is anywhere in another language
fn fill(text: &str, values: &[(&str, &str)]) -> String {
	let mut filled = String::with_capacity(text.len());
	let mut rest = text;

	while let Some(start) = rest.find('{') {
		let (before, named) = rest.split_at(start);
		let found = values.iter().find_map(|(name, value)| {
			Some((*value, named.strip_prefix('{')?.strip_prefix(name)?.strip_prefix('}')?))
		});
		filled.push_str(before);
		let (value, after) = found.unwrap_or_else(|| named.split_at(1));
		filled.push_str(value);
		rest = after;
	}
	filled + rest
}

/// Marks a text that is translated later, where it is shown
pub const fn marked(text: &'static str) -> &'static str {
	text
}

pub fn gettext(text: &str) -> String {
	glib::dgettext(None, text).into()
}

/// A text of the emoji catalog, where the context tells apart what it is about
pub fn pgettext(context: &str, text: &str) -> String {
	glib::dpgettext2(None, context, text).into()
}

pub fn gettext_f(text: &str, values: &[(&str, &str)]) -> String {
	fill(&glib::dgettext(None, text), values)
}

/// The text for one or for many, as the language counts, with the count as "{count}"
pub fn ngettext_f(one: &str, many: &str, count: usize, values: &[(&str, &str)]) -> String {
	let number = count.to_string();
	let values: Vec<_> = values.iter().copied().chain([("count", number.as_str())]).collect();

	fill(&glib::dngettext(None, one, many, count as _), &values)
}
