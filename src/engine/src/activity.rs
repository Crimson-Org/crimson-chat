//! Works out who is active from the signs of life that come in, where everyone goes by their user ID, and every time is
//! in milliseconds since 1970.

use std::collections::{HashMap, HashSet};

pub enum Sign {
	/// They read or wrote something, each at a time that may be long ago
	Did { people: Vec<(String, i64)> },
	/// Everyone who types in the room now
	Typing { room: String, people: Vec<String> },
	/// What the server says about someone, whom it may not have seen yet. It counts an app that is left open as a sign of
	/// life, so this never makes anyone active
	Answered { person: String, is_online: bool, seen: Option<i64> },
	/// Whom a part of the app shows now
	Watched { watch: u64, people: Vec<String> },
	/// Without the server, nobody can be seen to stop typing
	LostTouch,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Status {
	pub is_active: bool,
	pub is_online: bool,
	/// 0 for someone who is active now, or whom nobody saw yet
	pub seen: i64,
}

/// A time ahead of now comes from a clock that was set back, so nothing lasts on for it
fn lasts(since: i64, time: i64, now: i64) -> bool {
	(0..time).contains(&(now - since))
}

pub struct Activity {
	/// The user, who knows that they are here
	own: String,
	seen: HashMap<String, i64>,
	/// When the server last saw each person, and when it last called them online
	around: HashMap<String, i64>,
	online: HashMap<String, i64>,
	typing: HashMap<String, Vec<String>>,
	watched: HashMap<u64, Vec<String>>,
	/// Those with a sign since the last news
	touched: HashSet<String>,
	/// What the app knows, and who is active in that
	told: HashMap<String, Status>,
	active: HashSet<String>,
}

impl Activity {
	/// How long someone stays active after the last sign of life
	pub const LASTS: i64 = 10_000;
	/// The server is asked about the watched people each minute, so this ends once it has said nothing for two
	const ONLINE_LASTS: i64 = 150_000;

	pub fn new(own: String) -> Self {
		Self {
			own,
			seen: HashMap::new(),
			around: HashMap::new(),
			online: HashMap::new(),
			typing: HashMap::new(),
			watched: HashMap::new(),
			touched: HashSet::new(),
			told: HashMap::new(),
			active: HashSet::new(),
		}
	}

	pub fn take_in(&mut self, sign: Sign, now: i64) {
		match sign {
			Sign::Did { people } => {
				for (person, at) in people {
					self.see(person, at.min(now));
				}
			}
			Sign::Typing { room, people } => {
				// Someone who stopped did so just now
				let before = self.typing.insert(room, people.clone()).unwrap_or_default();
				for person in people.into_iter().chain(before) {
					self.see(person, now);
				}
				self.typing.retain(|_, people| !people.is_empty());
			}
			Sign::Answered { person, is_online, seen } => {
				if is_online {
					self.online.insert(person.clone(), now);
				} else {
					self.online.remove(&person);
				}
				if let Some(at) = seen {
					self.around.insert(person.clone(), at.min(now));
				}
				self.touched.insert(person);
			}
			Sign::Watched { watch, people } => {
				self.touched.extend(people.iter().cloned());
				if people.is_empty() {
					self.watched.remove(&watch);
				} else {
					self.watched.insert(watch, people);
				}
			}
			Sign::LostTouch => self.touched.extend(self.typing.drain().flat_map(|(_, people)| people)),
		}
	}

	fn see(&mut self, person: String, at: i64) {
		if person == self.own {
			return;
		}
		let seen = self.seen.entry(person.clone()).or_default();
		*seen = at.max(*seen);
		self.touched.insert(person);
	}

	fn is_typing(&self, person: &String) -> bool {
		self.typing.values().any(|people| people.contains(person))
	}

	fn is_watched(&self, person: &String) -> bool {
		self.watched.values().any(|people| people.contains(person))
	}

	fn describe(&self, person: &String, now: i64) -> Status {
		let seen = self.seen.get(person).copied().unwrap_or_default();
		let around = self.around.get(person).copied().unwrap_or_default();
		let is_active = lasts(seen, Self::LASTS, now) || (person != &self.own && self.is_typing(person));

		Status {
			is_active,
			is_online: self.online.contains_key(person),
			seen: if is_active { 0 } else { seen.max(around) },
		}
	}

	/// Everyone who became or stopped being active or is no longer online, and every other change of the watched
	pub fn find_news(&mut self, now: i64) -> Vec<(String, Status)> {
		let mut touched = std::mem::take(&mut self.touched);
		let mut news = Vec::new();
		touched.extend(self.active.iter().cloned());
		touched.extend(self.online.extract_if(|_, at| !lasts(*at, Self::ONLINE_LASTS, now)).map(|(person, _)| person));
		for person in touched {
			let status = self.describe(&person, now);
			let told = self.told.get(&person).copied().unwrap_or_default();
			let ended = told.is_online && !status.is_online;
			if status == told || (status.is_active == told.is_active && !ended && !self.is_watched(&person)) {
				continue;
			}
			if status.is_active {
				self.active.insert(person.clone());
			} else {
				self.active.remove(&person);
			}
			self.told.insert(person.clone(), status);
			news.push((person, status));
		}
		news
	}

	/// When the next person stops being active or online, unless another sign comes
	pub fn next_end(&self) -> Option<i64> {
		let active = self.active.iter().filter(|person| !self.is_typing(person)).filter_map(|person| self.seen.get(person))
			.map(|seen| seen + Self::LASTS);
		let online = self.online.values().map(|at| at + Self::ONLINE_LASTS);

		active.chain(online).min()
	}

	pub fn list_watched(&self) -> Vec<String> {
		let mut people: Vec<String> = self.watched.values().flatten().filter(|person| **person != self.own).cloned().collect();
		people.sort();
		people.dedup();
		people
	}
}
