//! What this device remembers for the account from one start to the next, beside all that the library keeps

use std::sync::LazyLock;

use matrix_sdk::Client;
use serde::{Serialize, de::DeserializeOwned};
use tokio::sync::{Mutex, watch};

pub struct Kept<T: 'static> {
	key: &'static [u8],
	value: LazyLock<watch::Sender<T>>,
	/// Whether the value is the kept one. Held while the value changes, so no change undoes another
	is_loaded: Mutex<bool>,
}

impl<T: Clone + Default + DeserializeOwned + Serialize> Kept<T> {
	pub const fn new(key: &'static [u8]) -> Self {
		Self { key, value: LazyLock::new(Default::default), is_loaded: Mutex::const_new(false) }
	}

	pub fn get(&self) -> T {
		self.value.borrow().clone()
	}

	pub fn follow(&self) -> watch::Receiver<T> {
		self.value.subscribe()
	}

	pub async fn load(&self, client: &Client) -> matrix_sdk::Result<()> {
		let mut is_loaded = self.is_loaded.lock().await;

		// Nothing stays of the account before
		*is_loaded = false;
		self.value.send_replace(T::default());
		self.read(client).await?;
		*is_loaded = true;
		Ok(())
	}

	async fn read(&self, client: &Client) -> matrix_sdk::Result<()> {
		let kept = client.state_store().get_custom_value(self.key).await?;

		self.value.send_replace(kept.map(|kept| serde_json::from_slice(&kept)).transpose()?.unwrap_or_default());
		Ok(())
	}

	/// Everyone who follows the value hears it, also when the change left it as it was
	pub async fn change<R>(&self, client: &Client, change: impl FnOnce(&mut T) -> R) -> matrix_sdk::Result<R> {
		let mut is_loaded = self.is_loaded.lock().await;
		if !*is_loaded {
			self.read(client).await?;
			*is_loaded = true;
		}
		let mut value = self.get();

		let answer = change(&mut value);
		client.state_store().set_custom_value_no_read(self.key, serde_json::to_vec(&value)?).await?;
		self.value.send_replace(value);
		Ok(answer)
	}
}
