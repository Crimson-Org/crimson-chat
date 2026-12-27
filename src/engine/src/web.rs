//! What the app reads from other services than the user's Matrix server

use std::{sync::LazyLock, time::Duration};

use matrix_sdk::reqwest::{Client, Error, RequestBuilder, redirect::Policy};

/// It follows no redirects, so an address in a message leads to no other server
static WEB: LazyLock<Result<Client, Error>> = LazyLock::new(|| {
	// OpenStreetMap serves only apps that name themselves and say where to reach their makers
	const USER_AGENT: &str = "CrimsonChat/1.0 (+https://github.com/Crimson-Org/crimson-chat)";
	const LONGEST_SILENCE: Duration = Duration::from_secs(30);
	let client = Client::builder().user_agent(USER_AGENT).redirect(Policy::none());

	client.connect_timeout(LONGEST_SILENCE).read_timeout(LONGEST_SILENCE).build()
});

pub fn web() -> Result<&'static Client, String> {
	WEB.as_ref().map_err(Error::to_string)
}

pub async fn fetch(request: RequestBuilder) -> Result<Vec<u8>, String> {
	let read = async { request.send().await?.error_for_status()?.bytes().await };

	// An error names the address it came from, which can hold a key or tell what the user looks at
	read.await.map(|bytes| bytes.to_vec()).map_err(|error| error.without_url().to_string())
}
