//! The one voice chat that the user is in: its people, its sound and its pictures, as the app shows and plays them

use std::{
	collections::HashMap,
	pin::pin,
	sync::Arc,
	time::Duration,
};

use futures_util::StreamExt;
use livekit::{
	id::TrackSid,
	webrtc::{audio_stream::native::NativeAudioStream, video_stream::native::NativeVideoStream},
};
use matrix_sdk::{Room, ruma::UserId};
use serde_json::{Value, json};
use tokio::{
	sync::mpsc::{UnboundedReceiver, UnboundedSender, unbounded_channel},
	task::JoinHandle,
	time::{Instant, sleep_until},
};
use vermiculatum::notification::Kind;

use super::{
	desk::{LazyDesk, lock},
	line::{Details, Failure, Line, LineEvent, Person, Quality, Reach, Scene, Source, Stream, Views, get_config},
	meter::{Flow, Limit},
	pictures::Gallery,
	ringing::{LONGEST_RING, wait_for_decline},
	sound::{Block, measure_loudness},
	speech::Speech,
};
use crate::{directory::describe_person, events::EventSink, room_names::name_room, rooms::is_with_person, texts::{gettext, gettext_f}};

/// How loud each person is, by their ID, where 1 leaves them as they are
pub type Volumes = HashMap<String, f32>;

enum Request {
	SetMuted(bool),
	Show { scene: Scene, is_on: bool },
	SetViews(Views),
	SetVolume { user: String, volume: f32 },
	Leave,
}

/// What the voice chats share with the app
#[derive(Clone)]
pub struct Media {
	pub desk: Arc<LazyDesk>,
	pub gallery: Arc<Gallery>,
}

pub struct VoiceChat {
	requests: UnboundedSender<Request>,
	task: JoinHandle<()>,
}

impl VoiceChat {
	/// Joins the voice chat of the room once the one before it is over. Each of its events carries the number
	pub fn join(
		room: Room, number: i64, before: Option<Self>, media: Media, is_muted: bool, volumes: Volumes, events: EventSink,
	) -> Self {
		let (requests, receiver) = unbounded_channel();
		let task = tokio::spawn(async move {
			if let Some(before) = before {
				before.leave().await;
			}
			let teller = Teller { room, number, events };
			teller.tell("joining", "");
			match take_part(&teller, &media, is_muted, volumes, receiver).await {
				Ok(()) => teller.tell("left", ""),
				Err(problem) => teller.tell("failed", &teller.explain(problem)),
			}
		});
		Self { requests, task }
	}

	// The voice chat may have ended by itself, which the app already heard then
	fn ask(&self, request: Request) {
		drop(self.requests.send(request));
	}

	pub fn set_muted(&self, is_muted: bool) {
		self.ask(Request::SetMuted(is_muted));
	}

	pub fn show(&self, scene: Scene, is_on: bool) {
		self.ask(Request::Show { scene, is_on });
	}

	pub fn set_views(&self, views: Views) {
		self.ask(Request::SetViews(views));
	}

	pub fn set_volume(&self, user: String, volume: f32) {
		self.ask(Request::SetVolume { user, volume });
	}

	pub fn start_leaving(&self) {
		self.ask(Request::Leave);
	}

	pub async fn leave(self) {
		self.start_leaving();
		drop(self.task.await);
	}
}

/// Why the user is not in the voice chat any more, without having left it
enum Problem {
	Line(Failure),
	Declined,
	NotAnswered,
}

impl From<Failure> for Problem {
	fn from(failure: Failure) -> Self {
		Self::Line(failure)
	}
}

/// Whether the other one of a direct chat is there. The user stays for a moment without them, and then leaves too
struct Partner {
	/// The user called them, rather than answered
	is_called: bool,
	has_come: bool,
	/// None while they are there
	patience: Option<Instant>,
}

impl Partner {
	const LONGEST_WAIT: Duration = LONGEST_RING.saturating_add(Duration::from_secs(5));
	const LONGEST_ABSENCE: Duration = Duration::from_secs(3);

	fn new(is_called: bool) -> Self {
		Self { is_called, has_come: false, patience: Some(Instant::now() + Self::LONGEST_WAIT) }
	}

