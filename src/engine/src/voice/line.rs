//! The connections of one voice chat: who is in it, and the sound and pictures to and from the voice server of each person.
//! Each person sends through the voice server of their own homeserver, so there is one connection for each server that
//! someone uses, and what the user sends goes to only one of them

use std::{
	collections::{HashMap, HashSet},
	sync::Arc,
	time::{Duration, Instant},
};

use futures_util::{StreamExt, future::join_all};
use livekit::{
	ConnectionState, Room as Media, RoomError, RoomEvent, RoomOptions,
	e2ee::{
		E2eeOptions, EncryptionType,
		key_provider::{KeyDerivationAlgorithm, KeyProvider, KeyProviderOptions},
	},
	id::{ParticipantIdentity, TrackSid},
	options::{AudioEncoding, TrackPublishOptions, VideoEncoding, VideoPreset, audio::MUSIC_HIGH_QUALITY_STEREO},
	participant::ConnectionQuality,
	publication::RemoteTrackPublication,
	rtc_engine::{EngineError, SessionStats},
	track::{LocalAudioTrack, LocalTrack, LocalVideoTrack, RemoteTrack, TrackDimension, TrackKind, TrackSource},
	webrtc::{
		audio_source::{RtcAudioSource, native::NativeAudioSource},
		audio_stream::native::NativeAudioStream,
		video_source::{RtcVideoSource, native::NativeVideoSource},
		video_stream::native::NativeVideoStream,
	},
};
use livekit_signaling::SignalError;
use matrix_sdk::{Client, Room, ruma::MilliSecondsSinceUnixEpoch};
use serde::Deserialize;
use tokio::{
	sync::mpsc::{UnboundedReceiver, UnboundedSender, unbounded_channel},
	task::{JoinHandle, JoinSet},
	time::{MissedTickBehavior, interval, sleep, timeout},
};
use vermiculatum::{
	ClientError, ErrorKind, Member, Slot,
	call::{self, Config, Event},
	keys::MediaKey,
	upkeep::Status,
};
use vermiculatum_matrix_sdk::{
	Call, CallError, CollectStrategy, Error, KeyTrust, SfuAccess, Sfus, Trust, default_config, join_with,
};

use super::{
	meter::{Flow, Meter, Passage, Reading},
	sound::RATE,
};

/// Whether the sound of a person comes through
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Reach {
	/// Their voice server does not answer, or their device did not prove that it is theirs in an encrypted chat
	Lost,
	Connecting,
	Heard,
}

/// How good the voice server finds the connection of a person
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Quality {
	Lost,
	Poor,
	Good,
	Excellent,
}

impl From<ConnectionQuality> for Quality {
	fn from(quality: ConnectionQuality) -> Self {
		match quality {
			ConnectionQuality::Lost => Self::Lost,
			ConnectionQuality::Poor => Self::Poor,
			ConnectionQuality::Good => Self::Good,
			ConnectionQuality::Excellent => Self::Excellent,
		}
	}
}

/// Someone in the voice chat with one of their devices
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Person {
	pub user: String,
	pub device: String,
	pub reach: Reach,
	pub quality: Quality,
	pub is_muted: bool,
	/// What their camera and their screen are called while they show them
	pub camera: Option<String>,
	pub screen: Option<String>,
}

/// What someone can show
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Scene {
	Camera,
	Screen,
	/// What the computer plays, beside the screen
	ScreenSound,
}

impl Scene {
	/// What the user sees of their own, whose pictures never come back from the voice server
	pub const fn get_own_name(self) -> Option<&'static str> {
		match self {
			Self::Camera => Some("own-camera"),
			Self::Screen => Some("own-screen"),
			Self::ScreenSound => None,
		}
	}

	const fn is_sound(self) -> bool {
		matches!(self, Self::ScreenSound)
	}
}

/// Where what the user shows comes from
#[derive(Clone)]
pub enum Source {
	Pictures(NativeVideoSource),
	Sound(NativeAudioSource),
}

impl Source {
	fn create_track(&self, name: &str) -> LocalTrack {
		match self {
			Self::Pictures(source) =>
				LocalTrack::Video(LocalVideoTrack::create_video_track(name, RtcVideoSource::Native(source.clone()))),
			Self::Sound(source) =>
				LocalTrack::Audio(LocalAudioTrack::create_audio_track(name, RtcAudioSource::Native(source.clone()))),
		}
	}
}

/// How large the pictures show on the screen, by the names of those that show at all. The voice server sends the others
/// not at all, and each of these no larger than it needs to be
pub type Views = HashMap<String, (u32, u32)>;

/// What someone sends
pub enum Stream {
	/// The sound of a shared screen is not their voice
	Sound { sound: NativeAudioStream, is_voice: bool },
	Pictures(NativeVideoStream),
}

