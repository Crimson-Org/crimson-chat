//! The spelling dictionaries that the computer lacks, each a file of rules and one of words

use std::path::Path;

use serde_json::json;
use tokio::task;

use crate::{events::EventSink, web::{fetch, web}};

/// Keeps both files only once both are here, and first the rules, since Enchant takes the words for a whole dictionary
async fn keep(address: &str, folder: &Path, language: &str) -> Result<(), String> {
	let web = web()?;
	let rules = fetch(web.get(format!("{address}.aff"))).await?;
	let words = fetch(web.get(format!("{address}.dic"))).await?;
	let (folder, language) = (folder.to_owned(), language.to_owned());
	let write = move || {
		std::fs::create_dir_all(&folder).map_err(|error| error.to_string())?;
		for (ending, bytes) in [("aff", rules), ("dic", words)] {
			glib::file_set_contents(folder.join(format!("{language}.{ending}")), &bytes).map_err(|error| error.to_string())?;
		}
		Ok(())
	};

	task::spawn_blocking(write).await.map_err(|error| error.to_string())?
}

/// Says in a "dictionary" event whether the folder now holds the dictionary of the language
pub async fn load(language: String, address: String, folder: String, events: EventSink) {
	let kept = keep(&address, Path::new(&folder), &language).await;

	if let Err(error) = &kept {
		events.log(&format!("the dictionary of {language} could not be loaded: {error}"));
	}
	events.send(json!({"event": "dictionary", "language": language, "is-loaded": kept.is_ok()}));
}