	fn follow(&mut self, is_there: bool) {
		self.has_come |= is_there;
		if is_there {
			self.patience = None;
		} else if self.has_come && self.patience.is_none() {
			self.patience = Some(Instant::now() + Self::LONGEST_ABSENCE);
		}
	}

	fn is_awaited(&self) -> bool {
		self.is_called && !self.has_come
	}
}

struct Teller {
	room: Room,
	number: i64,
	events: EventSink,
}

impl Teller {
	fn tell(&self, state: &str, message: &str) {
		self.events.send(json!({"event": "call-state", "call": self.number, "state": state, "message": message}));
	}

	fn explain(&self, problem: Problem) -> String {
		let failure = match problem {
			Problem::Line(failure) => failure,
			Problem::Declined => return gettext_f("{name} declined.", &[("name", &name_room(&self.room))]),
			Problem::NotAnswered => return gettext_f("{name} did not answer.", &[("name", &name_room(&self.room))]),
		};
		match failure {
			Failure::NoServer => gettext("Your server has no voice chat."),
			Failure::NotAllowed => gettext("You may not join voice chats in this room."),
			Failure::Full => gettext("The voice server is full.\nTry again later."),
			Failure::Other(error) => self.events.explain(gettext("Could not join the voice chat."), error),
		}
	}

	async fn describe(&self, person: &Person) -> Value {
		let id = <&UserId>::try_from(person.user.as_str());
		let member = match id {
			Ok(id) => self.room.get_member_no_sync(id).await.ok().flatten(),
			Err(_) => None,
		};
		let mut described = id.map_or_else(|_| json!({"id": person.user, "name": person.user}), |id| {
			let (name, avatar) = member.as_ref().map(|member| (member.display_name(), member.avatar_url())).unwrap_or_default();
			describe_person(id, name, avatar)
		});
		described["reach"] = json!(match person.reach {
			Reach::Connecting => "connecting",
			Reach::Heard => "heard",
			Reach::Lost => "lost",
		});
		described["quality"] = json!(match person.quality {
			Quality::Lost => "lost",
			Quality::Poor => "poor",
			Quality::Good => "good",
			Quality::Excellent => "excellent",
		});
		described["is-muted"] = json!(person.is_muted);
		described["camera"] = json!(person.camera);
		described["screen"] = json!(person.screen);
		described["is-own"] = json!(id.is_ok_and(|id| id == self.room.own_user_id()));
		described
	}

	async fn tell_people(&self, people: &[Person]) {
		let mut described = Vec::with_capacity(people.len());
		for person in people {
			described.push(self.describe(person).await);
		}
		self.events.send(json!({"event": "call-people", "call": self.number, "people": described}));
	}

	fn tell_details(&self, Details { server, delay, sent, received, passages }: Details) {
		let describe = |flow: Flow| json!({"bits": flow.bits, "lost": flow.lost_share()});
		let passages: Vec<Value> = passages.into_iter().map(|(user, scene, passage)| json!({
			"user": user,
			"scene": match scene {
				None => "voice",
				Some(Scene::Camera) => "camera",
				Some(Scene::Screen) => "screen",
				Some(Scene::ScreenSound) => "screen-sound",
			},
			"bits": passage.bits,
			"gaps": passage.gaps,
			"width": passage.width,
			"height": passage.height,
			"pictures": passage.pictures_per_second,
			"limit": match passage.limit {
				Limit::Cpu => "computer",
				Limit::Bandwidth => "connection",
				Limit::None | Limit::Other => "",
			},
		})).collect();
		self.events.send(json!({
			"event": "call-details", "call": self.number, "server": server, "delay": delay, "sent": describe(sent),
			"received": describe(received), "passages": passages,
		}));
	}

	fn tell_show_failure(&self, scene: Scene, error: String) {
		let (name, text) = match scene {
			Scene::Camera => ("camera", gettext("Could not show your camera.")),
			Scene::Screen => ("screen", gettext("Could not share your screen.")),
			Scene::ScreenSound => ("screen-sound", gettext("Could not share the sound of your computer.")),
		};
		self.events.send(json!({"event": "call-show-failed", "call": self.number, "scene": name}));
		self.events.notice(self.events.explain(text, error));
	}

