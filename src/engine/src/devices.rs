//! The devices the account is signed in on, and proving that a new one is the user's own by comparing emoji on both

use std::{
	collections::BTreeMap,
	pin::pin,
	sync::{Arc, Mutex},
};

use futures_util::{StreamExt, stream::{self, BoxStream}};
use matrix_sdk::{
	Client, Error, Room,
	encryption::verification::{SasState, SasVerification, Verification, VerificationRequest, VerificationRequestState},
	room::{IncludeRelations, RelationsOptions},
	ruma::{
		DeviceId, EventId, OwnedDeviceId, OwnedUserId, TransactionId, UserId,
		api::client::{
			discovery::get_authorization_server_metadata::v1::AccountManagementActionData,
			to_device::send_event_to_device::v3::Request as ToDeviceRequest,
		},
		events::{
			AnyToDeviceEventContent, ToDeviceEventType,
			dummy::ToDeviceDummyEventContent,
			key::verification::{
				cancel::{CancelCode, OriginalSyncKeyVerificationCancelEvent},
				ready::OriginalSyncKeyVerificationReadyEvent,
				request::ToDeviceKeyVerificationRequestEvent,
			},
			relation::RelationType,
			room::message::{MessageType, OriginalSyncRoomMessageEvent},
		},
		serde::Raw,
	},
};
use matrix_sdk_crypto::UserIdentityData;
use serde_json::{Value, json};
use tokio::sync::mpsc::{UnboundedReceiver, UnboundedSender, unbounded_channel};

use crate::{
	Command,
	confirmation::confirm,
	events::EventSink,
	people::name_member,
	recovery::has_identity,
	sending::{doubt, trust},
	texts::{gettext, pgettext},
	timeline::describe_time,
};

/// The server's own page about the device, where it signs out, or None on a server that asks for the password
async fn find_device_page(client: &Client, device: &DeviceId) -> Option<String> {
	let metadata = client.oauth().cached_server_metadata().await.ok()?;
	let action = AccountManagementActionData::DeviceDelete(device.into());

	metadata.account_management_url_with_action(action).map(|url| url.to_string())
}

/// Lists the devices in a "devices" event
pub async fn list_devices(client: &Client, events: &EventSink) {
	if let Some(devices) = describe_devices(client, events).await {
		events.send(devices);
	}
}

async fn describe_devices(client: &Client, events: &EventSink) -> Option<Value> {
	let own = client.user_id()?;
	let this = client.device_id()?;
	let keys = client.encryption().get_user_devices(own).await.ok();
	let mut devices = match client.devices().await {
		Ok(response) => response.devices,
		Err(error) => {
			events.log(&format!("the devices did not load: {error}"));
			return None;
		}
	};
	devices.sort_by_key(|device| (device.device_id != this, std::cmp::Reverse(device.last_seen_ts)));
	let devices: Vec<Value> = devices
		.iter()
		.map(|device| {
			let key = keys.as_ref().and_then(|keys| keys.get(&device.device_id));
			json!({
				"id": device.device_id.as_str(),
				"name": device.display_name.as_deref().unwrap_or(device.device_id.as_str()),
				"seen": device.last_seen_ts.map(describe_time).unwrap_or_default(),
				"is-this": device.device_id == this,
				"is-verified": key.as_ref().is_some_and(|key| key.is_cross_signed_by_owner()),
				"can-verify": key.is_some(),
			})
		})
		.collect();
	Some(json!({"event": "devices", "devices": devices}))
}

/// Lists the devices again whenever one is new, gone or proven
pub async fn follow_devices(client: Client, events: EventSink) {
	let changes = match client.encryption().devices_stream().await {
		Ok(changes) => changes.map(drop).boxed(),
		Err(error) => {
			events.log(&format!("the devices cannot be followed: {error}"));
			stream::empty().boxed()
		}
	};
	let mut changes = stream::once(async {}).chain(changes).boxed();
	while changes.next().await.is_some() {
		list_devices(&client, &events).await;
	}
}

fn report_lost_connection(events: &EventSink, error: impl std::fmt::Display) {
	events.notice_failure(gettext("The device could not be signed out.\nCheck your connection and try again."), error);
}

