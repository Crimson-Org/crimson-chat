//! The saved sign in: which server, the tokens, and the passphrase of the local store, in one file only this user
//! may read. The store itself sits beside it, so signing out removes both.

use std::{
	fs,
	io::Write,
	os::unix::fs::OpenOptionsExt,
	path::{Path, PathBuf},
};

use matrix_sdk::{
	AuthSession, Client, authentication::matrix::MatrixSession, authentication::oauth::OAuthSession,
};
use rand::{Rng, distributions::Alphanumeric};
use serde::{Deserialize, Serialize, de::DeserializeOwned};

#[derive(Serialize, Deserialize)]
pub enum SavedTokens {
	Matrix(MatrixSession),
	OAuth(OAuthSession),
}

#[derive(Serialize, Deserialize)]
pub struct SavedSession {
	pub homeserver: String,
	pub store_passphrase: String,
	pub tokens: SavedTokens,
}

/// The room keys of an account whose session the server ended, which wait in a file under this passphrase for the next
/// sign in of the same user
#[derive(Serialize, Deserialize)]
pub struct KeptKeys {
	pub user: String,
	pub passphrase: String,
}

#[derive(Clone)]
pub struct SessionFiles {
	folder: PathBuf,
}

fn ignore_missing(result: std::io::Result<()>) -> std::io::Result<()> {
	match result {
		Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(()),
		other => other,
	}
}

impl SessionFiles {
	const SESSION_FILE: &str = "session.json";
	const STORE_FOLDER: &str = "store";
	const KEPT_KEYS_FILE: &str = "kept-keys.json";
	const KEPT_KEYS_EXPORT: &str = "kept-keys.txt";
	const PRIVATE_FILE_MODE: u32 = 0o600;
	const PASSPHRASE_LENGTH: usize = 32;

	pub fn new(folder: &Path) -> Self {
		Self { folder: folder.to_path_buf() }
	}

	pub fn store_folder(&self) -> PathBuf {
		self.folder.join(Self::STORE_FOLDER)
	}

	pub fn new_passphrase() -> String {
		rand::thread_rng().sample_iter(&Alphanumeric).take(Self::PASSPHRASE_LENGTH).map(char::from).collect()
	}

	/// No file means no account, while a file that cannot be read is an error to show
	pub fn load(&self) -> std::io::Result<Option<SavedSession>> {
		self.read(Self::SESSION_FILE)
	}

	pub fn save(&self, session: &SavedSession) -> std::io::Result<()> {
		self.write(Self::SESSION_FILE, session)
	}

	/// Where the room keys of KeptKeys are
	pub fn kept_keys_export(&self) -> PathBuf {
		self.folder.join(Self::KEPT_KEYS_EXPORT)
	}

	pub fn load_kept_keys(&self) -> std::io::Result<Option<KeptKeys>> {
		self.read(Self::KEPT_KEYS_FILE)
	}

	pub fn save_kept_keys(&self, keys: &KeptKeys) -> std::io::Result<()> {
		self.write(Self::KEPT_KEYS_FILE, keys)
	}

	pub fn forget_kept_keys(&self) -> std::io::Result<()> {
		ignore_missing(fs::remove_file(self.folder.join(Self::KEPT_KEYS_FILE)))?;
		ignore_missing(fs::remove_file(self.kept_keys_export()))
	}

	fn read<T: DeserializeOwned>(&self, name: &str) -> std::io::Result<Option<T>> {
		let text = match fs::read_to_string(self.folder.join(name)) {
			Ok(text) => text,
			Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(None),
			Err(error) => return Err(error),
		};
		Ok(Some(serde_json::from_str(&text)?))
	}

	fn write(&self, name: &str, content: &impl Serialize) -> std::io::Result<()> {
		let text = serde_json::to_string(content)?;
		let path = self.folder.join(name);
		let partial = path.with_extension("json.new");
		fs::create_dir_all(&self.folder)?;
		let mut file = fs::OpenOptions::new()
			.write(true)
			.create(true)
			.truncate(true)
			.mode(Self::PRIVATE_FILE_MODE)
			.open(&partial)?;
		file.write_all(text.as_bytes())?;
		file.sync_all()?;
		fs::rename(partial, path)
	}

	/// Keeps the newest tokens, since the server may replace them at any time
	pub fn save_from_client(&self, client: &Client, store_passphrase: &str) -> std::io::Result<()> {
		let tokens = match client.session() {
			Some(AuthSession::Matrix(session)) => SavedTokens::Matrix(session),
			Some(AuthSession::OAuth(session)) => SavedTokens::OAuth(*session),
			_ => return Err(std::io::Error::other("the client has no session")),
		};
		self.save(&SavedSession {
			homeserver: client.homeserver().to_string(),
			store_passphrase: store_passphrase.to_owned(),
			tokens,
		})
	}

	pub fn forget(&self) -> std::io::Result<()> {
		ignore_missing(fs::remove_file(self.folder.join(Self::SESSION_FILE)))?;
		ignore_missing(fs::remove_dir_all(self.store_folder()))
	}
}
