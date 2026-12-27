//! Places that people share

use matrix_sdk::{BeaconError, Room, ruma::{
	EventId,
	events::{
		location::AssetType,
		room::message::{LocationMessageEventContent, MessageType, RoomMessageEventContent},
	},
}};
use serde::Deserialize;

use crate::{events::EventSink, sending::find_block, texts::gettext, timeline::relate};

/// A place on the earth, in degrees
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Coordinates {
	pub latitude: f64,
	pub longitude: f64,
}

impl Coordinates {
	/// Reads an address such as "geo:59.33,18.07;u=35"
	pub fn read(address: &str) -> Option<Self> {
		let mut numbers = address.strip_prefix("geo:")?.split(';').next()?.split(',').map(str::parse::<f64>);
		let (latitude, longitude) = (numbers.next()?.ok()?, numbers.next()?.ok()?);
		let is_on_earth = (-90.0..=90.0).contains(&latitude) && (-180.0..=180.0).contains(&longitude);

		is_on_earth.then_some(Self { latitude, longitude })
	}

	/// The web page with a map of the place
	pub fn link(self) -> String {
		const CLOSENESS: u8 = 16;
		let Self { latitude, longitude } = self;

		format!("https://www.openstreetmap.org/?mlat={latitude}&mlon={longitude}#map={CLOSENESS}/{latitude}/{longitude}")
	}
}

/// What the sender wrote about the place, or empty. Most apps only write its address there, which says nothing
pub fn read_words(location: &LocationMessageEventContent) -> String {
	let description = location.location.as_ref().and_then(|place| place.description.clone());
	let words = description.unwrap_or_else(|| location.plain_text_representation().to_owned());

	if words.contains("geo:") { String::new() } else { words }
}

pub fn name(location: &LocationMessageEventContent) -> String {
	let words = read_words(location);

	if words.is_empty() { gettext("Location") } else { words }
}

/// Ends the user's live share, which the device that sends it hears of and stops too
pub async fn stop_sharing(room: Room, events: EventSink) {
	match room.stop_live_location_share().await {
		Ok(_) | Err(BeaconError::NotLive) => {}
		Err(error) => {
			events.notice_failure(gettext("Your location is still shared.\nCheck your connection and try again."), error);
		}
	}
}

/// A place to send, which the user picked on the map
#[derive(Debug, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub struct NewPlace {
	pub room: String,
	/// The first message of the thread it goes to, or empty
	thread: String,
	latitude: f64,
	longitude: f64,
}

pub async fn send(room: Room, place: NewPlace, events: EventSink) {
	let address = format!("geo:{:.6},{:.6}", place.latitude, place.longitude);
	// Apps that know no places show this text
	let text = format!("Location {address}");
	let location = LocationMessageEventContent::new(text, address).with_asset_type(AssetType::Pin);
	let mut content = RoomMessageEventContent::new(MessageType::Location(location));

	content.relates_to = relate(EventId::parse(&place.thread).ok().as_ref(), None);
	if let Some(block) = find_block(&room, &events).await {
		return events.notice(block);
	}
	if let Err(error) = room.send_queue().send(content.into()).await {
		events.notice_failure(gettext("The location could not be sent."), error);
	}
}