/// Signs another device out, on the server's own page about the device where it has one, or else once the user confirms it
pub async fn sign_out_device(client: Client, device: String, password: String, events: EventSink) {
	let device = OwnedDeviceId::from(device);
	if client.oauth().full_session().is_some() {
		return match find_device_page(&client, &device).await {
			Some(uri) => events.send(json!({"event": "account-page", "uri": uri})),
			None => report_lost_connection(&events, "the server's page is unknown"),
		};
	}
	let devices = [device];
	if let Err(error) = confirm(&client, password, &events, |answer| client.delete_devices(&devices, answer)).await {
		let reason = match &error {
			Error::Timeout => gettext("You did not confirm the sign out.\nTry again."),
			// The server asks again only when the password was wrong
			error if error.as_uiaa_response().is_some() => gettext("The password is wrong."),
			_ => return report_lost_connection(&events, error),
		};
		return events.notice_failure(reason, error);
	}
	// A device without keys goes without a sign to the ones that follow keys
	list_devices(&client, &events).await;
}

/// Whom the user compares emoji with, by the name that the app shows
#[derive(Clone)]
enum Partner {
	/// Another device of the user, whose name is empty until one asks
	Device(String),
	Person(OwnedUserId, String),
}

#[derive(Debug)]
enum Answer {
	/// Goes on, such as when the emoji match
	Yes,
	No,
	/// The user answered this request, by its ID, on another device
	Elsewhere(String),
}

/// The one comparison that goes on at a time, which the user's answers reach through its sender
#[derive(Clone)]
pub struct Verifier {
	answers: Arc<Mutex<Option<UnboundedSender<Answer>>>>,
	events: EventSink,
	commands: UnboundedSender<Command>,
}

impl Verifier {
	pub fn new(events: EventSink, commands: UnboundedSender<Command>) -> Self {
		Self { answers: Default::default(), events, commands }
	}

	fn start(&self) -> Option<UnboundedReceiver<Answer>> {
		let mut answers = self.answers.lock().ok()?;
		if answers.as_ref().is_some_and(|sender| !sender.is_closed()) {
			self.events.log("a comparison goes on already");
			return None;
		}
		let (sender, receiver) = unbounded_channel();
		*answers = Some(sender);
		Some(receiver)
	}

	/// Ends the comparison that goes on, such as when the account signs out
	pub fn stop(&self) {
		if let Ok(mut answers) = self.answers.lock() {
			*answers = None;
		}
	}

	fn tell(&self, answer: Answer) {
		if let Ok(answers) = self.answers.lock() {
			if let Some(sender) = answers.as_ref() {
				let _ = sender.send(answer);
			}
		}
	}

	pub fn answer(&self, is_yes: bool) {
		self.tell(if is_yes { Answer::Yes } else { Answer::No });
	}

	/// Goes through a comparison that this device asked for
	async fn ask(&self, client: &Client, partner: Partner, request: impl Future<Output = Result<VerificationRequest, String>>) {
		let Some(mut answers) = self.start() else { return };
		let comparison = Comparison { partner, client: client.clone(), events: self.events.clone() };

		comparison.send_step("waiting");
		let mut request = pin!(request);
		tokio::select! {
			request = &mut request => match request {
				Ok(request) => self.run(comparison, request, answers).await,
				Err(error) => comparison.fail(error),
			},
			() = wait_for_no(&mut answers) => {
				comparison.send_step("closed");
				// The next comparison need not wait for this request, which may already be on its way
				drop(answers);
				if let Ok(request) = request.await {
					comparison.cancel(&request).await;
				}
			}
		}
	}

	/// Goes through a comparison that another device or person asked for, unless one goes on already
	async fn hear(&self, client: Client, partner: Partner, request: VerificationRequest) {
		if let Some(answers) = self.start() {
			self.run(Comparison { partner, client, events: self.events.clone() }, request, answers).await;
		}
	}

