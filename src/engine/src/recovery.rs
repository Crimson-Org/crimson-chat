//! Key recovery, kept out of sight: an account without it gets it at once, with its key in the system keyring, and
//! a new device on the same computer opens the history with that key by itself. Only a device whose keyring holds
//! no fitting key asks the user for it, and a user who lost it starts over with a new one.

use std::{future::ready, sync::Arc, time::Duration};

use futures_util::StreamExt;
use matrix_sdk::{
	Client,
	config::RequestConfig,
	encryption::{
		CrossSigningResetAuthType, VerificationState,
		recovery::{RecoveryError, RecoveryState},
		secret_storage::SecretStorageError,
	},
};
use matrix_sdk::ruma::{
	api::client::account::whoami,
	events::{
		GlobalAccountDataEventType, RawExt,
		secret::request::SecretName,
		secret_storage::{
			key::SecretStorageKeyEventContent, secret::AesHmacSha2EncryptedData as EncryptedSecret,
		},
	},
	serde::Raw,
};
use matrix_sdk_crypto::secret_storage::{AesHmacSha2EncryptedData, DecodeError, SecretStorageKey};
use serde_json::{Value, json};
use tokio::sync::{Mutex, oneshot};

use crate::{confirmation, events::EventSink, patience::Patience, texts::{gettext, marked}};

/// Held while recovery changes, which must never stop halfway
pub type Setup = Arc<Mutex<()>>;

/// The recovery key of each account, in the keyring under the user ID
struct KeyringEntry {
	user: String,
}

impl KeyringEntry {
	const APPLICATION: &str = "crimson-chat";

	fn for_client(client: &Client) -> Option<Self> {
		client.user_id().map(|user| Self { user: user.to_string() })
	}

	fn attributes(&self) -> [(&str, &str); 2] {
		[("application", Self::APPLICATION), ("matrix-user", self.user.as_str())]
	}

	async fn save(&self, key: &str) -> oo7::Result<()> {
		let label = format!("Crimson Chat recovery key for {}", self.user);

		open_keyring().await?.create_item(&label, &self.attributes(), key, true).await
	}

	async fn load(&self) -> oo7::Result<Option<String>> {
		let keyring = open_keyring().await?;
		let Some(item) = keyring.search_items(&self.attributes()).await?.into_iter().next() else {
			return Ok(None);
		};

		Ok(item.secret().await?.as_str().map(str::to_owned))
	}
}

/// A keyring that is still locked, such as after a sign in to the desktop without a password, asks the user to open it
async fn open_keyring() -> oo7::Result<oo7::Keyring> {
	let keyring = oo7::Keyring::new().await?;
	keyring.unlock().await?;
	Ok(keyring)
}

fn send_state(events: &EventSink, state: RecoveryState) {
	let name = match state {
		RecoveryState::Unknown => return,
		RecoveryState::Enabled => "enabled",
		RecoveryState::Disabled => "disabled",
		RecoveryState::Incomplete => "incomplete",
	};
	events.send(json!({"event": "recovery", "state": name}));
}

/// How a try to set recovery up ended
#[derive(Clone, Copy, PartialEq)]
enum Outcome {
	Done,
	/// What stands in the way may pass, such as no connection
	Later,
	/// Another device has yet to confirm this one or to share the backup
	Unconfirmed,
	/// Only the user can go on, and asking the keyring again would ask them for its password again
	Stuck,
}

/// Whether this device holds the keys of the account's identity, which prove its devices and the people the user confirmed
pub async fn has_identity(client: &Client) -> bool {
	client.encryption().cross_signing_status().await.is_some_and(|status| status.is_complete())
}

