//! The texts that order the user's spaces on the server, which every client sorts by. Spaces without one come last.

/// The first and the last character a text may hold
const FIRST: u8 = b' ';
const LAST: u8 = b'~';
const LONGEST: usize = 50;

/// A text that sorts between the two, or after the lower one when nothing is above it, or None when none fits
fn find_between(lower: &str, upper: Option<&str>) -> Option<String> {
	// An ended text sorts before every character
	const ENDED: u8 = FIRST - 1;
	let mut upper = upper;
	let mut text = String::new();

	while text.len() < LONGEST {
		let place = text.len();
		let low = lower.as_bytes().get(place).copied().unwrap_or(ENDED);
		let high = upper.map_or(LAST + 1, |upper| upper.as_bytes().get(place).copied().unwrap_or(ENDED));
		if low > high || (low, high) == (ENDED, ENDED) {
			return None;
		}
		if high - low > 1 {
			text.push(char::from(low + (high - low) / 2));
			return Some(text);
		}
		if low == ENDED {
			text.push(char::from(high));
		} else {
			text.push(char::from(low));
			if low < high {
				upper = None;
			}
		}
	}
	None
}

/// The text of a place among so many, spread out evenly to leave room between them
fn spread(place: usize, count: usize) -> String {
	const DIGITS: u32 = 3;
	let base = usize::from(LAST - FIRST) + 1;
	let value = (place + 1) * base.pow(DIGITS) / (count + 1);

	(0..DIGITS).rev().map(|digit| char::from(FIRST + (value / base.pow(digit) % base) as u8)).collect()
}

/// The texts to write, with their places, after the space at the moved place got there. The orders are those of the
/// spaces as they now stand. The moved one alone changes when a text fits between its neighbours
pub fn arrange(orders: &[Option<String>], moved: usize) -> Vec<(usize, String)> {
	let above = moved.checked_sub(1).map(|place| orders[place].as_deref());
	let below = orders.get(moved + 1).and_then(Option::as_deref);
	let fitting = above.unwrap_or(Some("")).and_then(|above| find_between(above, below));

	if let Some(text) = fitting {
		return vec![(moved, text)];
	}
	// Those after the last space with a text keep their place without one
	let count = orders.iter().rposition(Option::is_some).map_or(0, |last| last + 1).max(moved + 1);
	(0..count).map(|place| (place, spread(place, count))).filter(|(place, text)| orders[*place].as_ref() != Some(text)).collect()
}