	async fn run(&self, comparison: Comparison, request: VerificationRequest, answers: UnboundedReceiver<Answer>) {
		// Two people compare through messages in their chat, and none of them may get lost
		if let Some(room) = request.room_id() {
			let _ = self.commands.send(Command::FollowChat(room.to_owned()));
		}
		if let Err(error) = comparison.go_through(&request, answers).await {
			comparison.fail(error);
			comparison.cancel(&request).await;
		}
	}
}

/// What one comparison waits for
enum Change {
	Answer(Answer),
	Request(VerificationRequestState),
	Emoji(SasState),
	Over,
}

async fn next_emoji_state(states: &mut Option<BoxStream<'static, SasState>>) -> Option<SasState> {
	match states {
		Some(states) => states.next().await,
		None => std::future::pending().await,
	}
}

struct Comparison {
	partner: Partner,
	client: Client,
	events: EventSink,
}

impl Comparison {
	fn send_step_with(&self, step: &str, emoji: Vec<Value>) {
		let (person, name) = match &self.partner {
			Partner::Device(name) => ("", name),
			Partner::Person(id, name) => (id.as_str(), name),
		};
		self.events.send(json!({"event": "verification", "step": step, "person": person, "name": name, "emoji": emoji}));
	}

	fn send_step(&self, step: &str) {
		self.send_step_with(step, Vec::new());
	}

	async fn cancel(&self, request: &VerificationRequest) {
		if let Err(error) = request.cancel().await {
			self.events.log(&format!("the comparison ended only here: {error}"));
		}
	}

	/// The library sends its answers to a person only once the server has news about encryption, which can take 30
	/// seconds, so this device sends itself some: https://github.com/matrix-org/matrix-rust-sdk/issues/7424
	async fn send_answers(&self) -> matrix_sdk::Result<()> {
		let (Partner::Person(..), Some(user), Some(device)) = (&self.partner, self.client.user_id(), self.client.device_id())
		else {
			return Ok(());
		};
		let news = Raw::new(&AnyToDeviceEventContent::Dummy(ToDeviceDummyEventContent))?;
		let messages = BTreeMap::from([(user.to_owned(), BTreeMap::from([(device.to_owned().into(), news)]))]);

		self.client.send(ToDeviceRequest::new_raw(ToDeviceEventType::Dummy, TransactionId::new(), messages)).await?;
		Ok(())
	}

	fn fail(&self, error: impl std::fmt::Display) {
		self.events.log(&format!("the comparison failed: {error}"));
		self.send_step("cancelled");
	}

	/// Whether the emoji proved the keys that the person has now. The library also ends a comparison well that proved only
	/// a device of theirs, or keys that changed meanwhile
	async fn has_proved(&self, person: &UserId, proved: &[UserIdentityData]) -> matrix_sdk::Result<bool> {
		let identity = self.client.encryption().get_user_identity(person).await?;
		let key = identity.as_ref().and_then(|identity| identity.master_key().get_first_key());

		Ok(key.is_some() && proved.iter().any(|proved| {
			proved.user_id() == person && proved.master_key().get_first_key() == key
		}))
	}

	/// Ends a comparison that matched. Nothing holds messages back from a proved person any more
	async fn finish(&self, proved: &[UserIdentityData]) -> matrix_sdk::Result<()> {
		if let Partner::Person(id, _) = &self.partner {
			if !self.has_proved(id, proved).await? {
				self.events.log("the emoji matched, but did not prove the keys of the person");
				self.send_step("cancelled");
				return Ok(());
			}
			trust(&self.client, id).await?;
		}
		self.send_step("done");
		Ok(())
	}