	fn tell_talking(&self, people: &[&str]) {
		self.events.send(json!({"event": "call-talking", "call": self.number, "people": people}));
	}
}

/// Someone may be there with two devices, which show as one person, who is as well heard as the better one
fn join_devices(devices: Vec<Person>) -> Vec<Person> {
	let mut people: Vec<Person> = Vec::with_capacity(devices.len());
	for device in devices {
		match people.iter_mut().find(|person| person.user == device.user) {
			Some(person) => {
				person.reach = person.reach.max(device.reach);
				person.quality = person.quality.max(device.quality);
				person.is_muted &= device.is_muted;
				person.camera = person.camera.take().or(device.camera);
				person.screen = person.screen.take().or(device.screen);
			}
			None => people.push(device),
		}
	}
	people
}

/// The sound of one device on its way to the speakers
struct Track {
	user: String,
	voice: u64,
	is_talking: bool,
	task: JoinHandle<()>,
}

/// Brings the sound to the mixer, and tells when the person starts and stops talking, if it is their voice
async fn bring_sound(
	desk: Arc<LazyDesk>, voice: u64, mut sound: NativeAudioStream, is_voice: bool, track: TrackSid,
	talking: UnboundedSender<(TrackSid, bool)>,
) {
	let mut speech = Speech::default();
	let mut was_talking = false;
	while let Some(frame) = sound.next().await {
		// The library gives the blocks that it was asked for
		let Ok(block) = Block::try_from(&frame.data[..]) else { continue };
		lock(&desk.mixer).push(voice, block);
		let is_talking = is_voice && speech.hear(measure_loudness(&block), Speech::USUAL_LIMIT);
		if std::mem::replace(&mut was_talking, is_talking) != is_talking {
			drop(talking.send((track.clone(), is_talking)));
		}
	}
}

struct Sounds {
	desk: Arc<LazyDesk>,
	volumes: Volumes,
	tracks: HashMap<TrackSid, Track>,
	talking: UnboundedSender<(TrackSid, bool)>,
}

impl Sounds {
	fn start(&mut self, user: String, track: TrackSid, sound: NativeAudioStream, is_voice: bool) {
		let voice = lock(&self.desk.mixer).add(user.clone(), self.volumes.get(&user).copied().unwrap_or(1.0));
		let talking = self.talking.clone();
		let task = tokio::spawn(bring_sound(self.desk.clone(), voice, sound, is_voice, track.clone(), talking));
		self.tracks.insert(track, Track { user, voice, is_talking: false, task });
	}

	fn end(&mut self, track: &TrackSid) {
		if let Some(Track { voice, task, .. }) = self.tracks.remove(track) {
			task.abort();
			lock(&self.desk.mixer).remove(voice);
		}
	}

	fn set_volume(&mut self, user: String, volume: f32) {
		for track in self.tracks.values().filter(|track| track.user == user) {
			lock(&self.desk.mixer).set_volume(track.voice, volume);
		}
		self.volumes.insert(user, volume);
	}
}

impl Drop for Sounds {
	fn drop(&mut self) {
		for track in self.tracks.keys().cloned().collect::<Vec<_>>() {
			self.end(&track);
		}
	}
}

/// The cameras and screens of the others
struct Films {
	gallery: Arc<Gallery>,
	tracks: HashMap<TrackSid, JoinHandle<()>>,
}

impl Films {
	fn start(&mut self, track: TrackSid, mut pictures: NativeVideoStream) {
		let (gallery, name) = (self.gallery.clone(), track.to_string());
		self.tracks.insert(track, tokio::spawn(async move {
			while let Some(frame) = pictures.next().await {
				gallery.show(&name, &*frame.buffer, frame.rotation);
			}
		}));
	}

	fn end(&mut self, track: &TrackSid) {
		if let Some(task) = self.tracks.remove(track) {
			task.abort();
		}
	}
}

impl Drop for Films {
	fn drop(&mut self) {
		self.tracks.values().for_each(JoinHandle::abort);
		self.gallery.end_sharing();
	}
}

