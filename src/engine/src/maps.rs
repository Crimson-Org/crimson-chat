//! Maps of OpenStreetMap, in square tiles. Its rules ask that an app keeps each tile for a week, and then asks only
//! whether it changed

use std::time::{Duration, SystemTime, UNIX_EPOCH};

use matrix_sdk::{
	Client,
	media::{MediaFormat, MediaRequestParameters, store::IgnoreMediaRetentionPolicy},
	reqwest::{Error, StatusCode, header::{ETAG, IF_NONE_MATCH}},
	ruma::{OwnedMxcUri, events::room::MediaSource},
};

use crate::web::web;

/// The tile that a request such as "map:14/9015/4818" names by its level, column and row
pub fn read_tile(request: &str) -> Option<&str> {
	request.strip_prefix("map:")
}

/// A tile in the store of the pictures, which is encrypted and drops what nobody looked at for long
struct Kept {
	/// In seconds since 1970
	time: u64,
	/// The server's name for this version of the tile, or empty
	version: String,
	picture: Vec<u8>,
}

impl Kept {
	fn read(bytes: &[u8]) -> Option<Self> {
		let end = bytes.iter().position(|byte| *byte == b'\n')?;
		let (time, version) = str::from_utf8(&bytes[..end]).ok()?.split_once(' ')?;

		Some(Self { time: time.parse().ok()?, version: version.to_owned(), picture: bytes[end + 1..].to_vec() })
	}

	fn write(&self) -> Vec<u8> {
		let mut bytes = format!("{} {}\n", self.time, self.version).into_bytes();

		bytes.extend(&self.picture);
		bytes
	}

	fn is_fresh(&self, now: u64) -> bool {
		const WEEK: u64 = 7 * 24 * 60 * 60;

		now.saturating_sub(self.time) < WEEK
	}
}

/// Asks for the tile, or gives the kept one a new time when it is still the newest
async fn fetch(tile: &str, kept: Option<&Kept>, now: u64) -> Result<Kept, String> {
	let mut request = web()?.get(format!("https://tile.openstreetmap.org/{tile}.png"));
	if let Some(kept) = kept.filter(|kept| !kept.version.is_empty()) {
		request = request.header(IF_NONE_MATCH, &kept.version);
	}
	// An error names the address it came from, which tells the place
	let describe = |error: Error| error.without_url().to_string();
	let answer = request.send().await.map_err(describe)?;
	let status = answer.status();
	if let Some(kept) = kept.filter(|_| status == StatusCode::NOT_MODIFIED) {
		return Ok(Kept { time: now, version: kept.version.clone(), picture: kept.picture.clone() });
	}
	if !status.is_success() {
		return Err(format!("the map answered {status}"));
	}
	let version = answer.headers().get(ETAG).and_then(|version| version.to_str().ok()).unwrap_or_default().to_owned();
	let picture = answer.bytes().await.map_err(describe)?.to_vec();

	Ok(Kept { time: now, version, picture })
}

/// The picture of the tile. An old one does while the map cannot be reached
pub async fn load(client: &Client, tile: &str) -> Result<Vec<u8>, String> {
	let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or(Duration::ZERO).as_secs();
	let address = OwnedMxcUri::from(format!("mxc://tile.openstreetmap.org/{}", tile.replace('/', "-")));
	let place = MediaRequestParameters { source: MediaSource::Plain(address), format: MediaFormat::File };
	let store = client.media_store();
	let found = store.lock().await.map_err(|error| error.to_string())?.get_media_content(&place).await;
	let kept = found.map_err(|error| error.to_string())?.and_then(|bytes| Kept::read(&bytes));
	if let Some(kept) = kept.as_ref().filter(|kept| kept.is_fresh(now)) {
		return Ok(kept.picture.clone());
	}
	let tile = match (fetch(tile, kept.as_ref(), now).await, kept) {
		(Err(_), Some(old)) => return Ok(old.picture),
		(fetched, _) => fetched?,
	};
	let guard = store.lock().await.map_err(|error| error.to_string())?;
	let written = guard.add_media_content(&place, tile.write(), IgnoreMediaRetentionPolicy::No).await;

	written.map_err(|error| error.to_string()).map(|()| tile.picture)
}
