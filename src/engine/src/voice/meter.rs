//! What a connection tells about the sound and pictures on it, as rates since the time before

use std::{
	collections::HashMap,
	ops::AddAssign,
	time::Instant,
};

pub use livekit::webrtc::stats::QualityLimitationReason as Limit;
use livekit::webrtc::stats::RtcStats;

fn find_share(part: u64, whole: u64) -> f64 {
	if whole == 0 { 0.0 } else { (part as f64 / whole as f64).min(1.0) }
}

/// Everything that goes one way
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Flow {
	/// In a second
	pub bits: f64,
	packets: u64,
	lost: u64,
}

impl Flow {
	/// Between 0 and 1
	pub fn lost_share(&self) -> f64 {
		find_share(self.lost, self.packets)
	}
}

impl AddAssign for Flow {
	fn add_assign(&mut self, other: Self) {
		self.bits += other.bits;
		self.packets += other.packets;
		self.lost += other.lost;
	}
}

/// One sound, or the pictures of one camera or screen
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Passage {
	/// In a second
	pub bits: f64,
	/// How much of a sound that arrived had to be made up, between 0 and 1
	pub gaps: Option<f64>,
	/// Of the largest pictures, where 0 is none at all
	pub width: u32,
	pub height: u32,
	pub pictures_per_second: f64,
	/// What keeps the pictures that the user sends from being better
	pub limit: Limit,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Reading {
	/// The time to the voice server and back in milliseconds, once it is known
	pub delay: Option<f64>,
	pub sent: Flow,
	pub received: Flow,
	/// By what the media library calls each track
	pub passages: HashMap<String, Passage>,
}

/// What something counted since it began
#[derive(Clone, Copy, Default)]
struct Counts {
	bytes: u64,
	packets: u64,
	lost: u64,
	samples: u64,
	gaps: u64,
}

impl Counts {
	fn since(self, before: Self) -> Self {
		Self {
			bytes: self.bytes.saturating_sub(before.bytes),
			packets: self.packets.saturating_sub(before.packets),
			lost: self.lost.saturating_sub(before.lost),
			samples: self.samples.saturating_sub(before.samples),
			gaps: self.gaps.saturating_sub(before.gaps),
		}
	}
}

pub struct Meter {
	counts: HashMap<String, Counts>,
	read_at: Instant,
}

impl Meter {
	pub fn new(now: Instant) -> Self {
		Self { counts: HashMap::new(), read_at: now }
	}

	/// The stats of each side of the connection, which may name things alike. The side that sends comes first
	pub fn read(&mut self, sides: &[Vec<RtcStats>], now: Instant) -> Reading {
		let before = std::mem::take(&mut self.counts);
		let seconds = now.duration_since(std::mem::replace(&mut self.read_at, now)).as_secs_f64();
		let mut reading = Reading::default();
		for (side, stats) in sides.iter().enumerate() {
			let mut count = |id: &str, counts: Counts| {
				let name = format!("{side} {id}");
				let added = counts.since(before.get(&name).copied().unwrap_or_default());
				self.counts.insert(name, counts);
				(added, added.bytes as f64 * 8.0 / seconds)
			};
			let sources: HashMap<&str, &str> = stats.iter().filter_map(|stat| match stat {
				RtcStats::MediaSource(source) => Some((source.rtc.id.as_str(), source.source.track_identifier.as_str())),
				_ => None,
			}).collect();
			let is_used = |pair: &str| stats.iter().any(|stat| {
				matches!(stat, RtcStats::Transport(way) if way.transport.selected_candidate_pair_id == pair)
			});
			for stat in stats {
				match stat {
					RtcStats::Transport(way) => {
						let counts = |bytes| Counts { bytes, ..Counts::default() };
						reading.sent.bits += count("sent", counts(way.transport.bytes_sent)).1;
						reading.received.bits += count("received", counts(way.transport.bytes_received)).1;
					}
					RtcStats::CandidatePair(pair) if is_used(&pair.rtc.id) => {
						let delay = pair.candidate_pair.current_round_trip_time * 1000.0;
						reading.delay = reading.delay.or((pair.candidate_pair.responses_received > 0).then_some(delay));
					}
					RtcStats::InboundRtp(it) => {
						let lost = it.received.packets_lost.try_into().unwrap_or(0);
						let (added, bits) = count(&it.rtc.id, Counts {
							bytes: it.inbound.bytes_received,
							packets: it.received.packets_received + lost,
							lost,
							samples: it.inbound.total_samples_received,
							gaps: it.inbound.concealed_samples.saturating_sub(it.inbound.silent_concealed_samples),
						});
						reading.received += Flow { bits: 0.0, packets: added.packets, lost: added.lost };
						reading.passages.insert(it.inbound.track_identifier.clone(), Passage {
							bits,
							gaps: (it.stream.kind == "audio").then(|| find_share(added.gaps, added.samples)),
							width: it.inbound.frame_width,
							height: it.inbound.frame_height,
							pictures_per_second: it.inbound.frames_per_second,
							limit: Limit::None,
						});
					}
					// Each size of a camera is one of its own
					RtcStats::OutboundRtp(it) => {
						let (added, bits) = count(&it.rtc.id, Counts {
							bytes: it.sent.bytes_sent, packets: it.sent.packets_sent, ..Counts::default()
						});
						reading.sent += Flow { bits: 0.0, packets: added.packets, lost: 0 };
						let Some(track) = sources.get(it.outbound.media_source_id.as_str()) else { continue };
						let passage = reading.passages.entry((*track).to_owned()).or_default();
						passage.bits += bits;
						if it.outbound.frames_per_second > 0.0 && it.outbound.frame_width > passage.width {
							(passage.width, passage.height) = (it.outbound.frame_width, it.outbound.frame_height);
							passage.pictures_per_second = it.outbound.frames_per_second;
							passage.limit = it.outbound.quality_limitation_reason;
						}
					}
					RtcStats::RemoteInboundRtp(it) => {
						let lost = it.received.packets_lost.try_into().unwrap_or(0);
						let (added, _) = count(&it.rtc.id, Counts { lost, ..Counts::default() });
						reading.sent += Flow { bits: 0.0, packets: 0, lost: added.lost };
					}
					_ => {}
				}
			}
		}
		reading
	}
}