/// The key goes to the keyring before the server uses it, so a key the keyring cannot keep is never made
/// Each try uses the same key, since the server may have taken it without its answer coming back
/// Where recovery is on already, the key takes the place of the old one, and nothing is lost
async fn set_key(client: &Client, key: &SecretStorageKey, events: &EventSink) -> Outcome {
	let Some(entry) = KeyringEntry::for_client(client) else { return Outcome::Stuck };

	// The account's identity lives on another device, which must turn recovery on itself or confirm this one
	if !has_identity(client).await {
		events.log("recovery stays off, since this device lacks the account's identity");
		return Outcome::Unconfirmed;
	}
	if let Err(error) = entry.save(&key.to_base58()).await {
		events.log(&format!("recovery stays off, since the keyring could not keep its key: {error}"));
		return Outcome::Stuck;
	}
	let recovery = client.encryption().recovery();
	let result = match recovery.state() {
		RecoveryState::Enabled => recovery.reset_key().with_key(key).await,
		_ => recovery.enable().with_key(key).await,
	};
	if let Err(error) = result {
		events.log(&format!("recovery could not be turned on: {error}"));
		return if matches!(error, RecoveryError::BackupExistsOnServer) { Outcome::Unconfirmed } else { Outcome::Later };
	}
	Outcome::Done
}

/// Opens the history with the key the keyring holds for this account
async fn recover_from_keyring(client: &Client, events: &EventSink, setup: &Setup) -> Outcome {
	let Some(entry) = KeyringEntry::for_client(client) else { return Outcome::Stuck };
	let _lock = setup.lock().await;
	if client.encryption().recovery().state() != RecoveryState::Incomplete {
		return Outcome::Done;
	}
	let key = match entry.load().await {
		Ok(Some(key)) => key,
		Ok(None) => return Outcome::Stuck,
		Err(error) => {
			events.log(&format!("the keyring could not be read: {error}"));
			return Outcome::Stuck;
		}
	};

	match recover_with_key(client, &key, events).await {
		Ok(()) => Outcome::Done,
		Err(failure) => {
			log_failure(events, &failure);
			if matches!(failure, UnlockFailure::Other(_)) { Outcome::Later } else { Outcome::Stuck }
		}
	}
}

/// Changes recovery in a task of its own that holds the setup lock, so stopping the account waits for it rather
/// than cutting it off between the server's new key and the secrets it guards, which would leave a key that opens
/// nothing
async fn run_whole<T: Send + 'static>(setup: &Setup, events: &EventSink, change: impl Future<Output = T> + Send + 'static)
	-> Option<T> {
	let lock = setup.clone().lock_owned().await;
	let task = tokio::spawn(async move {
		let result = change.await;
		drop(lock);
		result
	});

	task.await.inspect_err(|error| events.log(&format!("the change of recovery stopped: {error}"))).ok()
}

async fn enable(client: &Client, key: &Arc<SecretStorageKey>, events: &EventSink, setup: &Setup) -> Outcome {
	let (task_client, task_key, task_events) = (client.clone(), key.clone(), events.clone());
	let outcome = run_whole(setup, events, async move {
		// A start over that held the lock until now has turned it on with a key of its own
		if task_client.encryption().recovery().state() != RecoveryState::Disabled {
			return Outcome::Done;
		}
		set_key(&task_client, &task_key, &task_events).await
	});

	outcome.await.unwrap_or(Outcome::Later)
}

/// Whether nobody trusts this device before the user acts, so it may not write in encrypted chats
struct Distrust {
	events: EventSink,
	is_unconfirmed: bool,
	needs_user: bool,
	sent: bool,
}

impl Distrust {
	fn tell(&mut self) {
		let must_confirm = self.is_unconfirmed && self.needs_user;
		if self.sent != must_confirm {
			self.events.send(json!({"event": "distrust", "must-confirm": must_confirm}));
			self.sent = must_confirm;
		}
	}
}

/// A chat opens only once it knows, for each locked message in it, whether the server holds a key backup. The SDK keeps the
/// answer, so with one from the start such a chat opens without a connection too
pub async fn find_backup(client: Client, events: EventSink) {
	let mut patience = Patience::new();

	while let Err(error) = client.encryption().backups().exists_on_server().await {
		events.log(&format!("it is not known yet whether a key backup exists: {error}"));
		patience.wait().await;
	}
}