async fn take_part(
	teller: &Teller, Media { desk, gallery }: &Media, mut is_muted: bool, volumes: Volumes, mut requests: UnboundedReceiver<Request>,
) -> Result<(), Problem> {
	let mut config = get_config(&teller.room).await?;
	let own = teller.room.own_user_id();
	// Whoever joins someone answers their call
	let is_first = teller.room.active_room_call_participants().iter().all(|user| user == own);
	// It is a call to the other one, which rings. Any other chat only hears that a voice chat started
	let mut partner = is_with_person(&teller.room).await.then(|| Partner::new(is_first));
	if is_first {
		config.notify = Some(if partner.is_some() { Kind::Ring } else { Kind::Notification });
	}
	let own = own.as_str();
	let mut decline = pin!(wait_for_decline(&teller.room));
	let (mut is_connected, mut told_state) = (None, "joining");
	let (line_events, mut changes) = unbounded_channel();
	let line = Line::join(teller.room.clone(), config, desk.source(), is_muted, line_events);
	let (talking, mut talk) = unbounded_channel();
	let mut sounds = Sounds { desk: desk.clone(), volumes, tracks: HashMap::new(), talking };
	let mut films = Films { gallery: gallery.clone(), tracks: HashMap::new() };
	let mut is_heard = desk.watch_heard();
	let mut told: Vec<String> = Vec::new();
	let end = loop {
		let patience = partner.as_ref().and_then(|partner| partner.patience);
		tokio::select! {
			request = requests.recv() => match request {
				Some(Request::SetMuted(now)) => {
					is_muted = now;
					line.set_muted(now);
				}
				Some(Request::Show { scene: Scene::ScreenSound, is_on }) =>
					line.show(Scene::ScreenSound, is_on.then(|| Source::Sound(desk.computer()))),
				Some(Request::Show { scene, is_on }) => line.show(scene, gallery.share(scene, is_on).map(Source::Pictures)),
				Some(Request::SetViews(views)) => line.set_views(views),
				Some(Request::SetVolume { user, volume }) => sounds.set_volume(user, volume),
				Some(Request::Leave) | None => break Ok(()),
			},
			change = changes.recv() => match change {
				Some(LineEvent::Connected(now)) => is_connected = Some(now),
				Some(LineEvent::People(devices)) => {
					if let Some(partner) = &mut partner {
						partner.follow(devices.iter().any(|device| device.user != own));
					}
					teller.tell_people(&join_devices(devices)).await;
				}
				Some(LineEvent::Started { user, track, stream }) => match stream {
					Stream::Sound { sound, is_voice } => sounds.start(user, track, sound, is_voice),
					Stream::Pictures(pictures) => films.start(track, pictures),
				},
				Some(LineEvent::Ended { track }) => {
					sounds.end(&track);
					films.end(&track);
				}
				Some(LineEvent::Measured(details)) => teller.tell_details(details),
				Some(LineEvent::ShowFailed { scene, error }) => {
					gallery.share(scene, false);
					teller.tell_show_failure(scene, error);
				}
				Some(LineEvent::Failed(failure)) => return Err(failure.into()),
				None => return Ok(()),
			},
			Some((track, is_talking)) = talk.recv() => if let Some(track) = sounds.tracks.get_mut(&track) {
				track.is_talking = is_talking;
			},
			Ok(()) = is_heard.changed() => {}
			() = &mut decline, if partner.as_ref().is_some_and(Partner::is_awaited) => break Err(Problem::Declined),
			() = async { sleep_until(patience.unwrap_or_else(Instant::now)).await }, if patience.is_some() => {
				break if partner.as_ref().is_some_and(Partner::is_awaited) { Err(Problem::NotAnswered) } else { Ok(()) };
			}
		}
		let state = match is_connected {
			None => "joining",
			Some(false) => "reconnecting",
			Some(true) if partner.as_ref().is_some_and(Partner::is_awaited) => "calling",
			Some(true) => "connected",
		};
		if state != told_state {
			teller.tell(state, "");
			told_state = state;
		}
		let mut now: Vec<&str> =
			sounds.tracks.values().filter(|track| track.is_talking).map(|track| track.user.as_str()).collect();
		if *is_heard.borrow_and_update() && !is_muted {
			now.push(own);
		}
		now.sort_unstable();
		now.dedup();
		if told != now {
			teller.tell_talking(&now);
			told = now.into_iter().map(ToOwned::to_owned).collect();
		}
	};
	drop((sounds, films));
	line.leave().await;
	end
}
