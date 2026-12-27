//! GIFs of KLIPY. Its rules let nobody keep or pass on a copy, so a message holds only the address of a GIF, and each app
//! that shows it asks KLIPY itself

use std::time::Duration;

use matrix_sdk::reqwest::{Url, header::CONTENT_TYPE};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

use crate::{events::EventSink, web::{fetch, web}};

const KEY: Option<&str> = option_env!("KLIPY_KEY");

/// Whether this build can search for GIFs
#[unsafe(no_mangle)]
pub extern "C" fn gifs_are_offered() -> glib::ffi::gboolean {
	KEY.is_some().into()
}

/// Whether the text is the address of a GIF and nothing else
pub fn is_gif(text: &str) -> bool {
	const HOSTS: [&str; 3] = ["static.klipy.com", "static1.klipy.com", "static2.klipy.com"];
	let is_whole = text.starts_with("https://") && !text.contains(char::is_whitespace);

	is_whole && Url::parse(text).is_ok_and(|address| address.host_str().is_some_and(|host| HOSTS.contains(&host)))
}

pub async fn load(address: &str) -> Result<Vec<u8>, String> {
	fetch(web()?.get(address)).await
}

fn name_endpoint(path: &str) -> String {
	format!("https://api.klipy.com/api/v1/{}/gifs/{path}", KEY.unwrap_or_default())
}

/// What the app hands back to send a GIF
#[derive(Deserialize, Serialize)]
pub struct Code {
	pub address: String,
	slug: String,
}

fn describe(gif: &Value) -> Option<Value> {
	let find_address = |size: &str| gif["file"][size]["webp"]["url"].as_str().filter(|address| is_gif(address));
	let code = Code { address: find_address("hd")?.to_owned(), slug: gif["slug"].as_str()?.to_owned() };

	Some(json!({"code": serde_json::to_string(&code).ok()?, "name": gif["title"].as_str().unwrap_or_default(),
		"picture": find_address("sm")?, "whole": code.address, "is-adding": false}))
}

async fn ask(text: &str, page: i64) -> Result<Value, String> {
	const PAGE_LENGTH: &str = "24";
	let number = page.to_string();
	let mut choices = vec![("page", number.as_str()), ("per_page", PAGE_LENGTH), ("format_filter", "webp")];
	if !text.is_empty() {
		choices.push(("q", text));
	}
	let endpoint = name_endpoint(if text.is_empty() { "trending" } else { "search" });
	let address = Url::parse_with_params(&endpoint, choices).map_err(|error| error.to_string())?;
	let answer = fetch(web()?.get(address)).await?;

	serde_json::from_slice(&answer).map_err(|error| error.to_string())
}

/// Sends a page of what the text finds, or of the popular ones for no text, in the order that KLIPY gave them, in a "gifs"
/// event
pub async fn find(text: String, page: i64, events: EventSink) {
	const TYPING_PAUSE: Duration = Duration::from_millis(300);
	if !text.is_empty() && page == 1 {
		tokio::time::sleep(TYPING_PAUSE).await;
	}
	let answer = ask(&text, page).await;
	let is_lost = answer.is_err();
	let found = answer.unwrap_or_else(|error| {
		events.log(&format!("no GIFs came: {error}"));
		Value::Null
	});
	let gifs: Vec<Value> = found["data"]["data"].as_array().into_iter().flatten().filter_map(describe).collect();

	events.send(json!({"event": "gifs", "text": text, "page": page, "gifs": gifs, "is-lost": is_lost,
		"has-more": found["data"]["has_next"] == true}));
}

async fn tell_sent(code: Code, text: String) -> Result<Vec<u8>, String> {
	let endpoint = name_endpoint(&format!("share/{}", code.slug));
	let body = json!({"q": text}).to_string();

	fetch(web()?.post(endpoint).header(CONTENT_TYPE, "application/json").body(body)).await
}

/// Tells KLIPY which GIF went out for the search, and nothing about the user, so it can rank them
pub async fn count_sent(code: Code, text: String, events: EventSink) {
	if let Err(error) = tell_sent(code, text).await {
		events.log(&format!("KLIPY did not count a GIF: {error}"));
	}
}