/// Reports each recovery state, and acts on the two that need it until recovery is on, so the user never has to
pub async fn follow_recovery(client: Client, events: EventSink, setup: Setup) {
	const LONGEST_WAIT: Duration = Duration::from_secs(600);
	let recovery = client.encryption().recovery();
	// The stream starts with the current state, and repeats a state whenever the SDK checks it again
	let mut states = recovery.state_stream();
	let key = Arc::new(SecretStorageKey::new());
	let mut last = RecoveryState::Unknown;
	let mut patience = Patience::up_to(LONGEST_WAIT);
	let mut outcome = Outcome::Done;
	let mut confirmations = client.encryption().verification_state();
	let mut distrust = Distrust { events: events.clone(), is_unconfirmed: false, needs_user: false, sent: false };

	loop {
		let is_new = tokio::select! {
			state = states.next() => match state {
				None => return,
				Some(state) if state == last => continue,
				Some(state) => {
					last = state;
					patience = Patience::up_to(LONGEST_WAIT);
					true
				}
			},
			Some(state) = confirmations.next() => {
				distrust.is_unconfirmed = state == VerificationState::Unverified;
				distrust.tell();
				continue;
			}
			() = patience.wait(), if matches!(outcome, Outcome::Later | Outcome::Unconfirmed) => false,
		};
		if is_new && last != RecoveryState::Incomplete {
			send_state(&events, last);
		}
		outcome = match last {
			RecoveryState::Disabled => enable(&client, &key, &events, &setup).await,
			RecoveryState::Incomplete => recover_from_keyring(&client, &events, &setup).await,
			_ => Outcome::Done,
		};
		// The user hears of a locked history only when the keyring does not open it, or no key does
		let is_locked = match last {
			RecoveryState::Incomplete => outcome != Outcome::Done,
			_ => outcome == Outcome::Unconfirmed,
		};
		if is_new && is_locked {
			send_state(&events, RecoveryState::Incomplete);
		}
		distrust.needs_user = matches!(outcome, Outcome::Unconfirmed | Outcome::Stuck);
		distrust.tell();
	}
}

/// Why a key did not open the history, which decides the advice the user gets
#[derive(Debug)]
enum UnlockFailure {
	WrongKey,
	Mistyped,
	/// Something else than a key, such as the password of the account
	NotAKey,
	/// The account names no key that can be read, such as after an app turned recovery off
	NoKey,
	/// Anything else, such as no connection, with the detail for the log
	Other(String),
}

impl UnlockFailure {
	/// Why the typed text did not work as a key
	fn from_recovery(error: &RecoveryError, typed: &str) -> Self {
		match error {
			RecoveryError::SecretStorage(SecretStorageError::SecretStorageKey(error)) => Self::from_decode(error, typed),
			RecoveryError::SecretStorage(SecretStorageError::MissingKeyInfo { .. } | SecretStorageError::Json(_)) => {
				Self::NoKey
			}
			error => Self::Other(error.to_string()),
		}
	}

	fn from_decode(error: &DecodeError, typed: &str) -> Self {
		/// Every key starts with the same two bytes, which its text shows as these letters
		const KEY_START: &str = "Es";

		match error {
			_ if !typed.starts_with(KEY_START) => Self::NotAKey,
			DecodeError::Mac(_) => Self::WrongKey,
			_ => Self::Mistyped,
		}
	}

	fn message(&self) -> String {
		match self {
			Self::WrongKey => gettext("This is not the recovery key of this account.\nIf you made a newer key, use that one."),
			Self::Mistyped => gettext("This key has a typo.\nA whole key has 12 groups of four characters."),
			Self::NotAKey => gettext("This is not your recovery key or phrase.\nA key has 12 groups of four characters.\nYour password does not work here."),
			Self::NoKey => gettext("This account has no recovery key.\nChoose \"Lost Your Key?\" to make one."),
			Self::Other(_) => gettext(UNREACHABLE),
		}
	}
}