	/// Goes through one comparison until it ends. The device that asked starts the emoji, as other apps expect
	async fn go_through(&self, request: &VerificationRequest, mut answers: UnboundedReceiver<Answer>)
		-> matrix_sdk::Result<()> {
		let is_asked = !request.we_started();
		let mut is_answered = false;
		let mut requests = stream::once(std::future::ready(request.state())).chain(request.changes()).boxed();
		let mut emoji_states: Option<BoxStream<'static, SasState>> = None;
		let mut sas: Option<SasVerification> = None;
		if is_asked {
			self.send_step("asked");
		}
		loop {
			let change = tokio::select! {
				answer = answers.recv() => answer.map_or(Change::Over, Change::Answer),
				state = requests.next(), if sas.is_none() => state.map_or(Change::Over, Change::Request),
				state = next_emoji_state(&mut emoji_states) => state.map_or(Change::Over, Change::Emoji),
			};
			if matches!(change, Change::Emoji(_)) && let Err(error) = self.send_answers().await {
				self.events.log(&format!("the answers to a person may come later: {error}"));
			}
			match change {
				Change::Answer(Answer::Yes) => match &sas {
					Some(sas) => {
						self.send_step("confirming");
						sas.confirm().await?;
					}
					None if is_asked => {
						is_answered = true;
						self.send_step("starting");
						if let Partner::Person(id, _) = &self.partner {
							doubt(&self.client, id).await?;
						}
						request.accept().await?;
					}
					None => {}
				},
				Change::Answer(Answer::No) => {
					// A step that was on its way when the user closed the dialog would open it again
					self.send_step("closed");
					// The next comparison need not wait until the other side heard it
					drop(answers);
					return match &sas {
						Some(sas) if sas.can_be_presented() => sas.mismatch().await,
						_ => request.cancel().await,
					};
				}
				Change::Answer(Answer::Elsewhere(answered)) => {
					if is_asked && !is_answered && answered == request.flow_id() {
						self.send_step("closed");
						return Ok(());
					}
				}
				Change::Request(VerificationRequestState::Ready { .. }) if !is_asked => {
					request.start_sas().await?;
				}
				Change::Request(VerificationRequestState::Transitioned {
					verification: Verification::SasV1(started), ..
				}) => {
					if !started.we_started() {
						started.accept().await?;
					}
					emoji_states = Some(stream::once(std::future::ready(started.state())).chain(started.changes()).boxed());
					sas = Some(started);
				}
				Change::Emoji(SasState::KeysExchanged { emojis: Some(emoji), .. }) => {
					let shown = emoji.emojis.iter().map(|emoji| {
						json!({"symbol": emoji.symbol, "name": pgettext("compared emoji", emoji.description)})
					});
					self.send_step_with("emoji", shown.collect());
				}
				Change::Request(VerificationRequestState::Done) => return self.finish(&[]).await,
				Change::Emoji(SasState::Done { verified_identities, .. }) => {
					return self.finish(&verified_identities).await;
				}
				Change::Emoji(SasState::Cancelled(reason)) | Change::Request(VerificationRequestState::Cancelled(reason)) => {
					self.events.log(&format!("the comparison stopped: {}", reason.reason()));
					// The user did nothing here, so the end is no news
					let is_unseen = is_asked && !is_answered;
					let is_quiet = is_unseen || *reason.cancel_code() == CancelCode::Accepted;
					self.send_step(if is_quiet { "closed" } else { "cancelled" });
					return Ok(());
				}
				Change::Over => return Ok(()),
				Change::Request(_) | Change::Emoji(_) => {}
			}
		}
	}
}

async fn ask_user(client: &Client, user: &UserId) -> Result<VerificationRequest, String> {
	match client.encryption().request_user_identity(user).await {
		Ok(Some(identity)) => identity.request_verification().await.map_err(|error| error.to_string()),
		Ok(None) => Err("there is no identity yet".to_owned()),
		Err(error) => Err(error.to_string()),
	}
}

async fn ask_device(client: &Client, own: &UserId, device: String) -> Result<VerificationRequest, String> {
	match client.encryption().get_device(own, &OwnedDeviceId::from(device)).await {
		Ok(Some(device)) => device.request_verification().await.map_err(|error| error.to_string()),
		Ok(None) => Err("the device is gone".to_owned()),
		Err(error) => Err(error.to_string()),
	}
}

/// Asks another device of the user to compare emoji, or all of them for an empty ID, such as from a new device
pub async fn compare_with_device(client: Client, verifier: Verifier, device: String) {
	let Some(own) = client.user_id() else { return };
	let partner = Partner::Device(String::new());

	if device.is_empty() {
		verifier.ask(&client, partner, ask_user(&client, own)).await;
	} else {
		verifier.ask(&client, partner, ask_device(&client, own, device)).await;
	}
}