/// What the connections measured in the last second
#[derive(Clone, Debug)]
pub struct Details {
	/// The voice server that the user sends through
	pub server: String,
	/// The time to it and back in milliseconds
	pub delay: Option<f64>,
	pub sent: Flow,
	pub received: Flow,
	/// What each user sends, where no scene is their voice
	pub passages: Vec<(String, Option<Scene>, Passage)>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Failure {
	/// The user's homeserver has no voice server
	NoServer,
	/// The chat does not let the user join
	NotAllowed,
	/// The voice server takes nobody more for now
	Full,
	Other(String),
}

pub enum LineEvent {
	/// Whether the others can hear the user, which changes when the connection drops and comes back
	Connected(bool),
	/// Everyone there, whoever has been there longest first. The user is always one of them
	People(Vec<Person>),
	Started { user: String, track: TrackSid, stream: Stream },
	Ended { track: TrackSid },
	Measured(Details),
	/// The others do not see this of the user any more, since it could not be sent
	ShowFailed { scene: Scene, error: String },
	/// The voice chat ended by itself
	Failed(Failure),
}

enum Order {
	SetMuted(bool),
	Show { scene: Scene, source: Option<Source> },
	SetViews(Views),
	Leave,
}

/// The user in a voice chat, until they leave
pub struct Line {
	orders: UnboundedSender<Order>,
	worker: JoinHandle<()>,
}

impl Line {
	/// Joins the voice chat of the room, where the others hear what goes into the source. The config is that of
	/// `get_config`
	pub fn join(
		room: Room, config: Config, source: NativeAudioSource, is_muted: bool, events: UnboundedSender<LineEvent>,
	) -> Self {
		let (orders, receiver) = unbounded_channel();
		let worker = tokio::spawn(async move {
			if let Err(failure) = run(room, config, source, is_muted, receiver, &events).await {
				let _ = events.send(LineEvent::Failed(failure));
			}
		});
		Self { orders, worker }
	}

	pub fn set_muted(&self, is_muted: bool) {
		let _ = self.orders.send(Order::SetMuted(is_muted));
	}

	/// Shows the others what goes into the source, or nothing any more
	pub fn show(&self, scene: Scene, source: Option<Source>) {
		let _ = self.orders.send(Order::Show { scene, source });
	}

	pub fn set_views(&self, views: Views) {
		let _ = self.orders.send(Order::SetViews(views));
	}

	pub async fn leave(self) {
		let _ = self.orders.send(Order::Leave);
		let _ = self.worker.await;
	}
}

fn explain(error: &Error) -> Failure {
	match (error, error.kind()) {
		(Error::NoSfu, _) | (_, ErrorKind::Unsupported) => Failure::NoServer,
		_ => Failure::Other(error.to_string()),
	}
}

fn explain_end(error: &CallError) -> Failure {
	match error {
		call::Error::NoTransport => Failure::NoServer,
		call::Error::Transports(error) => explain(error),
		_ => Failure::Other(error.to_string()),
	}
}

fn explain_connection(error: &RoomError) -> Failure {
	// A server of one's own answers 503 at its limit, and LiveKit Cloud 429
	const FULL: [u16; 2] = [503, 429];
	match error {
		RoomError::Engine(EngineError::Signal(
			SignalError::Client(status, _) | SignalError::Server(status, _) | SignalError::Handshake { status },
		)) if FULL.contains(&status.as_u16()) => Failure::Full,
		_ => Failure::Other(error.to_string()),
	}
}

/// How to join a room's voice chat
pub async fn get_config(room: &Room) -> Result<Config, Failure> {
	let mut config = default_config(room).await.map_err(|error| explain(&error))?;
	config.upkeep.intent = Some("audio".to_owned());
	// As long as Element Call, so nobody sees the user leave and come back when their network is gone for a moment
	(config.upkeep.delayed_leave_ms, config.upkeep.delayed_leave_restart_ms) = (18_000, 4_000);
	if let Some(keys) = &mut config.keys {
		// As Element Call too, since a new key takes a while to reach those on other homeservers
		keys.use_key_delay_ms = 5_000;
	}
	// When more than ten people leave at once, Synapse may miss that one of them did, and then drops their next arrival
	// when it is the same as the last. So each arrival lasts a little shorter than the usual hours, by its moment
	const LARGEST_DIFFERENCE: u64 = 60_000;
	config.upkeep.expires_ms -= u64::from(MilliSecondsSinceUnixEpoch::now().get()) % LARGEST_DIFFERENCE;
	Ok(config)
}

/// Sharp enough to read, and smooth enough for a game. Whoever looks at it small gets it at half the size
fn get_screen_options() -> TrackPublishOptions {
	const PICTURES_PER_SECOND: f64 = 30.0;
	const MOST_BITS: u64 = 5_000_000;
	const HALF_SIZE: VideoPreset = VideoPreset::new(960, 540, 1_000_000, PICTURES_PER_SECOND);
	TrackPublishOptions {
		source: TrackSource::Screenshare,
		video_encoding: Some(VideoEncoding { max_bitrate: MOST_BITS, max_framerate: PICTURES_PER_SECOND }),
		simulcast_layers: Some(vec![HALF_SIZE]),
		..TrackPublishOptions::default()
	}
}

/// Good enough for music, which has no pauses to leave out
fn get_screen_sound_options() -> TrackPublishOptions {
	TrackPublishOptions {
		source: TrackSource::ScreenshareAudio,
		audio_encoding: Some(MUSIC_HIGH_QUALITY_STEREO.encoding),
		dtx: false,
		red: false,
		..TrackPublishOptions::default()
	}
}

/// A voice server that people send through
#[derive(Default)]
struct Server {
	/// Someone who sends through it, or None for the one that the user sends through
	guide: Option<Member>,
	/// Known once the way in is found. Two with the same address share a connection
	address: Option<String>,
	failures: u32,
}

impl Server {
	/// Someone from another homeserver may name the same server, and then our homeserver may still refuse the way in, so
	/// they never share one
	fn is_for(&self, member: &Member) -> bool {
		let homeserver = |user: &str| user.split_once(':').map(|(_, server)| server.to_owned());
		self.guide.as_ref().is_some_and(|guide| {
			guide.transport() == member.transport() && homeserver(&guide.user_id) == homeserver(&member.user_id)
		})
	}
}

struct Received {
	owner: ParticipantIdentity,
	track: RemoteTrack,
	publication: RemoteTrackPublication,
	/// How large the voice server was told that it shows, where None is not at all. It starts out as large as it was sent
	view: Option<Option<(u32, u32)>>,
}

impl Received {
	/// Element and others mute a camera that they turn off
	fn is_on(&self) -> bool {
		self.publication.kind() == TrackKind::Audio || !self.publication.is_muted()
	}