const UNREACHABLE: &str = marked("Could not reach the server.\nTry again in a moment.");
const KEYRING_CLOSED: &str = marked("The system keyring did not open.\nOpen it and try again.");

/// Asks once whether the server answers, since the SDK tries its own requests several times
async fn ask_server(client: &Client, events: &EventSink) -> Result<(), String> {
	const LONGEST_WAIT: Duration = Duration::from_secs(10);
	let hurried = RequestConfig::new().timeout(LONGEST_WAIT).disable_retry();
	let answer = client.send(whoami::v3::Request::new()).with_request_config(hurried).await;

	answer.map(drop).map_err(|error| events.plain(gettext(UNREACHABLE), error))
}

/// The key the keyring holds, when the server says that it works. Another device may have replaced it, and one that
/// never reached the server opens nothing
async fn find_working_key(client: &Client, events: &EventSink) -> Result<Option<String>, String> {
	ask_server(client, events).await?;
	let encryption = client.encryption();
	let Some(entry) = KeyringEntry::for_client(client) else { return Ok(None) };
	let key = entry.load().await.unwrap_or_else(|error| {
		events.log(&format!("the keyring could not be read: {error}"));
		None
	});
	let Some(key) = key.filter(|_| encryption.recovery().state() == RecoveryState::Enabled) else { return Ok(None) };

	match encryption.secret_storage().open_secret_store(&key).await {
		Ok(_) => Ok(Some(key)),
		Err(error) => match UnlockFailure::from_recovery(&RecoveryError::SecretStorage(error), &key) {
			UnlockFailure::Other(detail) => Err(events.plain(gettext(UNREACHABLE), detail)),
			_ => Ok(None),
		},
	}
}

/// Sends the key the keyring holds for this account, or an empty one when it holds none that works, so the user can
/// write it down for a new computer
pub async fn send_key(client: Client, setup: Setup, events: EventSink) {
	let _lock = setup.lock().await;

	match find_working_key(&client, &events).await {
		Ok(key) => events.send(json!({"event": "recovery-key", "key": key.unwrap_or_default()})),
		Err(message) => events.notice(message),
	}
}

/// Replaces a key that this computer does not have, while it can still read everything
pub async fn make_key(client: Client, setup: Setup, events: EventSink) {
	let key = SecretStorageKey::new();
	let text = key.to_base58();
	let task_events = events.clone();
	let outcome = run_whole(&setup, &events, async move { set_key(&client, &key, &task_events).await }).await;

	match outcome {
		Some(Outcome::Done) => events.send(json!({"event": "recovery-key", "key": text})),
		Some(Outcome::Stuck) => events.notice(gettext(KEYRING_CLOSED)),
		Some(Outcome::Unconfirmed) => events.notice(gettext("Confirm this device first.\nYou can do that on another device where you are signed in.")),
		_ => events.notice(gettext("The new key could not be created.\nTry again in a moment.")),
	}
}

/// How a start over ended
enum Restart {
	Made(String),
	/// The old key is gone, and follow_recovery goes on trying to set a new one
	Pending,
	/// The old key is gone, and the keyring did not take the new one
	Unkept,
	/// The history was opened in another way meanwhile
	Unlocked,
	CalledOff,
}

fn is_called_off(called_off: &mut oneshot::Receiver<()>) -> bool {
	called_off.try_recv() == Err(oneshot::error::TryRecvError::Closed)
}