/// Asks a person in their direct chat, which is made when there is none
pub async fn compare_with_person(client: Client, verifier: Verifier, person: String, name: String) {
	let Ok(user) = UserId::parse(&person) else { return };
	let request = async {
		doubt(&client, &user).await.map_err(|error| error.to_string())?;
		ask_user(&client, &user).await
	};

	verifier.ask(&client, Partner::Person(user.clone(), name), request).await;
}

/// Whether the user already answered the request of a person on another device
async fn is_answered_elsewhere(room: &Room, request: &EventId, own: &UserId) -> bool {
	let options = RelationsOptions {
		include_relations: IncludeRelations::RelationsOfType(RelationType::Reference),
		..Default::default()
	};

	match room.relations(request.to_owned(), options).await {
		Ok(answers) => answers.chunk.iter().any(|answer| answer.sender().as_deref() == Some(own)),
		Err(_) => false,
	}
}

async fn wait_for_no(answers: &mut UnboundedReceiver<Answer>) {
	while !matches!(answers.recv().await, None | Some(Answer::No)) {}
}

/// The person who asks, or None for one that the user has no chat of their own with. In a room anyone could ask, under any
/// name
async fn describe_asker(room: &Room, id: &UserId) -> Option<Partner> {
	const BOTH: u64 = 2;
	if !room.is_direct().await.unwrap_or(false) && room.active_members_count() > BOTH {
		return None;
	}
	let member = room.get_member_no_sync(id).await.ok().flatten();

	Some(Partner::Person(id.to_owned(), name_member(member.as_ref(), id)))
}

/// Hears when another device of the user or another person asks to compare emoji
pub fn hear_requests(client: &Client, verifier: Verifier) {
	let (hears_people, hears_answers, hears_refusals) = (verifier.clone(), verifier.clone(), verifier.clone());

	client.add_event_handler(move |event: ToDeviceKeyVerificationRequestEvent, client: Client| {
		let verifier = verifier.clone();
		async move {
			if client.user_id() != Some(&event.sender) {
				return;
			}
			let encryption = client.encryption();
			let Some(request) = encryption.get_verification_request(&event.sender, &event.content.transaction_id).await else {
				return;
			};
			let device = encryption.get_device(&event.sender, &event.content.from_device).await.ok().flatten();
			let name = device.as_ref().and_then(|device| device.display_name()).unwrap_or_default().to_owned();
			tokio::spawn(async move { verifier.hear(client, Partner::Device(name), request).await });
		}
	});
	client.add_event_handler(move |event: OriginalSyncRoomMessageEvent, room: Room, client: Client| {
		let verifier = hears_people.clone();
		async move {
			let MessageType::VerificationRequest(content) = &event.content.msgtype else { return };
			// A device that cannot prove the user cannot prove anyone else either
			if client.user_id() != Some(&content.to) || !has_identity(&client).await {
				return;
			}
			let Some(request) = client.encryption().get_verification_request(&event.sender, &event.event_id).await else {
				return;
			};
			let Some(partner) = describe_asker(&room, &event.sender).await else { return };
			tokio::spawn(async move {
				if !is_answered_elsewhere(&room, &event.event_id, request.own_user_id()).await {
					verifier.hear(client, partner, request).await;
				}
			});
		}
	});
	client.add_event_handler(move |event: OriginalSyncKeyVerificationReadyEvent, client: Client| {
		let verifier = hears_answers.clone();
		async move {
			if client.user_id() == Some(&event.sender) && client.device_id() != Some(&event.content.from_device) {
				verifier.tell(Answer::Elsewhere(event.content.relates_to.event_id.to_string()));
			}
		}
	});
	client.add_event_handler(move |event: OriginalSyncKeyVerificationCancelEvent, client: Client| {
		let verifier = hears_refusals.clone();
		async move {
			if client.user_id() == Some(&event.sender) {
				verifier.tell(Answer::Elsewhere(event.content.relates_to.event_id.to_string()));
			}
		}
	});
}