	fn set_view(&mut self, view: Option<(u32, u32)>) {
		if self.publication.kind() != TrackKind::Video || self.view.replace(view) == Some(view) {
			return;
		}
		self.publication.set_enabled(view.is_some());
		if let Some((width, height)) = view {
			self.publication.update_video_dimensions(TrackDimension(width, height));
		}
	}
}

struct Connection {
	media: Arc<Media>,
	reading: Reading,
	tracks: HashMap<TrackSid, Received>,
	up_since: Instant,
	/// Since when the library tries to connect again by itself
	cut_since: Option<Instant>,
}

impl Connection {
	fn is_up(&self) -> bool {
		self.media.connection_state() == ConnectionState::Connected
	}
}

/// What the tasks beside the worker find out
enum News {
	WayIn { server: u32, access: Result<Option<SfuAccess>, Failure> },
	Connected { address: String, media: Result<(Media, UnboundedReceiver<RoomEvent>), Failure> },
	Media { address: String, event: RoomEvent },
	Measured { address: String, reading: Reading },
	NotPublished { address: String },
	NotShown { address: String, scene: Scene, error: String },
}

/// What the user shows, or showed before
#[derive(Default)]
struct Film {
	/// None while the others are not to see it
	source: Option<Source>,
	/// On the connection that it goes to now
	track: Option<LocalTrack>,
}

enum End {
	Asked,
	ByItself,
}

struct Worker<'a> {
	call: Call,
	sfus: Sfus,
	own: Person,
	/// None in a chat that is not encrypted
	keys: Option<KeyProvider>,
	/// Those whose keys came, by their names on a voice server
	keyed: HashSet<String>,
	/// The newest of the user's own keys
	own_key: Option<i32>,
	source: NativeAudioSource,
	/// The user's sound on the connection that it goes to now
	microphone: Option<LocalAudioTrack>,
	films: HashMap<Scene, Film>,
	views: Views,
	/// Each with the time it was first seen
	members: Vec<(Member, Instant)>,
	servers: HashMap<u32, Server>,
	last_server: u32,
	connections: HashMap<String, Connection>,
	/// The addresses that a task connects to
	connecting: HashSet<String>,
	people: Vec<Person>,
	/// Those that the app was told of
	streams: HashSet<TrackSid>,
	/// Whether the room tells the others that the user is there, without which nobody listens to them
	is_seen: bool,
	is_connected: bool,
	/// None once the user's sound has gone out
	joining_since: Option<Instant>,
	/// Why the way to the user's own voice server failed the last time
	trouble: Failure,
	tasks: JoinSet<()>,
	news: UnboundedSender<News>,
	events: &'a UnboundedSender<LineEvent>,
}

/// The voice library sends requests of its own, which fail once the access token runs out. Only a request of matrix-sdk
/// gets a new one, and its next one may be half a minute away, while the homeserver takes the user out of the voice chat
/// after 18 seconds without a sign of life
async fn stay_signed_in(client: Client) {
	const PAUSE: Duration = Duration::from_secs(8);
	loop {
		// Without an answer, the next one comes soon
		let _ = client.whoami().await;
		sleep(PAUSE).await;
	}
}

/// Tries again for a while after a fault that may pass
async fn join(room: &Room, config: &Config) -> Result<Call, Error> {
	const PAUSE: Duration = Duration::from_secs(1);
	// As with messages, a device that its owner never confirmed may be anyone's
	let trust = Trust { share_with: CollectStrategy::IdentityBasedStrategy, accept_from: KeyTrust::CrossSigned };
	let since = Instant::now();
	loop {
		match Box::pin(join_with(room, Slot::room_call(), Some(config.clone()), trust.clone())).await {
			Err(error) if error.kind() == ErrorKind::Transient && since.elapsed() < Worker::LONGEST_JOINING => sleep(PAUSE).await,
			outcome => return outcome,
		}
	}
}