/// Gives the account a new identity without the secrets that only the lost key opens, once the user approved it on the
/// server's page or with the password. Nothing changes when it is called off, or the history opens, before that
async fn reset_identity(client: &Client, password: String, called_off: &mut oneshot::Receiver<()>, events: &EventSink)
	-> Result<(), RecoveryError> {
	let recovery = client.encryption().recovery();
	let Some(handle) = recovery.reset_identity().await? else { return Ok(()) };
	if is_called_off(called_off) {
		return Ok(());
	}
	let approval = match handle.auth_type() {
		CrossSigningResetAuthType::OAuth(page) => {
			events.send(json!({"event": "account-page", "uri": page.approval_url.as_str()}));
			page.as_auth_data()
		}
		CrossSigningResetAuthType::Uiaa(asked) => confirmation::answer(client, asked.auth_info(), password, events).await?,
	};
	let unlocked = recovery.state_stream().any(|state| ready(state == RecoveryState::Enabled));
	let is_over = async {
		tokio::select! {
			_ = called_off => {}
			_ = unlocked => {}
		}
	};
	let reset = handle.reset(approval);
	tokio::pin!(reset);
	tokio::select! {
		result = &mut reset => result,
		// The reset may be past the approval already, and then goes on to its end
		() = is_over => tokio::join!(handle.cancel(), reset).1,
	}
}

fn explain_reset_failure(error: RecoveryError, events: &EventSink) -> String {
	let reason = match &error {
		RecoveryError::Sdk(matrix_sdk::Error::Timeout) => gettext("You did not approve the new key in time.\nTry again."),
		// The server asks again only when the password was wrong
		RecoveryError::Sdk(error) if error.as_uiaa_response().is_some() => gettext("The password is wrong."),
		_ => gettext(UNREACHABLE),
	};
	events.plain(reason, error)
}

/// The old key is gone for good once the server took the reset, so the keyring has to open and the server to answer first
async fn check_start_over(client: &Client, events: &EventSink) -> Result<(), String> {
	let Some(entry) = KeyringEntry::for_client(client) else { return Err(gettext(KEYRING_CLOSED)) };

	entry.load().await.map_err(|error| events.plain(gettext(KEYRING_CLOSED), error))?;
	ask_server(client, events).await
}

async fn restart(client: &Client, password: String, mut called_off: oneshot::Receiver<()>, events: &EventSink)
	-> Result<Restart, String> {
	let recovery = client.encryption().recovery();
	let mut result = Ok(());
	let is_locked = recovery.state() != RecoveryState::Enabled || !has_identity(client).await;
	if is_locked && !is_called_off(&mut called_off) {
		result = reset_identity(client, password, &mut called_off, events).await;
	}
	let has_identity = has_identity(client).await;

	match recovery.state() {
		RecoveryState::Disabled if has_identity => {}
		RecoveryState::Enabled => return Ok(Restart::Unlocked),
		_ if is_called_off(&mut called_off) => return Ok(Restart::CalledOff),
		_ => return Err(result.err().map_or_else(|| gettext(UNREACHABLE), |error| explain_reset_failure(error, events))),
	}
	let key = SecretStorageKey::new();
	Ok(match set_key(client, &key, events).await {
		Outcome::Done => Restart::Made(key.to_base58()),
		Outcome::Stuck => Restart::Unkept,
		_ => Restart::Pending,
	})
}

/// Gives an account whose key is lost a new one, unless called_off ends first. What only the old key opened stays
/// locked, until another device that can still read it gets the new key
pub async fn start_over(client: Client, password: String, mut called_off: oneshot::Receiver<()>, setup: Setup,
	events: EventSink) {
	let (task_client, task_events) = (client.clone(), events.clone());
	let checked = check_start_over(&client, &events).await;
	if is_called_off(&mut called_off) {
		return;
	}
	let result = match checked {
		Ok(()) => {
			let change = async move { restart(&task_client, password, called_off, &task_events).await };
			run_whole(&setup, &events, change).await.unwrap_or_else(|| Err(gettext(UNREACHABLE)))
		}
		Err(message) => Err(message),
	};

	match result {
		Ok(Restart::Made(key)) => events.send(json!({"event": "recovery-key", "key": key})),
		Ok(Restart::Pending) => {
			client.encryption().recovery().state_stream().any(|state| ready(state == RecoveryState::Enabled)).await;
			send_key(client, setup, events).await;
		}
		Ok(Restart::Unkept) => {
			events.send(json!({"event": "recovery-key", "key": ""}));
			events.notice(gettext(KEYRING_CLOSED));
		}
		Ok(Restart::Unlocked) => events.send(json!({"event": "recovery-done"})),
		Ok(Restart::CalledOff) => {}
		Err(message) => events.send(json!({"event": "recovery-failed", "message": message})),
	}
}