/// Tells every second how the connection does, until it is over
async fn measure(address: String, media: Arc<Media>, news: UnboundedSender<News>) {
	let mut meter = Meter::new(Instant::now());
	let mut tick = interval(Duration::from_secs(1));
	tick.set_missed_tick_behavior(MissedTickBehavior::Delay);
	// The first comes at once
	tick.tick().await;
	while media.connection_state() != ConnectionState::Disconnected {
		tick.tick().await;
		// While the library connects again there is nothing to read
		let Ok(SessionStats { publisher_stats, subscriber_stats }) = media.get_stats().await else { continue };
		let reading = meter.read(&[publisher_stats, subscriber_stats], Instant::now());
		let _ = news.send(News::Measured { address: address.clone(), reading });
	}
}

/// Nobody sees the user before they are in, so the app lets them show something then
async fn wait_for_leave(orders: &mut UnboundedReceiver<Order>, is_muted: &mut bool) {
	loop {
		match orders.recv().await {
			Some(Order::SetMuted(now)) => *is_muted = now,
			Some(Order::Show { .. } | Order::SetViews(_)) => {}
			Some(Order::Leave) | None => return,
		}
	}
}

async fn run(
	room: Room, config: Config, source: NativeAudioSource, is_muted: bool, mut orders: UnboundedReceiver<Order>,
	events: &UnboundedSender<LineEvent>,
) -> Result<(), Failure> {
	let client = room.client();
	let (Some(user), Some(device)) = (client.user_id(), client.device_id()) else {
		return Err(explain(&Error::NotLoggedIn));
	};
	let (user, device) = (user.to_string(), device.to_string());
	let (reach, quality) = (Reach::Connecting, Quality::Excellent);
	let mut own = Person { user, device, reach, quality, is_muted, camera: None, screen: None };
	let keys = config.keys.is_some().then(|| {
		KeyProvider::new(KeyProviderOptions {
			key_ring_size: 256,
			key_derivation_algorithm: KeyDerivationAlgorithm::HKDF,
			..KeyProviderOptions::default()
		})
	});
	let mut tasks = JoinSet::new();
	tasks.spawn(stay_signed_in(client.clone()));
	let call = tokio::select! {
		call = join(&room, &config) => call.map_err(|error| explain(&error))?,
		() = wait_for_leave(&mut orders, &mut own.is_muted) => return Ok(()),
	};
	let (news, mut newest) = unbounded_channel();
	let mut worker = Worker {
		sfus: call.sfus(),
		call,
		own,
		keys,
		keyed: HashSet::new(),
		own_key: None,
		source,
		microphone: None,
		films: HashMap::new(),
		views: Views::new(),
		members: Vec::new(),
		servers: HashMap::from([(Worker::OWN_SERVER, Server::default())]),
		last_server: Worker::OWN_SERVER,
		connections: HashMap::new(),
		connecting: HashSet::new(),
		people: Vec::new(),
		streams: HashSet::new(),
		is_seen: false,
		is_connected: false,
		joining_since: Some(Instant::now()),
		trouble: Failure::Other("the voice server did not answer".to_owned()),
		tasks,
		news,
		events,
	};
	let end = worker.work(&mut orders, &mut newest).await;
	let left = worker.leave().await;
	match end? {
		End::Asked => Ok(()),
		End::ByItself => left,
	}
}

impl Worker<'_> {
	const OWN_SERVER: u32 = 0;
	const LONGEST_JOINING: Duration = Duration::from_secs(20);

	async fn work(
		&mut self, orders: &mut UnboundedReceiver<Order>, newest: &mut UnboundedReceiver<News>,
	) -> Result<End, Failure> {
		let mut tick = interval(Duration::from_secs(1));
		self.find_way_in(Self::OWN_SERVER);
		loop {
			self.check_tasks()?;
			self.refresh();
			self.check_joining()?;
			// No branch waits for anything in its body, since the call stands still meanwhile
			tokio::select! {
				order = orders.recv() => match order {
					Some(Order::SetMuted(is_muted)) => self.set_muted(is_muted),
					Some(Order::Show { scene, source }) => self.show(scene, source),
					Some(Order::SetViews(views)) => self.views = views,
					Some(Order::Leave) | None => return Ok(End::Asked),
				},
				event = self.call.events().next() => match event {
					Some(Event::Members(members)) => self.set_members(members),
					Some(Event::Key(key)) => self.take_key(key),
					Some(Event::Status(Status::Failed(ErrorKind::Permanent))) => return Err(Failure::NotAllowed),
					Some(Event::Status(status)) => self.is_seen = status == Status::Joined,
					Some(_) => {}
					None => return Ok(End::ByItself),
				},
				Some(news) = newest.recv() => self.follow(news)?,
				_ = tick.tick() => {}
			}
		}
	}

	/// A task that broke never tells what came of it, so waiting for its news would be in vain
	fn check_tasks(&mut self) -> Result<(), Failure> {
		while let Some(end) = self.tasks.try_join_next() {
			end.map_err(|error| Failure::Other(error.to_string()))?;
		}
		Ok(())
	}

	/// The first connection comes in time or never, and a lost one is tried again for as long as the user stays
	fn check_joining(&mut self) -> Result<(), Failure> {
		if self.is_connected {
			self.joining_since = None;
		}
		let has_failed = |since: Instant| self.trouble == Failure::Full || since.elapsed() > Self::LONGEST_JOINING;
		if self.joining_since.is_some_and(has_failed) {
			return Err(self.trouble.clone());
		}
		Ok(())
	}

	fn set_muted(&mut self, is_muted: bool) {
		self.own.is_muted = is_muted;
		if let Some(microphone) = &self.microphone {
			if is_muted { microphone.mute() } else { microphone.unmute() }
		}
	}

	/// A muted camera keeps its place, so it comes back at once. Others show a screen until it is gone
	fn show(&mut self, scene: Scene, source: Option<Source>) {
		let is_shown = source.is_some();
		let own_name = scene.get_own_name().filter(|_| is_shown).map(ToOwned::to_owned);
		match scene {
			Scene::Camera => self.own.camera = own_name,
			Scene::Screen => self.own.screen = own_name,
			Scene::ScreenSound => {}
		}
		let film = self.films.entry(scene).or_default();
		film.source = source;
		match &film.track {
			Some(track) if is_shown => track.unmute(),
			Some(track) => {
				track.mute();
				if scene != Scene::Camera {
					film.track = None;
				}
			}
			None => self.publish(),
		}
	}

	fn is_own(&self, member: &Member) -> bool {
		member.user_id == self.own.user && member.device_id == self.own.device
	}

	fn set_members(&mut self, members: Vec<Member>) {
		let now = Instant::now();
		let before: HashMap<String, Instant> =
			self.members.drain(..).map(|(member, since)| (member.member_id, since)).collect();
		self.members = members
			.into_iter()
			.map(|member| {
				let since = before.get(&member.member_id).copied().unwrap_or(now);
				(member, since)
			})
			.collect();
		let others: Vec<Member> =
			self.members.iter().map(|(member, _)| member).filter(|member| !self.is_own(member)).cloned().collect();
		self.servers.retain(|_, server| server.guide.is_none() || others.iter().any(|member| server.is_for(member)));
		for member in others {
			if !self.servers.values().any(|server| server.is_for(&member)) {
				self.last_server += 1;
				self.servers.insert(self.last_server, Server { guide: Some(member), ..Server::default() });
				self.find_way_in(self.last_server);
			}
		}
		let used: HashSet<&String> = self.servers.values().filter_map(|server| server.address.as_ref()).collect();
		for (_, unused) in self.connections.extract_if(|address, _| !used.contains(address)) {
			self.tasks.spawn(async move { drop(unused.media.close().await) });
		}
	}

	fn take_key(&mut self, MediaKey { livekit_identities, index, key, own, .. }: MediaKey) {
		let Some(keys) = &self.keys else { return };
		for identity in livekit_identities {
			keys.set_key(&ParticipantIdentity(identity.clone()), index.into(), key.clone());
			self.keyed.insert(identity);
		}
		if own {
			self.own_key = Some(index.into());
		}
	}

	fn find_own_connection(&self) -> Option<&Connection> {
		self.connections.get(self.servers[&Self::OWN_SERVER].address.as_ref()?)
	}

	/// Asks how to get into a server, later each time it fails
	fn find_way_in(&mut self, id: u32) {
		const MOST_DOUBLINGS: u32 = 3;
		let Server { guide, failures, .. } = &self.servers[&id];
		let wait = Duration::from_secs(failures.checked_sub(1).map_or(0, |again| 1 << again.min(MOST_DOUBLINGS)));
		let (sfus, guide, news) = (self.sfus.clone(), guide.clone(), self.news.clone());
		self.tasks.spawn(async move {
			sleep(wait).await;
			let access = match &guide {
				Some(member) => sfus.sfu_of(member).await,
				None => sfus.own_sfu().await.map(Some),
			};
			let _ = news.send(News::WayIn { server: id, access: access.map_err(|error| explain(&error)) });
		});
	}

	fn connect(&mut self, SfuAccess { url: address, jwt }: SfuAccess) {
		if self.connections.contains_key(&address) || !self.connecting.insert(address.clone()) {
			return;
		}
		let mut options = RoomOptions::default();
		// Not every server has the newer way with a single connection
		options.single_peer_connection = false;
		// The sizes of the camera that nobody looks at take no work
		options.dynacast = true;
		options.encryption =
			self.keys.clone().map(|key_provider| E2eeOptions { encryption_type: EncryptionType::Gcm, key_provider });
		let news = self.news.clone();
		self.tasks.spawn(async move {
			// The library sends the token in a header, which some relays drop
			let separator = if address.contains('?') { '&' } else { '?' };
			let media = Media::connect(&format!("{address}{separator}access_token={jwt}"), &jwt, options).await;
			let media = media.map_err(|error| explain_connection(&error));
			let _ = news.send(News::Connected { address, media });
		});
	}

	/// Sends the user's sound and pictures through their own server once that is connected, whoever needed it first
	fn publish(&mut self) {
		let Some(Connection { media, .. }) = self.find_own_connection() else { return };
		let (participant, news) = (media.local_participant(), self.news.clone());
		let address = self.servers[&Self::OWN_SERVER].address.clone().unwrap_or_default();
		if self.microphone.is_none() {
			let track = LocalAudioTrack::create_audio_track("microphone", RtcAudioSource::Native(self.source.clone()));
			let options = TrackPublishOptions {
				source: TrackSource::Microphone,
				audio_encoding: Some(AudioEncoding { max_bitrate: 48_000 }),
				..TrackPublishOptions::default()
			};
			let (participant, news, address) = (participant.clone(), news.clone(), address.clone());
			self.microphone = Some(track.clone());
			self.set_muted(self.own.is_muted);
			self.tasks.spawn(async move {
				if participant.publish_track(LocalTrack::Audio(track), options).await.is_err() {
					let _ = news.send(News::NotPublished { address });
				}
			});
		}
		for (scene, film) in &mut self.films {
			let (None, Some(source), scene) = (&film.track, &film.source, *scene) else { continue };
			let (name, options) = match scene {
				// The library picks the sizes and how much each may send by that of the source, and those are the ones of Element
				Scene::Camera => ("camera", TrackPublishOptions { source: TrackSource::Camera, ..TrackPublishOptions::default() }),
				Scene::Screen => ("screen", get_screen_options()),
				Scene::ScreenSound => ("screen-sound", get_screen_sound_options()),
			};
			let track = source.create_track(name);
			let (participant, news, address) = (participant.clone(), news.clone(), address.clone());
			film.track = Some(track.clone());
			self.tasks.spawn(async move {
				if let Err(error) = participant.publish_track(track, options).await {
					let _ = news.send(News::NotShown { address, scene, error: error.to_string() });
				}
			});
		}
	}

	/// Takes back each screen and its sound that the user does not show any more, also one that was still on its way then
	fn withdraw_screens(&mut self) {
		const OF_SCREEN: [TrackSource; 2] = [TrackSource::Screenshare, TrackSource::ScreenshareAudio];
		let Some(Connection { media, .. }) = self.find_own_connection() else { return };
		let shown: Vec<TrackSid> = self.films.values().filter_map(|film| film.track.as_ref()).map(LocalTrack::sid).collect();
		let participant = media.local_participant();
		let old: Vec<TrackSid> = participant.track_publications().into_iter()
			.filter(|(sid, sent)| OF_SCREEN.contains(&sent.source()) && !shown.contains(sid))
			.map(|(sid, _)| sid).collect();
		for sid in old {
			let participant = participant.clone();
			// One that is gone already needs nothing more
			self.tasks.spawn(async move { drop(participant.unpublish_track(&sid).await) });
		}
	}

	fn follow(&mut self, news: News) -> Result<(), Failure> {
		match news {
			News::WayIn { server, access } => self.take_way_in(server, access)?,
			News::Connected { address, media } => {
				self.connecting.remove(&address);
				match media {
					Ok((media, events)) => self.take_connection(address, media, events),
					Err(failure) => {
						if self.servers[&Self::OWN_SERVER].address.as_ref() == Some(&address) {
							self.trouble = failure;
						}
						self.lose_connection(&address);
					}
				}
			}
			News::Media { address, event } => self.follow_media(&address, event),
			News::Measured { address, reading } => self.take_reading(&address, reading),
			News::NotPublished { address } => self.lose_connection(&address),
			// Of a lost connection it says nothing, since the next one tries again
			News::NotShown { address, scene, error }
				if self.servers[&Self::OWN_SERVER].address.as_ref() == Some(&address) =>
			{
				self.films.remove(&scene);
				self.show(scene, None);
				let _ = self.events.send(LineEvent::ShowFailed { scene, error });
			}
			News::NotShown { .. } => {}
		}
		Ok(())
	}

	fn take_way_in(&mut self, id: u32, access: Result<Option<SfuAccess>, Failure>) -> Result<(), Failure> {
		let Some(server) = self.servers.get_mut(&id) else { return Ok(()) };
		match access {
			Ok(Some(access)) => {
				server.address = Some(access.url.clone());
				self.connect(access);
				self.publish();
			}
			// Nobody vouches for that server, and asking again does not change it
			Ok(None) => server.failures += 1,
			Err(Failure::NoServer) if id == Self::OWN_SERVER => return Err(Failure::NoServer),
			Err(failure) => {
				server.failures += 1;
				if id == Self::OWN_SERVER {
					self.trouble = failure;
				}
				self.find_way_in(id);
			}
		}
		Ok(())
	}

	fn take_connection(&mut self, address: String, media: Media, mut events: UnboundedReceiver<RoomEvent>) {
		for server in self.servers.values_mut().filter(|server| server.address.as_ref() == Some(&address)) {
			server.failures = 0;
		}
		let (news, name) = (self.news.clone(), address.clone());
		self.tasks.spawn(async move {
			while let Some(event) = events.recv().await {
				let _ = news.send(News::Media { address: name.clone(), event });
			}
		});
		let media = Arc::new(media);
		self.tasks.spawn(measure(address.clone(), media.clone(), self.news.clone()));
		self.connections.insert(address, Connection {
			media, reading: Reading::default(), tracks: HashMap::new(), up_since: Instant::now(), cut_since: None,
		});
		self.publish();
	}

	/// The one that the user sends through sets the pace
	fn take_reading(&mut self, address: &str, reading: Reading) {
		let Some(connection) = self.connections.get_mut(address) else { return };
		connection.reading = reading;
		if self.servers[&Self::OWN_SERVER].address.as_deref() == Some(address) {
			let _ = self.events.send(LineEvent::Measured(self.describe_connections(address)));
		}
	}

	fn describe_connections(&self, own_address: &str) -> Details {
		let host = own_address.split_once("://").map_or(own_address, |(_, rest)| rest).split('/').next().unwrap_or_default();
		let own = &self.connections[own_address].reading;
		let sounds = self.microphone.iter().map(|track| (None, track.rtc_track().id()));
		let films = self.films.iter().filter_map(|(scene, film)| Some((Some(*scene), film.track.as_ref()?.rtc_track().id())));
		let mut details = Details {
			server: host.to_owned(),
			delay: own.delay,
			sent: Flow::default(),
			received: Flow::default(),
			passages: sounds.chain(films)
				.filter_map(|(scene, track)| Some((self.own.user.clone(), scene, own.passages.get(&track)?.clone()))).collect(),
		};
		let users: HashMap<String, &String> = self.members.iter()
			.flat_map(|(member, _)| member.livekit_identities().into_iter().map(|identity| (identity, &member.user_id))).collect();
		for Connection { reading, tracks, .. } in self.connections.values() {
			details.sent += reading.sent;
			details.received += reading.received;
			for received in tracks.iter().filter(|(sid, _)| self.streams.contains(*sid)).map(|(_, received)| received) {
				let scene = match received.publication.source() {
					TrackSource::ScreenshareAudio => Some(Scene::ScreenSound),
					TrackSource::Screenshare => Some(Scene::Screen),
					TrackSource::Camera => Some(Scene::Camera),
					_ => None,
				};
				let (user, passage) = (users.get(&received.owner.0), reading.passages.get(&received.track.rtc_track().id()));
				// Pictures that have not come yet say nothing
				if let (Some(user), Some(passage)) = (user, passage) && (scene.is_none_or(Scene::is_sound) || passage.width > 0) {
					details.passages.push(((*user).clone(), scene, passage.clone()));
				}
			}
		}
		details.passages.sort_by_key(|(_, scene, _)| scene.map(|scene| scene as u8));
		details
	}

	fn follow_media(&mut self, address: &str, event: RoomEvent) {
		let Some(connection) = self.connections.get_mut(address) else { return };
		match event {
			RoomEvent::TrackSubscribed { track, participant, publication } => {
				let received = Received { owner: participant.identity(), track, publication, view: None };
				connection.tracks.insert(received.publication.sid(), received);
			}
			RoomEvent::TrackUnsubscribed { publication, .. } => {
				connection.tracks.remove(&publication.sid());
			}
			// The library gave up connecting again by itself
			RoomEvent::Disconnected { .. } => self.lose_connection(address),
			_ => {}
		}
	}

	/// The library only tries the way in that it had, which a voice server that started again no longer knows
	fn drop_cut_connections(&mut self) {
		const LONGEST_CUT: Duration = Duration::from_secs(4);
		let mut lost = Vec::new();
		for (address, connection) in &mut self.connections {
			if connection.is_up() {
				if connection.cut_since.take().is_some() {
					connection.up_since = Instant::now();
				}
			} else if connection.cut_since.get_or_insert_with(Instant::now).elapsed() > LONGEST_CUT {
				lost.push(address.clone());
			}
		}
		for address in lost {
			self.lose_connection(&address);
		}
	}

	/// Each server at the address needs a new way in, since one works only once
	fn lose_connection(&mut self, address: &str) {
		if self.servers[&Self::OWN_SERVER].address.as_deref() == Some(address) {
			self.microphone = None;
			self.films.values_mut().for_each(|film| film.track = None);
		}
		if let Some(Connection { media, .. }) = self.connections.remove(address) {
			self.tasks.spawn(async move { drop(media.close().await) });
		}
		let mut lost = Vec::new();
		for (id, server) in self.servers.iter_mut().filter(|(_, server)| server.address.as_deref() == Some(address)) {
			server.address = None;
			server.failures += 1;
			lost.push(*id);
		}
		for id in lost {
			self.find_way_in(id);
		}
	}

	/// What the user sees of a member, and what they send. None when they never came to their voice server
	fn find_person(&self, member: &Member, since: Instant) -> Option<(Person, Vec<(TrackSid, TrackSource, RemoteTrack)>)> {
		const LONGEST_CONNECTING: Duration = Duration::from_secs(15);
		let person = |reach, is_muted| {
			let (user, device) = (member.user_id.clone(), member.device_id.clone());
			Person { user, device, reach, quality: Quality::Excellent, is_muted, camera: None, screen: None }
		};
		let server = self.servers.values().find(|server| server.is_for(member))?;
		let Some(connection) = server.address.as_ref().and_then(|address| self.connections.get(address)) else {
			let reach = if server.failures > 0 { Reach::Lost } else { Reach::Connecting };
			return Some((person(reach, false), Vec::new()));
		};
		// After a cut, the others need their time to come back too
		let is_late = since.max(connection.up_since).elapsed() > LONGEST_CONNECTING;
		let participants = connection.media.remote_participants();
		let participant =
			member.livekit_identities().into_iter().find_map(|identity| participants.get(&ParticipantIdentity(identity)));
		let Some(participant) = participant else {
			return (!is_late || !connection.is_up()).then(|| (person(Reach::Connecting, false), Vec::new()));
		};
		let publications = participant.track_publications();
		let mut voices = publications.values()
			.filter(|sent| sent.kind() == TrackKind::Audio && sent.source() != TrackSource::ScreenshareAudio);
		let is_muted = voices.all(|publication| publication.is_muted());
		if self.keys.is_some() {
			// Sound that the voice server could have made up is never played
			let is_open = publications.values().any(|sent| sent.encryption_type() == EncryptionType::None);
			let has_key = self.keyed.contains(&participant.identity().0);
			if is_open || !has_key {
				let reach = if is_open || is_late { Reach::Lost } else { Reach::Connecting };
				return Some((person(reach, is_muted), Vec::new()));
			}
		}
		let sent: Vec<(&TrackSid, &Received)> = connection.tracks.iter()
			.filter(|(_, received)| received.owner == participant.identity() && received.is_on()).collect();
		let name_sent = |source| {
			sent.iter().find(|(_, received)| received.publication.source() == source).map(|(sid, _)| sid.to_string())
		};
		let (camera, screen) = (name_sent(TrackSource::Camera), name_sent(TrackSource::Screenshare));
		let tracks = sent.into_iter()
			.map(|(sid, received)| (sid.clone(), received.publication.source(), received.track.clone())).collect();
		let quality = participant.connection_quality().into();
		Some((Person { quality, camera, screen, ..person(Reach::Heard, is_muted) }, tracks))
	}

	/// Each time the library publishes what the user sends, also when it connects again by itself, it encrypts with the first
	/// key once more
	fn use_own_key(&self) {
		let (Some(index), Some(Connection { media, .. })) = (self.own_key, self.find_own_connection()) else { return };
		let own = media.local_participant().identity();
		for ((identity, _), cryptor) in media.e2ee_manager().frame_cryptors() {
			if identity == own && cryptor.key_index() != index {
				cryptor.set_key_index(index);
			}
		}
	}

	fn use_views(&mut self) {
		for (sid, received) in self.connections.values_mut().flat_map(|connection| &mut connection.tracks) {
			received.set_view(self.views.get(sid.as_str()).copied());
		}
	}

	/// Tells what changed since the last time
	fn refresh(&mut self) {
		self.drop_cut_connections();
		self.withdraw_screens();
		self.use_own_key();
		self.use_views();
		let is_connected = self.is_seen && self.find_own_connection().is_some_and(|connection| {
			connection.is_up() && !connection.media.local_participant().track_publications().is_empty()
		});
		self.own.reach = if is_connected { Reach::Heard } else { Reach::Connecting };
		if let Some(connection) = self.find_own_connection() {
			self.own.quality = connection.media.local_participant().connection_quality().into();
		}
		let (mut people, mut streams) = (Vec::new(), HashMap::new());
		for (member, since) in &self.members {
			if self.is_own(member) {
				people.push(self.own.clone());
			} else if let Some((person, tracks)) = self.find_person(member, *since) {
				streams.extend(tracks.into_iter().map(|(sid, source, track)| (sid, (person.user.clone(), source, track))));
				people.push(person);
			}
		}
		if !people.contains(&self.own) {
			people.push(self.own.clone());
		}
		// The user sees who is there once they are there too
		if !is_connected && self.joining_since.is_some() {
			people.clear();
		}
		let mut changes = Vec::new();
		if self.is_connected != is_connected {
			changes.push(LineEvent::Connected(is_connected));
		}
		if self.people != people {
			changes.push(LineEvent::People(people.clone()));
		}
		for track in self.streams.iter().filter(|track| !streams.contains_key(*track)) {
			changes.push(LineEvent::Ended { track: track.clone() });
		}
		for (track, (user, source, sent)) in streams.iter().filter(|(track, _)| !self.streams.contains(*track)) {
			let stream = match sent {
				RemoteTrack::Audio(sound) => Stream::Sound {
					sound: NativeAudioStream::new(sound.rtc_track(), RATE as i32, 1),
					is_voice: *source != TrackSource::ScreenshareAudio,
				},
				// Only the newest picture counts
				RemoteTrack::Video(pictures) => Stream::Pictures(NativeVideoStream::new(pictures.rtc_track())),
			};
			changes.push(LineEvent::Started { user: user.clone(), track: track.clone(), stream });
		}
		(self.is_connected, self.people, self.streams) = (is_connected, people, streams.into_keys().collect());
		for change in changes {
			let _ = self.events.send(change);
		}
	}

	/// What the user sends stops at once, and the servers hear of it as far as they answer in time
	async fn leave(mut self) -> Result<(), Failure> {
		const LONGEST_LEAVING: Duration = Duration::from_secs(2);
		self.tasks.abort_all();
		if let Some(microphone) = &self.microphone {
			microphone.mute();
		}
		for track in self.films.values().filter_map(|film| film.track.as_ref()) {
			track.mute();
		}
		let closing = join_all(self.connections.values().map(|connection| connection.media.close()));
		let leaving = async { tokio::join!(closing, self.call.leave()).1 };
		timeout(LONGEST_LEAVING, leaving).await.unwrap_or(Ok(())).map_err(|error| explain_end(&error))
	}
}