/// Without recovery, the keys of older messages live only on the user's devices, so signing out of the last one
/// loses them. A device list that cannot be read counts as the last device, since the warning is the safe side
async fn read_sign_out_risk(client: &Client, events: &EventSink) -> bool {
	let recovery = client.encryption().recovery();

	recovery.state() != RecoveryState::Enabled
		&& recovery.is_last_device().await.unwrap_or_else(|error| {
			events.log(&format!("the user's devices could not be listed: {error}"));
			true
		})
}

/// Whether the user is signed in on another device that can confirm this one and hand it the keys
async fn has_confirmer(client: &Client, events: &EventSink) -> bool {
	let (Some(user), Some(this)) = (client.user_id(), client.device_id()) else { return false };

	match client.encryption().get_user_devices(user).await {
		Ok(devices) => devices.devices().any(|device| device.device_id() != this && device.is_cross_signed_by_owner()),
		Err(error) => {
			events.log(&format!("the user's devices could not be listed: {error}"));
			false
		}
	}
}

/// Keeps the app told whether signing out would lose the older messages, and whether another device can confirm this one,
/// again after each change to recovery or to the devices, so the app can ask at once
pub async fn follow_devices_and_recovery(client: Client, events: EventSink) {
	let states = client.encryption().recovery().state_stream().map(|_| ());
	let devices = match client.encryption().devices_stream().await {
		Ok(devices) => devices.map(|_| ()),
		Err(error) => return events.log(&format!("the user's devices cannot be followed: {error}")),
	};
	let mut changes = futures_util::stream::select(states, devices);
	let (mut sent_confirmer, mut sent_risk) = (None, None);

	while changes.next().await.is_some() {
		// This device knows the others itself, while the risk waits for the server
		let confirmer = Some(has_confirmer(&client, &events).await);
		if sent_confirmer != confirmer {
			events.send(json!({"event": "own-devices", "has-confirmer": confirmer}));
			sent_confirmer = confirmer;
		}
		let risk = Some(read_sign_out_risk(&client, &events).await);
		if sent_risk != risk {
			events.send(json!({"event": "own-devices", "loses-history": risk}));
			sent_risk = risk;
		}
	}
}

/// Whether the account's record of its key holds a check value of a length the spec does not allow, which some
/// apps save and matrix-sdk refuses even with the right key
fn is_unreadable_record(error: &RecoveryError) -> bool {
	matches!(
		error,
		RecoveryError::SecretStorage(SecretStorageError::SecretStorageKey(
			DecodeError::IvLength(..) | DecodeError::MacLength(..)
		))
	)
}

async fn fetch_account_data(client: &Client, event_type: &str) -> Result<Value, UnlockFailure> {
	let raw = client.account().fetch_account_data(GlobalAccountDataEventType::from(event_type)).await;
	let raw = raw.map_err(|error| UnlockFailure::Other(error.to_string()))?;
	let raw = raw.ok_or_else(|| UnlockFailure::Other(format!("the account has no {event_type}")))?;
	raw.deserialize_as::<Value>().map_err(|error| UnlockFailure::Other(error.to_string()))
}

/// Opens one of the account's secrets with the key, whose own check proves the key is right, or gives None for a
/// secret kept under another key
fn prove_key(key: &SecretStorageKey, key_id: &str, secret_name: &str, secret: &Value) -> Option<Result<(), UnlockFailure>> {
	let encrypted = secret.pointer(&format!("/encrypted/{key_id}"))?.clone();
	let encrypted = serde_json::from_value::<EncryptedSecret>(encrypted)
		.and_then(AesHmacSha2EncryptedData::try_from)
		.map_err(|error| UnlockFailure::Other(error.to_string()));
	Some(encrypted.and_then(|encrypted| {
		key.decrypt(&encrypted, &SecretName::from(secret_name)).map(drop).map_err(|_| UnlockFailure::WrongKey)
	}))
}

/// The spec trusts a key record without a check value, so once the typed key has opened one of the account's
/// secrets, the record is saved again without its unreadable check value, and other apps keep reading it as
/// before. Nothing is written for a key that opens nothing
async fn repair_key_record(client: &Client, key: &str) -> Result<(), UnlockFailure> {
	const PROOF_SECRETS: [&str; 4] =
		["m.cross_signing.master", "m.cross_signing.self_signing", "m.cross_signing.user_signing", "m.megolm_backup.v1"];
	let default_key = fetch_account_data(client, "m.secret_storage.default_key").await?;
	let key_id = default_key["key"].as_str().ok_or(UnlockFailure::Other("the account names no default key".to_owned()))?;
	let record_type = format!("m.secret_storage.key.{key_id}");
	let mut record = fetch_account_data(client, &record_type).await?;
	let fields = record.as_object_mut().ok_or(UnlockFailure::Other("the key record is not an object".to_owned()))?;
	// The signatures cover the check value, so they go with it
	for field in ["iv", "mac", "signatures"] {
		fields.remove(field);
	}
	let raw: Raw<SecretStorageKeyEventContent> =
		Raw::new(&record).map_err(|error| UnlockFailure::Other(error.to_string()))?.cast_unchecked();
	let content = raw.deserialize_with_type(&record_type).map_err(|error| UnlockFailure::Other(error.to_string()))?;
	let storage_key = SecretStorageKey::from_account_data(key, content).map_err(|error| UnlockFailure::from_decode(&error, key))?;

	let mut proof = None;
	for secret_name in PROOF_SECRETS {
		if let Ok(secret) = fetch_account_data(client, secret_name).await {
			proof = prove_key(&storage_key, key_id, secret_name, &secret);
			if proof.is_some() {
				break;
			}
		}
	}
	proof.unwrap_or(Err(UnlockFailure::Other("no secret of the account is kept under this key".to_owned())))?;
	client
		.account()
		.set_account_data_raw(GlobalAccountDataEventType::from(record_type.as_str()), raw.cast_unchecked())
		.await
		.map(drop)
		.map_err(|error| UnlockFailure::Other(error.to_string()))
}

/// Opens the history with the key, first repairing a key record that only stricter apps cannot read
async fn recover_with_key(client: &Client, key: &str, events: &EventSink) -> Result<(), UnlockFailure> {
	let recovery = client.encryption().recovery();
	let result = recovery.recover(key).await;
	if result.as_ref().is_err_and(is_unreadable_record) {
		repair_key_record(client, key).await?;
		events.log("repaired the key record, whose check value had a length the spec does not allow");
		return recovery.recover(key).await.map_err(|error| UnlockFailure::from_recovery(&error, key));
	}
	result.map_err(|error| UnlockFailure::from_recovery(&error, key))
}

fn log_failure(events: &EventSink, failure: &UnlockFailure) {
	events.log(&format!("the recovery key did not open the history: {failure:?}"));
}

/// Opens the history with a key the user typed, and keeps it for the next sign in on this computer
pub async fn recover(client: Client, key: String, setup: Setup, events: EventSink) {
	let key = key.trim();
	let _lock = setup.lock().await;

	if let Err(failure) = recover_with_key(&client, key, &events).await {
		log_failure(&events, &failure);
		return events.send(json!({"event": "recovery-failed", "message": failure.message()}));
	}
	events.send(json!({"event": "recovery-done"}));
	let Some(entry) = KeyringEntry::for_client(&client) else { return };
	if let Err(error) = entry.save(key).await {
		events.log(&format!("the keyring could not keep the recovery key: {error}"));
	}
}
